#include "scheduler.hpp"

#include <vector>

#include "../common/log.hpp"
#include "../common/util.hpp"
#include "../core/cron.hpp"

namespace tsch {

Scheduler::Scheduler(Database& db, ProcessRunner& runner, const DaemonConfig& cfg)
    : db_(db), runner_(runner), cfg_(cfg) {}

// ---------------------------------------------------------------------------
// Восстановление после сбоя службы
// ---------------------------------------------------------------------------
void Scheduler::recover() {
    for (const RunRec& rec : db_.activeRuns()) {
        ActiveRun ar;
        ar.rec = rec;
        try {
            ar.plan = RunPlan(TaskGraph::fromJson(Json::parse(rec.snapshot)));
        } catch (const std::exception& e) {
            logError("запуск #" + std::to_string(rec.id) + ": повреждён снимок графа (" + e.what() + "), помечен Failed");
            db_.finishRun(rec.id, "Failed", nowMs());
            continue;
        }
        int adopted = 0, finishedWhileDown = 0, lost = 0, pending = 0;
        for (TaskRunRec tr : db_.taskRuns(rec.id)) {
            TaskStatus st = taskStatusFromString(tr.status);
            if (st == TaskStatus::Running) {
                // Служба могла упасть между fork() и записью PID — берём PID из файла shim'а
                if (tr.pid == 0) {
                    if (auto p = runner_.readPidFile(rec.id, tr.taskId, tr.attempt)) {
                        tr.pid = p->pid;
                        tr.pidStart = p->startTime;
                        db_.updateTaskRun(tr);
                    }
                }
                if (runner_.readOutcome(rec.id, tr.taskId, tr.attempt)) ++finishedWhileDown;
                else if (ProcessRunner::isAlive({tr.pid, tr.pidStart})) ++adopted;
                else ++lost;
            } else if (st == TaskStatus::Pending) {
                ++pending;
            }
            ar.plan.setStatus(tr.taskId, st);
            ar.tasks[tr.taskId] = tr;
        }
        db_.markRunRecovered(rec.id);
        std::string summary = "восстановлен запуск #" + std::to_string(rec.id) + ": подхвачено выполняющихся задач — " +
                              std::to_string(adopted) + ", завершились во время простоя — " +
                              std::to_string(finishedWhileDown) + ", потеряно — " + std::to_string(lost) +
                              ", ожидают запуска — " + std::to_string(pending);
        logWarn(summary);
        db_.audit("tsch", "system", "recover", "run #" + std::to_string(rec.id), summary);
        runs_[rec.id] = std::move(ar);
    }
    // Сразу обрабатываем результаты, появившиеся за время простоя
    pollRunning();
}

// ---------------------------------------------------------------------------
// Запуск и отмена
// ---------------------------------------------------------------------------
long long Scheduler::startRun(const std::string& trigger, const std::string& target, const std::string& user) {
    TaskGraph g = db_.loadGraph();
    if (!target.empty()) {
        try {
            g = g.subgraphFor(target);
        } catch (const GraphError& e) {
            throw AppError(kExitUsage, e.what());
        }
    }
    if (g.empty()) throw AppError(kExitUsage, "граф задач пуст — нечего запускать");
    auto errors = g.validate();
    if (!errors.empty()) throw AppError(kExitUsage, "конфигурация некорректна, запуск отклонён:\n  " + join(errors, "\n  "));

    long long id = db_.createRun(trigger, target, user, g);
    ActiveRun ar;
    ar.rec = *db_.getRun(id);
    ar.plan = RunPlan(g);
    for (const Task* t : g.tasks()) {
        TaskRunRec tr;
        tr.runId = id;
        tr.taskId = t->id;
        ar.tasks[t->id] = tr;
    }
    runs_[id] = std::move(ar);
    logInfo("запуск #" + std::to_string(id) + " начат (" + trigger + ", " + user + "), задач: " + std::to_string(g.size()) +
            (target.empty() ? "" : ", цель: " + target));
    dispatch();
    return id;
}

void Scheduler::cancelRun(long long runId) {
    auto it = runs_.find(runId);
    if (it == runs_.end()) throw AppError(kExitUsage, "запуск #" + std::to_string(runId) + " не выполняется");
    ActiveRun& ar = it->second;
    for (const auto& id : ar.plan.cancelPending()) {
        TaskRunRec& tr = ar.tasks[id];
        tr.status = "Cancelled";
        tr.reason = "запуск отменён до старта задачи";
        tr.finishedAt = nowMs();
        db_.updateTaskRun(tr);
    }
    for (auto& kv : ar.tasks) {
        if (kv.second.status == "Running") runner_.requestStop({kv.second.pid, kv.second.pidStart});
    }
    logInfo("запуск #" + std::to_string(runId) + ": запрошена отмена");
    if (finishIfDone(ar)) runs_.erase(it);
}

// ---------------------------------------------------------------------------
// Цикл планировщика
// ---------------------------------------------------------------------------
void Scheduler::tick() {
    checkSchedules(nowSec());
    pollRunning();
    dispatch();
}

void Scheduler::checkSchedules(std::time_t now) {
    std::time_t minute = now - now % 60;
    if (minute == lastCronMinute_) return;  // расписания проверяем один раз в минуту
    lastCronMinute_ = minute;
    for (const ScheduleRec& s : db_.listSchedules()) {
        if (!s.enabled || s.lastFire >= minute) continue;
        CronExpr expr;
        try {
            expr = CronExpr::parse(s.cron);
        } catch (const CronError& e) {
            logError("расписание " + s.name + ": " + e.what());
            continue;
        }
        if (!expr.matches(minute)) continue;
        // Отмечаем срабатывание ДО запуска: после сбоя службы расписание не сработает дважды
        db_.setScheduleLastFire(s.name, minute);
        const std::string trigger = "cron:" + s.name;
        bool overlapping = false;
        for (const auto& kv : runs_)
            if (kv.second.rec.trigger == trigger) overlapping = true;
        if (overlapping) {
            logWarn("расписание " + s.name + ": пропуск — предыдущий запуск ещё выполняется");
            db_.audit("cron", "system", "schedule.fire", s.name, "пропущено: предыдущий запуск не завершён");
            continue;
        }
        try {
            long long id = startRun(trigger, s.target, "cron");
            db_.audit("cron", "system", "schedule.fire", s.name, "запуск #" + std::to_string(id));
        } catch (const AppError& e) {
            logError("расписание " + s.name + ": " + e.what());
            db_.audit("cron", "system", "schedule.fire", s.name, std::string("ошибка: ") + e.what());
        }
    }
}

void Scheduler::pollRunning() {
    runner_.reapChildren();
    std::vector<long long> done;
    for (auto& kv : runs_) {
        ActiveRun& ar = kv.second;
        for (auto& tkv : ar.tasks) {
            TaskRunRec& tr = tkv.second;
            if (tr.status != "Running") continue;
            auto outcome = runner_.readOutcome(ar.rec.id, tr.taskId, tr.attempt);
            if (!outcome && !ProcessRunner::isAlive({tr.pid, tr.pidStart})) {
                // Процесс исчез: перечитываем файл (shim мог записать его только что)
                outcome = runner_.readOutcome(ar.rec.id, tr.taskId, tr.attempt);
                if (!outcome) {
                    TaskOutcome lost;
                    lost.kind = "lost";
                    lost.message = "процесс задачи потерян (сбой службы или перезагрузка ОС), итог неизвестен";
                    lost.finishedAt = nowMs();
                    outcome = lost;
                }
            }
            if (outcome) completeTask(ar, tr, *outcome);
        }
        if (finishIfDone(ar)) done.push_back(kv.first);
    }
    for (long long id : done) runs_.erase(id);
}

void Scheduler::dispatch() {
    size_t running = runningTaskCount();
    for (auto& kv : runs_) {
        ActiveRun& ar = kv.second;
        for (const auto& id : ar.plan.readyTasks()) {
            if (running >= static_cast<size_t>(cfg_.maxParallel)) return;
            startTask(ar, id);
            ++running;
        }
    }
}

void Scheduler::startTask(ActiveRun& ar, const std::string& taskId) {
    const Task& task = ar.plan.graph().get(taskId);
    TaskRunRec& tr = ar.tasks[taskId];
    tr.attempt += 1;
    tr.status = "Running";
    tr.pid = 0;
    tr.pidStart = 0;
    tr.exitCode.reset();
    tr.reason.clear();
    tr.startedAt = nowMs();
    tr.finishedAt = 0;
    ar.plan.markRunning(taskId);
    db_.updateTaskRun(tr);  // фиксируем «Running» до fork(): после сбоя увидим, что задача стартовала
    try {
        ProcessId p = runner_.spawn(ar.rec.id, task, tr.attempt);
        tr.pid = p.pid;
        tr.pidStart = p.startTime;
        db_.updateTaskRun(tr);
        logInfo("запуск #" + std::to_string(ar.rec.id) + ": " + taskId + " -> Running (PID " + std::to_string(p.pid) +
                ", попытка " + std::to_string(tr.attempt) + ")");
    } catch (const AppError& e) {
        TaskOutcome o;
        o.kind = "exec_error";
        o.message = e.what();
        o.finishedAt = nowMs();
        completeTask(ar, tr, o);
    }
}

void Scheduler::completeTask(ActiveRun& ar, TaskRunRec& tr, const TaskOutcome& o) {
    const std::string runTag = "запуск #" + std::to_string(ar.rec.id) + ": ";
    tr.finishedAt = o.finishedAt ? o.finishedAt : nowMs();
    if (o.kind == "exit") tr.exitCode = o.code;
    else tr.exitCode.reset();

    if (o.succeeded()) {
        tr.status = "Succeeded";
        tr.reason.clear();
        ar.plan.markSucceeded(tr.taskId);
        db_.updateTaskRun(tr);
        logInfo(runTag + tr.taskId + " -> Succeeded (" + formatDuration(tr.finishedAt - tr.startedAt) + ")");
        return;
    }
    if (o.kind == "cancelled") {
        tr.status = "Cancelled";
        tr.reason = o.describe();
        ar.plan.markCancelled(tr.taskId);
        db_.updateTaskRun(tr);
        logInfo(runTag + tr.taskId + " -> Cancelled");
        return;
    }
    const Task& task = ar.plan.graph().get(tr.taskId);
    if (tr.attempt <= task.retries) {
        tr.status = "Pending";
        tr.reason = o.describe() + "; будет повтор (" + std::to_string(tr.attempt + 1) + " из " +
                    std::to_string(task.retries + 1) + ")";
        ar.plan.markPendingForRetry(tr.taskId);
        db_.updateTaskRun(tr);
        logWarn(runTag + tr.taskId + ": " + tr.reason);
        return;
    }
    tr.status = "Failed";
    tr.reason = o.describe();
    db_.updateTaskRun(tr);
    logWarn(runTag + tr.taskId + " -> Failed: " + tr.reason);
    for (const auto& s : ar.plan.markFailed(tr.taskId)) {
        TaskRunRec& sr = ar.tasks[s];
        sr.status = "Skipped";
        sr.reason = "не запускалась: предшественник " + tr.taskId + " завершился неуспешно";
        sr.finishedAt = nowMs();
        db_.updateTaskRun(sr);
        logInfo(runTag + s + " -> Skipped");
    }
}

bool Scheduler::finishIfDone(ActiveRun& ar) {
    if (!ar.plan.finished()) return false;
    std::string status = ar.plan.count(TaskStatus::Cancelled) > 0 ? "Cancelled"
                         : ar.plan.allSucceeded()                 ? "Succeeded"
                                                                  : "Failed";
    db_.finishRun(ar.rec.id, status, nowMs());
    logInfo("запуск #" + std::to_string(ar.rec.id) + " завершён: " + status +
            " (успешно " + std::to_string(ar.plan.count(TaskStatus::Succeeded)) + ", ошибок " +
            std::to_string(ar.plan.count(TaskStatus::Failed)) + ", пропущено " +
            std::to_string(ar.plan.count(TaskStatus::Skipped)) + ", отменено " +
            std::to_string(ar.plan.count(TaskStatus::Cancelled)) + ")");
    // Ограничиваем историю и удаляем журналы старых запусков
    for (long long old : db_.pruneHistory(cfg_.historyLimit)) runner_.removeRunDir(old);
    return true;
}

size_t Scheduler::runningTaskCount() const {
    size_t n = 0;
    for (const auto& kv : runs_) n += kv.second.plan.count(TaskStatus::Running);
    return n;
}

Json Scheduler::status() const {
    Json active = Json::array();
    Json running = Json::array();
    int64_t now = nowMs();
    for (const auto& kv : runs_) {
        const ActiveRun& ar = kv.second;
        Json r = Json::object();
        r["id"] = ar.rec.id;
        r["trigger"] = ar.rec.trigger;
        r["target"] = ar.rec.target;
        r["startedBy"] = ar.rec.startedBy;
        r["startedAt"] = static_cast<long long>(ar.rec.startedAt);
        r["recovered"] = ar.rec.recovered;
        r["total"] = static_cast<long long>(ar.plan.statuses().size());
        Json counts = Json::object();
        for (TaskStatus s : {TaskStatus::Pending, TaskStatus::Running, TaskStatus::Succeeded, TaskStatus::Failed,
                             TaskStatus::Skipped, TaskStatus::Cancelled})
            counts[toString(s)] = static_cast<long long>(ar.plan.count(s));
        r["counts"] = counts;
        active.push(r);
        for (const auto& tkv : ar.tasks) {
            const TaskRunRec& tr = tkv.second;
            if (tr.status != "Running") continue;
            Json t = Json::object();
            t["run"] = ar.rec.id;
            t["task"] = tr.taskId;
            t["pid"] = tr.pid;
            t["attempt"] = tr.attempt;
            t["startedAt"] = static_cast<long long>(tr.startedAt);
            t["elapsedMs"] = static_cast<long long>(now - tr.startedAt);
            t["timeoutSec"] = ar.plan.graph().get(tr.taskId).timeoutSec;
            running.push(t);
        }
    }
    Json out = Json::object();
    out["activeRuns"] = active;
    out["running"] = running;
    out["maxParallel"] = cfg_.maxParallel;
    return out;
}

}  // namespace tsch
