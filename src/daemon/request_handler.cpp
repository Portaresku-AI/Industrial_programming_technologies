#include "request_handler.hpp"

#include <pwd.h>
#include <unistd.h>

#include "../common/log.hpp"
#include "../common/util.hpp"
#include "../core/cron.hpp"

namespace tsch {

namespace {

std::string reqString(const Json& args, const std::string& key) {
    const Json& v = args[key];
    if (!v.isString() || v.asString().empty()) throw AppError(kExitUsage, "не указан параметр " + key);
    return v.asString();
}

long long reqInt(const Json& args, const std::string& key) {
    const Json& v = args[key];
    if (!v.isNumber()) throw AppError(kExitUsage, "не указан числовой параметр " + key);
    return v.asInt();
}

Json runToJson(const RunRec& r) {
    Json o = Json::object();
    o["id"] = r.id;
    o["trigger"] = r.trigger;
    o["target"] = r.target;
    o["startedBy"] = r.startedBy;
    o["status"] = r.status;
    o["startedAt"] = static_cast<long long>(r.startedAt);
    o["finishedAt"] = static_cast<long long>(r.finishedAt);
    o["recovered"] = r.recovered;
    return o;
}

Json taskRunToJson(const TaskRunRec& t) {
    Json o = Json::object();
    o["task"] = t.taskId;
    o["status"] = t.status;
    o["attempt"] = t.attempt;
    o["pid"] = t.pid;
    o["exitCode"] = t.exitCode ? Json(*t.exitCode) : Json();
    o["reason"] = t.reason;
    o["startedAt"] = static_cast<long long>(t.startedAt);
    o["finishedAt"] = static_cast<long long>(t.finishedAt);
    return o;
}

Json scheduleToJson(const ScheduleRec& s) {
    Json o = Json::object();
    o["name"] = s.name;
    o["cron"] = s.cron;
    o["target"] = s.target;
    o["enabled"] = s.enabled;
    o["lastFire"] = static_cast<long long>(s.lastFire);
    o["createdBy"] = s.createdBy;
    // При создании last_fire ставится на текущую минуту (чтобы не сработать задним числом);
    // реальным срабатыванием считается только момент позже создания
    o["fired"] = s.lastFire > s.createdAt;
    long long next = 0;
    try {
        if (s.enabled) next = CronExpr::parse(s.cron).next(nowSec());
    } catch (...) {
    }
    o["nextFire"] = next;
    return o;
}

Task taskFromArgs(const Json& a) {
    Task t;
    t.id = reqString(a, "id");
    t.executable = reqString(a, "executable");
    if (a.has("args")) t.args = a["args"].asStringList();
    t.workdir = a.getString("workdir");
    t.timeoutSec = static_cast<int>(a.getInt("timeoutSec", 0));
    t.retries = static_cast<int>(a.getInt("retries", 0));
    return t;
}

}  // namespace

RequestHandler::RequestHandler(Database& db, Scheduler& sched, ProcessRunner& runner, const DaemonConfig& cfg)
    : db_(db), sched_(sched), runner_(runner), cfg_(cfg), startedAt_(nowSec()) {
    registerCommands();
}

std::optional<Role> RequestHandler::resolveRole(const Peer& peer) {
    if (peer.uid == 0) return Role::Admin;               // root
    if (peer.uid == ::geteuid()) return Role::Admin;     // служебная учётная запись самой службы
    return db_.userRole(peer.user);
}

void RequestHandler::mutateGraph(const std::function<void(TaskGraph&)>& op) {
    TaskGraph g = db_.loadGraph();
    try {
        op(g);  // операции TaskGraph сами проверяют ID, дубли и циклы
    } catch (const GraphError& e) {
        throw AppError(kExitUsage, e.what());
    }
    auto errors = g.validate();
    if (!errors.empty()) throw AppError(kExitUsage, "изменение отклонено: " + join(errors, "; "));
    db_.saveGraph(g);  // одна транзакция: при ошибке исходная конфигурация не меняется
}

Json RequestHandler::handle(const Json& request, const Peer& peer) {
    Json resp = Json::object();
    std::string cmd = request.getString("cmd");
    const Json& args = request["args"];
    std::optional<Role> role;
    try {
        role = resolveRole(peer);
    } catch (const std::exception& e) {
        resp["ok"] = false;
        resp["code"] = kExitInternal;
        resp["error"] = e.what();
        return resp;
    }
    const std::string roleName = role ? toString(*role) : "none";
    std::string details = args.isNull() ? "" : args.dump();
    if (details.size() > 500) details = details.substr(0, 500) + "...";

    auto it = commands_.find(cmd);
    if (it == commands_.end()) {
        resp["ok"] = false;
        resp["code"] = kExitUsage;
        resp["error"] = "неизвестная команда службы: " + cmd;
        return resp;
    }
    const Command& c = it->second;
    if (c.permission) {
        if (!role || !hasPermission(*role, *c.permission)) {
            std::string why = !role ? "пользователю " + peer.user + " не назначена роль (обратитесь к администратору)"
                                    : "роль " + roleName + " не имеет права " + toString(*c.permission);
            db_.audit(peer.user, roleName, cmd, details, "ОТКАЗАНО: " + why);
            logWarn("отказ в доступе: " + peer.user + " (" + roleName + ") -> " + cmd);
            resp["ok"] = false;
            resp["code"] = kExitDenied;
            resp["error"] = "доступ запрещён: " + why;
            return resp;
        }
    }
    try {
        Json data = c.fn(args, peer);
        if (c.audited) db_.audit(peer.user, roleName, cmd, details, "OK");
        resp["ok"] = true;
        resp["data"] = data;
    } catch (const AppError& e) {
        if (c.audited) db_.audit(peer.user, roleName, cmd, details, std::string("ОШИБКА: ") + e.what());
        resp["ok"] = false;
        resp["code"] = e.code();
        resp["error"] = e.what();
    } catch (const std::exception& e) {
        if (c.audited) db_.audit(peer.user, roleName, cmd, details, std::string("ОШИБКА: ") + e.what());
        resp["ok"] = false;
        resp["code"] = (dynamic_cast<const JsonError*>(&e) || dynamic_cast<const GraphError*>(&e)) ? kExitUsage
                                                                                                     : kExitInternal;
        resp["error"] = e.what();
    }
    return resp;
}

void RequestHandler::registerCommands() {
    using P = Permission;

    // ----- Общие -----
    commands_["whoami"] = {std::nullopt, false, [this](const Json&, const Peer& peer) {
        Json o = Json::object();
        auto role = resolveRole(peer);
        o["user"] = peer.user;
        o["uid"] = static_cast<long long>(peer.uid);
        o["role"] = role ? toString(*role) : "none";
        o["roleDescription"] = role ? describe(*role) : "роль не назначена";
        Json perms = Json::array();
        if (role)
            for (P p : allPermissions())
                if (hasPermission(*role, p)) perms.push(toString(p));
        o["permissions"] = perms;
        return o;
    }};

    // ----- Конфигурация графа -----
    commands_["task.list"] = {P::ViewConfig, false, [this](const Json&, const Peer&) {
        TaskGraph g = db_.loadGraph();
        Json o = g.toJson();
        Json sched = Json::array();
        for (const auto& s : db_.listSchedules()) sched.push(scheduleToJson(s));
        o["schedules"] = sched;
        return o;
    }};

    commands_["task.add"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        Task t = taskFromArgs(a);
        std::vector<std::string> after = a.has("after") ? a["after"].asStringList() : std::vector<std::string>{};
        mutateGraph([&](TaskGraph& g) {
            g.addTask(t);
            for (const auto& p : after) g.addDependency(t.id, p);
        });
        Json o = Json::object();
        o["id"] = t.id;
        return o;
    }};

    commands_["task.edit"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        std::string id = reqString(a, "id");
        mutateGraph([&](TaskGraph& g) {
            Task t = g.get(id);
            if (a.has("executable")) t.executable = a["executable"].asString();
            if (a.has("args")) t.args = a["args"].asStringList();
            if (a.has("workdir")) t.workdir = a["workdir"].asString();
            if (a.has("timeoutSec")) t.timeoutSec = static_cast<int>(a["timeoutSec"].asInt());
            if (a.has("retries")) t.retries = static_cast<int>(a["retries"].asInt());
            g.updateTask(t);
        });
        return Json(id);
    }};

    commands_["task.remove"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        std::string id = reqString(a, "id");
        for (const auto& s : db_.listSchedules())
            if (s.target == id)
                throw AppError(kExitUsage, "нельзя удалить " + id + ": задача — цель расписания " + s.name);
        mutateGraph([&](TaskGraph& g) { g.removeTask(id); });
        return Json(id);
    }};

    commands_["task.depend"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        std::string id = reqString(a, "id"), on = reqString(a, "on");
        mutateGraph([&](TaskGraph& g) { g.addDependency(id, on); });
        return Json(on + " -> " + id);
    }};

    commands_["task.undepend"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        std::string id = reqString(a, "id"), on = reqString(a, "on");
        mutateGraph([&](TaskGraph& g) { g.removeDependency(id, on); });
        return Json(on + " -> " + id);
    }};

    commands_["config.validate"] = {P::ViewConfig, false, [this](const Json&, const Peer&) {
        TaskGraph g = db_.loadGraph();
        Json o = Json::object();
        auto errors = g.validate();
        if (g.empty()) errors.push_back("граф задач пуст");
        o["valid"] = errors.empty();
        o["errors"] = Json(errors);
        o["tasks"] = static_cast<long long>(g.size());
        o["edges"] = static_cast<long long>(g.edgeCount());
        o["order"] = Json(errors.empty() ? g.topologicalOrder() : std::vector<std::string>{});
        return o;
    }};

    commands_["config.export"] = {P::ViewConfig, false, [this](const Json&, const Peer&) {
        return db_.loadGraph().toJson();
    }};

    commands_["config.import"] = {P::EditConfig, true, [this](const Json& a, const Peer&) {
        TaskGraph g;
        try {
            g = TaskGraph::fromJson(a["config"]);
        } catch (const GraphError& e) {
            throw AppError(kExitUsage, e.what());
        }
        auto errors = g.validate();
        if (!errors.empty()) throw AppError(kExitUsage, "импорт отклонён:\n  " + join(errors, "\n  "));
        for (const auto& s : db_.listSchedules())
            if (!s.target.empty() && !g.has(s.target))
                throw AppError(kExitUsage, "импорт отклонён: в новой конфигурации нет задачи " + s.target +
                                               ", на которую ссылается расписание " + s.name);
        db_.saveGraph(g);
        Json o = Json::object();
        o["tasks"] = static_cast<long long>(g.size());
        o["edges"] = static_cast<long long>(g.edgeCount());
        return o;
    }};

    // ----- Выполнение -----
    commands_["run.start"] = {P::RunTasks, true, [this](const Json& a, const Peer& peer) {
        long long id = sched_.startRun("manual", a.getString("target"), peer.user);
        Json o = Json::object();
        o["runId"] = id;
        return o;
    }};

    commands_["run.cancel"] = {P::CancelRuns, true, [this](const Json& a, const Peer&) {
        long long id = reqInt(a, "id");
        sched_.cancelRun(id);
        return Json(id);
    }};

    // ----- Мониторинг -----
    commands_["run.list"] = {P::ViewStatus, false, [this](const Json& a, const Peer&) {
        Json arr = Json::array();
        int limit = static_cast<int>(a.getInt("limit", 20));
        if (limit < 1 || limit > 1000) limit = 20;
        for (const auto& r : db_.listRuns(limit)) {
            Json o = runToJson(r);
            Json counts = Json::object();
            for (const auto& t : db_.taskRuns(r.id)) counts[t.status] = counts[t.status].isNull() ? 1LL : counts[t.status].asInt() + 1;
            o["counts"] = counts;
            arr.push(o);
        }
        return arr;
    }};

    commands_["run.show"] = {P::ViewStatus, false, [this](const Json& a, const Peer&) {
        long long id = reqInt(a, "id");
        auto r = db_.getRun(id);
        if (!r) throw AppError(kExitUsage, "запуск #" + std::to_string(id) + " не найден");
        Json o = runToJson(*r);
        Json deps = Json::object();
        try {
            TaskGraph g = TaskGraph::fromJson(Json::parse(r->snapshot));
            for (const Task* t : g.tasks()) deps[t->id] = Json(t->dependsOn);
        } catch (...) {
        }
        Json tasks = Json::array();
        for (const auto& t : db_.taskRuns(id)) {
            Json tj = taskRunToJson(t);
            tj["dependsOn"] = deps[t.taskId].isNull() ? Json::array() : deps[t.taskId];
            tasks.push(tj);
        }
        o["tasks"] = tasks;
        o["active"] = sched_.isActive(id);
        return o;
    }};

    commands_["status"] = {P::ViewStatus, false, [this](const Json&, const Peer&) {
        Json o = sched_.status();
        Json d = Json::object();
        d["version"] = kVersion;
        d["pid"] = static_cast<long long>(::getpid());
        d["startedAt"] = static_cast<long long>(startedAt_);
        d["uptimeSec"] = static_cast<long long>(nowSec() - startedAt_);
        const passwd* pw = ::getpwuid(::geteuid());
        d["serviceUser"] = pw ? pw->pw_name : std::to_string(::geteuid());
        d["database"] = cfg_.databasePath;
        o["daemon"] = d;
        Json sched = Json::array();
        for (const auto& s : db_.listSchedules()) sched.push(scheduleToJson(s));
        o["schedules"] = sched;
        Json recent = Json::array();
        for (const auto& r : db_.listRuns(5)) recent.push(runToJson(r));
        o["recentRuns"] = recent;
        o["runStats"] = db_.runStats();
        return o;
    }};

    commands_["stats"] = {P::ViewStatus, false, [this](const Json&, const Peer&) {
        Json o = Json::object();
        o["tasks"] = db_.taskStats();
        o["runs"] = db_.runStats();
        return o;
    }};

    commands_["logs"] = {P::ViewLogs, false, [this](const Json& a, const Peer&) {
        long long run = reqInt(a, "run");
        std::string task = reqString(a, "task");
        if (!isValidId(task)) throw AppError(kExitUsage, "недопустимый ID задачи");
        bool known = false;
        for (const auto& t : db_.taskRuns(run))
            if (t.taskId == task) known = true;
        if (!known) throw AppError(kExitUsage, "в запуске #" + std::to_string(run) + " нет задачи " + task);
        long long tail = a.getInt("tail", 64 * 1024);
        if (tail <= 0 || tail > 1024 * 1024) tail = 64 * 1024;
        std::string path = runner_.logPath(run, task);
        if (!fileExists(path)) return Json("(вывод отсутствует: задача не запускалась)\n");
        return Json(readFileTail(path, static_cast<size_t>(tail)));
    }};

    // ----- Расписания -----
    commands_["schedule.list"] = {P::ViewConfig, false, [this](const Json&, const Peer&) {
        Json arr = Json::array();
        for (const auto& s : db_.listSchedules()) arr.push(scheduleToJson(s));
        return arr;
    }};

    commands_["schedule.add"] = {P::ManageSchedules, true, [this](const Json& a, const Peer& peer) {
        ScheduleRec s;
        s.name = reqString(a, "name");
        s.cron = reqString(a, "cron");
        s.target = a.getString("target");
        if (!isValidId(s.name)) throw AppError(kExitUsage, "недопустимое имя расписания: " + s.name);
        try {
            CronExpr::parse(s.cron);
        } catch (const CronError& e) {
            throw AppError(kExitUsage, std::string("неверное cron-выражение: ") + e.what());
        }
        if (db_.getSchedule(s.name)) throw AppError(kExitUsage, "расписание " + s.name + " уже существует");
        if (!s.target.empty() && !db_.loadGraph().has(s.target))
            throw AppError(kExitUsage, "целевая задача " + s.target + " не найдена");
        s.createdBy = peer.user;
        s.createdAt = nowSec();
        s.lastFire = nowSec() - nowSec() % 60;  // не срабатывать в текущую минуту задним числом
        db_.addSchedule(s);
        return scheduleToJson(s);
    }};

    commands_["schedule.remove"] = {P::ManageSchedules, true, [this](const Json& a, const Peer&) {
        std::string name = reqString(a, "name");
        if (!db_.removeSchedule(name)) throw AppError(kExitUsage, "расписание " + name + " не найдено");
        return Json(name);
    }};

    auto toggle = [this](bool enabled) {
        return [this, enabled](const Json& a, const Peer&) {
            std::string name = reqString(a, "name");
            if (!db_.setScheduleEnabled(name, enabled)) throw AppError(kExitUsage, "расписание " + name + " не найдено");
            return Json(name);
        };
    };
    commands_["schedule.enable"] = {P::ToggleSchedules, true, toggle(true)};
    commands_["schedule.disable"] = {P::ToggleSchedules, true, toggle(false)};

    // ----- Пользователи и аудит -----
    commands_["user.list"] = {P::ManageUsers, false, [this](const Json&, const Peer&) {
        Json arr = Json::array();
        for (const auto& u : db_.listUsers()) {
            Json o = Json::object();
            o["name"] = u.name;
            o["role"] = u.role;
            o["grantedBy"] = u.grantedBy;
            o["grantedAt"] = static_cast<long long>(u.grantedAt);
            arr.push(o);
        }
        return arr;
    }};

    commands_["user.add"] = {P::ManageUsers, true, [this](const Json& a, const Peer& peer) {
        std::string name = reqString(a, "name");
        auto role = roleFromString(reqString(a, "role"));
        if (!role) throw AppError(kExitUsage, "неизвестная роль; допустимо: viewer, operator, editor, admin");
        if (!::getpwnam(name.c_str())) throw AppError(kExitUsage, "пользователь ОС " + name + " не существует");
        db_.setUser(name, *role, peer.user);
        Json o = Json::object();
        o["name"] = name;
        o["role"] = toString(*role);
        return o;
    }};

    commands_["user.remove"] = {P::ManageUsers, true, [this](const Json& a, const Peer&) {
        std::string name = reqString(a, "name");
        if (!db_.removeUser(name)) throw AppError(kExitUsage, "пользователю " + name + " роль не назначена");
        return Json(name);
    }};

    commands_["audit.list"] = {P::ViewAudit, false, [this](const Json& a, const Peer&) {
        int limit = static_cast<int>(a.getInt("limit", 30));
        if (limit < 1 || limit > 10000) limit = 30;
        Json arr = Json::array();
        for (const auto& r : db_.listAudit(limit)) {
            Json o = Json::object();
            o["id"] = r.id;
            o["ts"] = static_cast<long long>(r.ts);
            o["user"] = r.user;
            o["role"] = r.role;
            o["command"] = r.command;
            o["details"] = r.details;
            o["result"] = r.result;
            arr.push(o);
        }
        return arr;
    }};
}

}  // namespace tsch
