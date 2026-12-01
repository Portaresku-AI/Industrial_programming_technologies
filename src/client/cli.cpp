#include "cli.hpp"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <time.h>
#include <unistd.h>

#include "../common/daemon_config.hpp"
#include "../common/json.hpp"
#include "../common/util.hpp"
#include "../core/task_graph.hpp"
#include "../daemon/server.hpp"

namespace tsch {

namespace {

// ---------------------------------------------------------------------------
// Справка
// ---------------------------------------------------------------------------
const char* kHelp = R"(tsch — планировщик задач с зависимостями (DAG) и расписанием (cron)

Использование: tsch <команда> [параметры] [--socket <путь>] [--json]

Настройка графа (роль editor или admin):
  add <id> --exe <путь> [--workdir <каталог>] [--timeout <с>] [--retries <n>]
      [--after <id>]... [-- арг1 арг2 ...]   добавить задачу; всё после -- — аргументы программы
  edit <id> [--exe <путь>] [--workdir <каталог>] [--timeout <с>] [--retries <n>]
      [--clear-args | -- арг1 ...]           изменить параметры задачи
  remove <id>                                удалить задачу (если от неё никто не зависит)
  depend <id> --on <предшественник>          добавить зависимость: предшественник -> id
  undepend <id> --on <предшественник>        удалить зависимость
  import <файл.json>                         заменить граф содержимым JSON-файла
  schedule add <имя> --cron "<выражение>" [--target <id>]   добавить расписание
  schedule remove <имя>                      удалить расписание

Просмотр (любая роль):
  list                                       задачи, зависимости и расписания
  validate [--file <файл.json>]              проверить граф (или локальный файл без службы)
  export [<файл.json>]                       выгрузить граф в JSON (по умолчанию — на экран)
  schedule list                              расписания и время следующего срабатывания

Выполнение (роль operator или admin):
  run [--target <id>] [--wait]               запустить граф (или цель с её предшественниками)
  cancel <run-id>                            отменить выполняющийся запуск
  schedule enable|disable <имя>              включить / выключить расписание

Мониторинг (любая роль):
  status                                     состояние службы, активные запуски, расписания
  watch [<run-id>] [--interval <с>]          мониторинг в реальном времени (Ctrl+C — выход)
  runs [--limit <n>]                         история запусков
  show <run-id>                              подробности запуска: статусы, коды, длительность
  logs <run-id> [<task-id>] [--tail <байт>]  вывод (stdout/stderr) задач запуска
  stats                                      статистика успешности и длительности задач

Администрирование (роль admin):
  user list | user add <пользователь> --role <viewer|operator|editor|admin> | user remove <пользователь>
  audit [--limit <n>]                        журнал аудита (кто, когда, что сделал)

Прочее:
  whoami                                     ваша роль и права
  daemon [--config <файл>]                   запустить службу (обычно через systemd)
  help, version

Коды завершения: 0 — успех; 1 — запуск завершился с Failed/Skipped/Cancelled;
2 — ошибка аргументов или конфигурации; 3 — внутренняя ошибка; 4 — доступ запрещён;
5 — служба недоступна.

Пример цепочки prepare -> check -> report:
  tsch add prepare --exe /opt/tsch/examples/tasks/prepare.sh
  tsch add check   --exe /opt/tsch/examples/tasks/check.sh --after prepare
  tsch add report  --exe /opt/tsch/examples/tasks/report.sh --after check -- "итоговый отчёт.txt"
  tsch validate && tsch run --wait
  tsch schedule add nightly --cron "0 3 * * *" --target report
)";

// ---------------------------------------------------------------------------
// Цвета (только если вывод — терминал и не задан NO_COLOR)
// ---------------------------------------------------------------------------
bool useColor() {
    static int v = -1;
    if (v < 0) v = (::isatty(1) && !std::getenv("NO_COLOR")) ? 1 : 0;
    return v == 1;
}

std::string paint(const std::string& s, const char* code) {
    return useColor() ? std::string("\033[") + code + "m" + s + "\033[0m" : s;
}

std::string bold(const std::string& s) { return paint(s, "1"); }

std::string colorStatus(const std::string& st) {
    if (st == "Succeeded") return paint(st, "32");
    if (st == "Failed") return paint(st, "31");
    if (st == "Skipped") return paint(st, "33");
    if (st == "Running") return paint(st, "36");
    if (st == "Cancelled") return paint(st, "35");
    return st;
}

// ---------------------------------------------------------------------------
// Таблица с выравниванием (учитывает UTF-8 и ANSI-коды цвета)
// ---------------------------------------------------------------------------
size_t visibleWidth(const std::string& s) {
    std::string plain;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\033') {
            while (i < s.size() && s[i] != 'm') ++i;
            continue;
        }
        plain += s[i];
    }
    return displayWidth(plain);
}

class Table {
public:
    explicit Table(std::vector<std::string> headers) : headers_(std::move(headers)) {}
    void add(std::vector<std::string> row) { rows_.push_back(std::move(row)); }
    bool empty() const { return rows_.empty(); }
    void print() const {
        std::vector<size_t> w(headers_.size(), 0);
        for (size_t i = 0; i < headers_.size(); ++i) w[i] = visibleWidth(headers_[i]);
        for (const auto& r : rows_)
            for (size_t i = 0; i < r.size() && i < w.size(); ++i) w[i] = std::max(w[i], visibleWidth(r[i]));
        auto line = [&](const std::vector<std::string>& r, bool header) {
            std::string out;
            for (size_t i = 0; i < r.size(); ++i) {
                std::string cell = header ? bold(r[i]) : r[i];
                out += cell;
                if (i + 1 < r.size()) out += std::string(w[i] - visibleWidth(r[i]) + 2, ' ');
            }
            std::cout << out << "\n";
        };
        line(headers_, true);
        for (const auto& r : rows_) line(r, false);
    }

private:
    std::vector<std::string> headers_;
    std::vector<std::vector<std::string>> rows_;
};

std::string msTime(long long ms) { return ms > 0 ? formatTime(static_cast<std::time_t>(ms / 1000)) : "-"; }

std::string duration(long long startMs, long long endMs) {
    if (startMs <= 0) return "-";
    if (endMs <= 0) endMs = nowMs();
    return formatDuration(endMs - startMs);
}

// ---------------------------------------------------------------------------
// Разбор аргументов
// ---------------------------------------------------------------------------
struct Args {
    std::vector<std::string> pos;
    std::map<std::string, std::vector<std::string>> opts;
    std::set<std::string> flags;
    std::vector<std::string> rest;  // всё после "--"
    bool hasRest = false;

    bool has(const std::string& k) const { return opts.count(k) || flags.count(k); }
    std::string get(const std::string& k, const std::string& def = "") const {
        auto it = opts.find(k);
        return it == opts.end() ? def : it->second.back();
    }
    std::vector<std::string> all(const std::string& k) const {
        auto it = opts.find(k);
        return it == opts.end() ? std::vector<std::string>{} : it->second;
    }
};

Args parseArgs(const std::vector<std::string>& in, std::set<std::string> valueOpts, std::set<std::string> flagOpts) {
    valueOpts.insert("--socket");
    flagOpts.insert("--json");
    Args a;
    for (size_t i = 0; i < in.size(); ++i) {
        const std::string& s = in[i];
        if (s == "--") {
            a.hasRest = true;
            a.rest.assign(in.begin() + static_cast<long>(i) + 1, in.end());
            break;
        }
        if (startsWith(s, "--")) {
            if (valueOpts.count(s)) {
                if (i + 1 >= in.size()) throw AppError(kExitUsage, "параметр " + s + " требует значения");
                a.opts[s].push_back(in[++i]);
            } else if (flagOpts.count(s)) {
                a.flags.insert(s);
            } else {
                throw AppError(kExitUsage, "неизвестный параметр " + s + " (см. tsch help)");
            }
            continue;
        }
        a.pos.push_back(s);
    }
    return a;
}

void expectPositional(const Args& a, size_t min, size_t max, const std::string& usage) {
    if (a.pos.size() < min || a.pos.size() > max) throw AppError(kExitUsage, "использование: tsch " + usage);
}

int intOpt(const Args& a, const std::string& k, int def, int lo, int hi) {
    if (!a.opts.count(k)) return def;
    long long v;
    if (!parseInt(a.get(k), v) || v < lo || v > hi)
        throw AppError(kExitUsage, "параметр " + k + ": ожидается целое число " + std::to_string(lo) + ".." + std::to_string(hi));
    return static_cast<int>(v);
}

long long runIdArg(const std::string& s) {
    std::string t = !s.empty() && s[0] == '#' ? s.substr(1) : s;
    long long v;
    if (!parseInt(t, v) || v <= 0) throw AppError(kExitUsage, "неверный номер запуска: " + s);
    return v;
}

// ---------------------------------------------------------------------------
// Вызов службы
// ---------------------------------------------------------------------------
class Client {
public:
    explicit Client(const Args& a) : socket_(resolveClientSocket(a.get("--socket"))), json_(a.flags.count("--json")) {}

    Json call(const std::string& cmd, const Json& args = Json::object()) const {
        Json req = Json::object();
        req["cmd"] = cmd;
        req["args"] = args;
        Json resp = sendRequest(socket_, req);
        if (!resp.getBool("ok")) throw AppError(static_cast<int>(resp.getInt("code", kExitInternal)), resp.getString("error", "ошибка службы"));
        return resp["data"];
    }
    bool json() const { return json_; }

private:
    std::string socket_;
    bool json_;
};

void ok(const std::string& msg) { std::cout << paint("✔ ", "32") << msg << "\n"; }

// ---------------------------------------------------------------------------
// Команды настройки
// ---------------------------------------------------------------------------
int cmdList(const Client& c) {
    Json d = c.call("task.list");
    if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
    const auto& tasks = d["tasks"].items();
    if (tasks.empty()) {
        std::cout << "Задач нет\n";
    } else {
        Table t({"ID", "ПРОГРАММА", "АРГУМЕНТЫ", "ЗАВИСИТ ОТ", "ТАЙМ-АУТ", "ПОВТОРЫ", "КАТАЛОГ"});
        for (const auto& task : tasks) {
            std::vector<std::string> args;
            for (const auto& s : task["args"].asStringList()) args.push_back(quoteArg(s));
            long long to = task.getInt("timeoutSec", 0);
            t.add({task.getString("id"), task.getString("executable"), args.empty() ? "-" : join(args, " "),
                   task["dependsOn"].size() ? join(task["dependsOn"].asStringList(), ", ") : "-",
                   to ? std::to_string(to) + " с" : "-", std::to_string(task.getInt("retries", 0)),
                   task.getString("workdir", "-")});
        }
        t.print();
    }
    if (d["schedules"].size()) {
        std::cout << "\n" << bold("Расписания:") << "\n";
        Table s({"ИМЯ", "CRON", "ЦЕЛЬ", "ВКЛ", "СЛЕДУЮЩИЙ ЗАПУСК"});
        for (const auto& sc : d["schedules"].items())
            s.add({sc.getString("name"), sc.getString("cron"), sc.getString("target").empty() ? "(весь граф)" : sc.getString("target"),
                   sc.getBool("enabled") ? "да" : "нет", formatTime(static_cast<std::time_t>(sc.getInt("nextFire")))});
        s.print();
    }
    return kExitOk;
}

int cmdAdd(const Args& a, const Client& c) {
    expectPositional(a, 1, 1, "add <id> --exe <путь> [-- аргументы]");
    if (!a.opts.count("--exe")) throw AppError(kExitUsage, "не указан --exe <абсолютный путь к программе>");
    Json args = Json::object();
    args["id"] = a.pos[0];
    args["executable"] = a.get("--exe");
    args["args"] = Json(a.rest);
    if (a.opts.count("--workdir")) args["workdir"] = a.get("--workdir");
    args["timeoutSec"] = intOpt(a, "--timeout", 0, 0, 604800);
    args["retries"] = intOpt(a, "--retries", 0, 0, 10);
    args["after"] = Json(a.all("--after"));
    c.call("task.add", args);
    ok("задача " + a.pos[0] + " добавлена" + (a.all("--after").empty() ? "" : " (после " + join(a.all("--after"), ", ") + ")"));
    return kExitOk;
}

int cmdEdit(const Args& a, const Client& c) {
    expectPositional(a, 1, 1, "edit <id> [--exe ...] [--timeout ...] [--retries ...] [--clear-args | -- аргументы]");
    Json args = Json::object();
    args["id"] = a.pos[0];
    if (a.opts.count("--exe")) args["executable"] = a.get("--exe");
    if (a.opts.count("--workdir")) args["workdir"] = a.get("--workdir");
    if (a.opts.count("--timeout")) args["timeoutSec"] = intOpt(a, "--timeout", 0, 0, 604800);
    if (a.opts.count("--retries")) args["retries"] = intOpt(a, "--retries", 0, 0, 10);
    if (a.hasRest) args["args"] = Json(a.rest);
    if (a.flags.count("--clear-args")) args["args"] = Json::array();
    if (args.size() == 1) throw AppError(kExitUsage, "не указано, что изменить (см. tsch help)");
    c.call("task.edit", args);
    ok("задача " + a.pos[0] + " изменена");
    return kExitOk;
}

int cmdDepend(const Args& a, const Client& c, bool add) {
    std::string name = add ? "depend" : "undepend";
    expectPositional(a, 1, 1, name + " <id> --on <предшественник>");
    if (!a.opts.count("--on")) throw AppError(kExitUsage, "использование: tsch " + name + " <id> --on <предшественник>");
    for (const auto& on : a.all("--on")) {
        Json args = Json::object();
        args["id"] = a.pos[0];
        args["on"] = on;
        c.call(add ? "task.depend" : "task.undepend", args);
        ok(std::string(add ? "добавлена" : "удалена") + " зависимость " + on + " -> " + a.pos[0]);
    }
    return kExitOk;
}

void printValidation(const Json& d) {
    if (d.getBool("valid")) {
        ok("конфигурация корректна: задач " + std::to_string(d.getInt("tasks")) + ", связей " + std::to_string(d.getInt("edges")));
        std::cout << "Порядок выполнения (при последовательном запуске): " << join(d["order"].asStringList(), " → ") << "\n";
    } else {
        std::cout << paint("✘ конфигурация некорректна:", "31") << "\n";
        for (const auto& e : d["errors"].asStringList()) std::cout << "  - " << e << "\n";
    }
}

int cmdValidate(const Args& a, const Client& c) {
    expectPositional(a, 0, 0, "validate [--file <файл.json>]");
    Json d;
    if (a.opts.count("--file")) {
        // Локальная проверка файла: служба не нужна
        d = Json::object();
        std::vector<std::string> errors;
        TaskGraph g;
        try {
            g = TaskGraph::fromJson(Json::parse(readFile(a.get("--file"))));
            errors = g.validate();
            if (g.empty()) errors.push_back("граф задач пуст");
        } catch (const std::exception& e) {
            errors.push_back(e.what());
        }
        d["valid"] = errors.empty();
        d["errors"] = Json(errors);
        d["tasks"] = static_cast<long long>(g.size());
        d["edges"] = static_cast<long long>(g.edgeCount());
        d["order"] = Json(errors.empty() ? g.topologicalOrder() : std::vector<std::string>{});
    } else {
        d = c.call("config.validate");
    }
    if (c.json()) std::cout << d.dump(2) << "\n";
    else printValidation(d);
    return d.getBool("valid") ? kExitOk : kExitUsage;
}

int cmdImport(const Args& a, const Client& c) {
    expectPositional(a, 1, 1, "import <файл.json>");
    Json args = Json::object();
    args["config"] = Json::parse(readFile(a.pos[0]));
    Json d = c.call("config.import", args);
    ok("граф заменён: задач " + std::to_string(d.getInt("tasks")) + ", связей " + std::to_string(d.getInt("edges")));
    return kExitOk;
}

int cmdExport(const Args& a, const Client& c) {
    expectPositional(a, 0, 1, "export [<файл.json>]");
    Json d = c.call("config.export");
    if (a.pos.empty()) {
        std::cout << d.dump(2) << "\n";
    } else {
        writeFileAtomic(a.pos[0], d.dump(2) + "\n", 0644);
        ok("граф сохранён в " + a.pos[0]);
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------
// Выполнение и мониторинг
// ---------------------------------------------------------------------------
void sleepSec(double s) {
    timespec ts{static_cast<time_t>(s), static_cast<long>((s - static_cast<long>(s)) * 1e9)};
    ::nanosleep(&ts, nullptr);
}

void printRunTasks(const Json& run) {
    Table t({"ЗАДАЧА", "СТАТУС", "ПОПЫТКА", "КОД", "ДЛИТЕЛЬНОСТЬ", "НАЧАЛО", "ПРИЧИНА / ПОЯСНЕНИЕ"});
    for (const auto& tr : run["tasks"].items()) {
        t.add({tr.getString("task"), colorStatus(tr.getString("status")),
               tr.getInt("attempt") ? std::to_string(tr.getInt("attempt")) : "-",
               tr["exitCode"].isNull() ? "-" : std::to_string(tr["exitCode"].asInt()),
               duration(tr.getInt("startedAt"), tr.getString("status") == "Running" ? 0 : tr.getInt("finishedAt")),
               msTime(tr.getInt("startedAt")), tr.getString("reason").empty() ? "" : tr.getString("reason")});
    }
    t.print();
}

std::string runSummary(const Json& run) {
    std::map<std::string, int> cnt;
    for (const auto& tr : run["tasks"].items()) cnt[tr.getString("status")]++;
    std::string s;
    for (const char* st : {"Succeeded", "Failed", "Skipped", "Cancelled", "Running", "Pending"})
        if (cnt[st]) s += (s.empty() ? "" : ", ") + colorStatus(st) + ": " + std::to_string(cnt[st]);
    return s;
}

int finalCode(const Json& run) { return run.getString("status") == "Succeeded" ? kExitOk : kExitTasksFailed; }

int cmdShow(const Args& a, const Client& c) {
    expectPositional(a, 1, 1, "show <run-id>");
    Json args = Json::object();
    args["id"] = runIdArg(a.pos[0]);
    Json r = c.call("run.show", args);
    if (c.json()) { std::cout << r.dump(2) << "\n"; return kExitOk; }
    std::cout << bold("Запуск #" + std::to_string(r.getInt("id"))) << "  " << colorStatus(r.getString("status"))
              << "  (" << r.getString("trigger") << ", пользователь " << r.getString("startedBy")
              << (r.getString("target").empty() ? "" : ", цель " + r.getString("target")) << ")\n";
    std::cout << "Начало: " << msTime(r.getInt("startedAt")) << "   Окончание: " << msTime(r.getInt("finishedAt"))
              << "   Длительность: " << duration(r.getInt("startedAt"), r.getInt("finishedAt"));
    if (r.getInt("recovered")) std::cout << paint("   восстановлен после сбоя службы: " + std::to_string(r.getInt("recovered")) + " раз", "33");
    std::cout << "\n\n";
    printRunTasks(r);
    std::cout << "\nИтог: " << runSummary(r) << "\n";
    return kExitOk;
}

int followRun(const Client& c, long long id) {
    Json args = Json::object();
    args["id"] = id;
    std::map<std::string, std::string> last;
    while (true) {
        Json r = c.call("run.show", args);
        for (const auto& tr : r["tasks"].items()) {
            std::string task = tr.getString("task"), st = tr.getString("status");
            std::string key = st + "#" + std::to_string(tr.getInt("attempt"));
            if (last[task] == key) continue;
            last[task] = key;
            if (st == "Pending" && tr.getInt("attempt") == 0) continue;
            std::string extra = tr.getString("reason").empty() ? "" : " — " + tr.getString("reason");
            std::cout << "[" << formatTime(nowSec()).substr(11) << "] " << padRight(task, 16) << " " << colorStatus(st) << extra << "\n";
        }
        if (!r.getBool("active") && r.getString("status") != "Running") {
            std::cout << "\nЗапуск #" << id << " завершён: " << colorStatus(r.getString("status")) << " за "
                      << duration(r.getInt("startedAt"), r.getInt("finishedAt")) << "\n";
            printRunTasks(r);
            std::cout << "\nИтог: " << runSummary(r) << "\n";
            return finalCode(r);
        }
        sleepSec(0.5);
    }
}

int cmdRun(const Args& a, const Client& c) {
    expectPositional(a, 0, 0, "run [--target <id>] [--wait]");
    Json args = Json::object();
    if (a.opts.count("--target")) args["target"] = a.get("--target");
    Json d = c.call("run.start", args);
    long long id = d.getInt("runId");
    ok("запуск #" + std::to_string(id) + " начат");
    if (!a.flags.count("--wait")) {
        std::cout << "Отслеживание: tsch watch " << id << "   Итог: tsch show " << id << "\n";
        return kExitOk;
    }
    return followRun(c, id);
}

int cmdCancel(const Args& a, const Client& c) {
    expectPositional(a, 1, 1, "cancel <run-id>");
    Json args = Json::object();
    args["id"] = runIdArg(a.pos[0]);
    c.call("run.cancel", args);
    ok("отмена запуска #" + std::to_string(args.getInt("id")) + " запрошена");
    return kExitOk;
}

int cmdRuns(const Args& a, const Client& c) {
    Json args = Json::object();
    args["limit"] = intOpt(a, "--limit", 20, 1, 1000);
    Json d = c.call("run.list", args);
    if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
    if (!d.size()) { std::cout << "Запусков ещё не было\n"; return kExitOk; }
    Table t({"№", "СТАТУС", "ИСТОЧНИК", "КТО", "ЦЕЛЬ", "НАЧАЛО", "ДЛИТЕЛЬНОСТЬ", "ЗАДАЧИ"});
    for (const auto& r : d.items()) {
        std::string counts;
        for (const auto& k : r["counts"].keys())
            counts += (counts.empty() ? "" : " ") + k.substr(0, 4) + ":" + std::to_string(r["counts"][k].asInt());
        t.add({std::to_string(r.getInt("id")), colorStatus(r.getString("status")), r.getString("trigger"),
               r.getString("startedBy"), r.getString("target").empty() ? "-" : r.getString("target"),
               msTime(r.getInt("startedAt")), duration(r.getInt("startedAt"), r.getInt("finishedAt")), counts});
    }
    t.print();
    return kExitOk;
}

std::string progressBar(const Json& counts, long long total) {
    long long done = counts.getInt("Succeeded") + counts.getInt("Failed") + counts.getInt("Skipped") + counts.getInt("Cancelled");
    const int width = 20;
    int filled = total ? static_cast<int>(done * width / total) : 0;
    std::string bar = "[" + paint(std::string(static_cast<size_t>(filled), '#'), "32") +
                      std::string(static_cast<size_t>(width - filled), '.') + "] ";
    return bar + std::to_string(done) + "/" + std::to_string(total);
}

void printStatus(const Json& s) {
    const Json& d = s["daemon"];
    std::cout << bold("Служба tsch ") << d.getString("version") << "  PID " << d.getInt("pid") << "  работает "
              << formatDuration(d.getInt("uptimeSec") * 1000) << "  (учётная запись " << d.getString("serviceUser")
              << ", параллельно до " << s.getInt("maxParallel") << " задач)\n\n";

    std::cout << bold("Активные запуски:") << "\n";
    if (!s["activeRuns"].size()) std::cout << "  нет\n";
    for (const auto& r : s["activeRuns"].items()) {
        std::cout << "  #" << r.getInt("id") << "  " << progressBar(r["counts"], r.getInt("total")) << "  "
                  << r.getString("trigger") << " (" << r.getString("startedBy") << ")  идёт "
                  << duration(r.getInt("startedAt"), 0)
                  << (r.getInt("recovered") ? paint("  [восстановлен после сбоя]", "33") : "") << "\n";
    }
    std::cout << "\n" << bold("Выполняются сейчас:") << "\n";
    if (!s["running"].size()) {
        std::cout << "  нет\n";
    } else {
        Table t({"  ЗАПУСК", "ЗАДАЧА", "PID", "ПОПЫТКА", "ИДЁТ", "ТАЙМ-АУТ"});
        for (const auto& r : s["running"].items())
            t.add({"  #" + std::to_string(r.getInt("run")), r.getString("task"), std::to_string(r.getInt("pid")),
                   std::to_string(r.getInt("attempt")), formatDuration(r.getInt("elapsedMs")),
                   r.getInt("timeoutSec") ? std::to_string(r.getInt("timeoutSec")) + " с" : "-"});
        t.print();
    }
    if (s["schedules"].size()) {
        std::cout << "\n" << bold("Расписания:") << "\n";
        Table t({"  ИМЯ", "CRON", "ЦЕЛЬ", "ВКЛ", "СЛЕДУЮЩИЙ ЗАПУСК"});
        for (const auto& sc : s["schedules"].items())
            t.add({"  " + sc.getString("name"), sc.getString("cron"), sc.getString("target").empty() ? "(весь граф)" : sc.getString("target"),
                   sc.getBool("enabled") ? "да" : "нет", formatTime(static_cast<std::time_t>(sc.getInt("nextFire")))});
        t.print();
    }
    std::cout << "\n" << bold("Последние запуски:") << "\n";
    if (!s["recentRuns"].size()) std::cout << "  нет\n";
    for (const auto& r : s["recentRuns"].items())
        std::cout << "  #" << padRight(std::to_string(r.getInt("id")), 5) << " " << padRight(colorStatus(r.getString("status")), 10)
                  << "  " << msTime(r.getInt("startedAt")) << "  " << r.getString("trigger") << "\n";
}

int cmdStatus(const Client& c) {
    Json s = c.call("status");
    if (c.json()) std::cout << s.dump(2) << "\n";
    else printStatus(s);
    return kExitOk;
}

int cmdWatch(const Args& a, const Client& c) {
    expectPositional(a, 0, 1, "watch [<run-id>] [--interval <с>]");
    int interval = intOpt(a, "--interval", 1, 1, 60);
    long long runId = a.pos.empty() ? 0 : runIdArg(a.pos[0]);
    while (true) {
        Json s = c.call("status");
        Json r;
        if (runId) {
            Json args = Json::object();
            args["id"] = runId;
            r = c.call("run.show", args);
        }
        std::cout << "\033[H\033[2J";  // очистка экрана
        std::cout << bold("tsch watch") << " — " << formatTime(nowSec()) << "  (обновление каждые " << interval
                  << " с, Ctrl+C — выход)\n\n";
        if (runId) {
            std::cout << bold("Запуск #" + std::to_string(runId)) << "  " << colorStatus(r.getString("status")) << "  идёт "
                      << duration(r.getInt("startedAt"), r.getInt("finishedAt")) << "\n\n";
            printRunTasks(r);
            std::cout << "\nИтог: " << runSummary(r) << "\n";
            if (!r.getBool("active") && r.getString("status") != "Running") return finalCode(r);
        } else {
            printStatus(s);
        }
        std::cout.flush();
        sleepSec(interval);
    }
}

int cmdLogs(const Args& a, const Client& c) {
    expectPositional(a, 1, 2, "logs <run-id> [<task-id>] [--tail <байт>]");
    long long run = runIdArg(a.pos[0]);
    std::vector<std::string> tasks;
    if (a.pos.size() == 2) {
        tasks.push_back(a.pos[1]);
    } else {
        Json args = Json::object();
        args["id"] = run;
        Json run = c.call("run.show", args);  // держим объект живым на время цикла
        for (const auto& tr : run["tasks"].items()) tasks.push_back(tr.getString("task"));
    }
    for (const auto& task : tasks) {
        Json args = Json::object();
        args["run"] = run;
        args["task"] = task;
        args["tail"] = intOpt(a, "--tail", 64 * 1024, 1, 1024 * 1024);
        std::string text = c.call("logs", args).asString();
        if (tasks.size() > 1) std::cout << bold("──── " + task + " ────") << "\n";
        std::cout << text;
        if (!text.empty() && text.back() != '\n') std::cout << "\n";
    }
    return kExitOk;
}

int cmdStats(const Client& c) {
    Json d = c.call("stats");
    if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
    std::cout << bold("Запуски по итоговому статусу:") << " ";
    std::string s;
    for (const auto& k : d["runs"].keys()) s += (s.empty() ? "" : ", ") + colorStatus(k) + " " + std::to_string(d["runs"][k].asInt());
    std::cout << (s.empty() ? "нет данных" : s) << "\n\n";
    if (!d["tasks"].size()) return kExitOk;
    Table t({"ЗАДАЧА", "ВСЕГО", "УСПЕХ", "ОШИБКА", "ПРОПУСК", "ОТМЕНА", "УСПЕШНОСТЬ", "СРЕДН.", "МАКС.", "ПОСЛЕДНИЙ"});
    for (const auto& r : d["tasks"].items()) {
        long long total = r.getInt("succeeded") + r.getInt("failed");
        char pct[16];
        std::snprintf(pct, sizeof pct, "%.0f%%", total ? 100.0 * static_cast<double>(r.getInt("succeeded")) / static_cast<double>(total) : 0.0);
        t.add({r.getString("task"), std::to_string(r.getInt("total")), std::to_string(r.getInt("succeeded")),
               std::to_string(r.getInt("failed")), std::to_string(r.getInt("skipped")), std::to_string(r.getInt("cancelled")),
               total ? pct : "-", r.getInt("avgMs") >= 0 ? formatDuration(r.getInt("avgMs")) : "-",
               r.getInt("maxMs") >= 0 ? formatDuration(r.getInt("maxMs")) : "-", msTime(r.getInt("lastFinished"))});
    }
    t.print();
    return kExitOk;
}

// ---------------------------------------------------------------------------
// Расписания, пользователи, аудит
// ---------------------------------------------------------------------------
int cmdSchedule(const Args& a, const Client& c) {
    if (a.pos.empty()) throw AppError(kExitUsage, "использование: tsch schedule list|add|remove|enable|disable ...");
    const std::string sub = a.pos[0];
    if (sub == "list") {
        Json d = c.call("schedule.list");
        if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
        if (!d.size()) { std::cout << "Расписаний нет\n"; return kExitOk; }
        Table t({"ИМЯ", "CRON", "ЦЕЛЬ", "ВКЛ", "ПОСЛЕДНЕЕ СРАБАТЫВАНИЕ", "СЛЕДУЮЩЕЕ", "СОЗДАЛ"});
        for (const auto& s : d.items())
            t.add({s.getString("name"), s.getString("cron"), s.getString("target").empty() ? "(весь граф)" : s.getString("target"),
                   s.getBool("enabled") ? "да" : "нет",
                   s.getBool("fired") ? formatTime(static_cast<std::time_t>(s.getInt("lastFire"))) : "ещё не было",
                   formatTime(static_cast<std::time_t>(s.getInt("nextFire"))), s.getString("createdBy")});
        t.print();
        return kExitOk;
    }
    if (a.pos.size() != 2) throw AppError(kExitUsage, "использование: tsch schedule " + sub + " <имя> ...");
    Json args = Json::object();
    args["name"] = a.pos[1];
    if (sub == "add") {
        if (!a.opts.count("--cron")) throw AppError(kExitUsage, "использование: tsch schedule add <имя> --cron \"*/5 * * * *\" [--target <id>]");
        args["cron"] = a.get("--cron");
        if (a.opts.count("--target")) args["target"] = a.get("--target");
        Json d = c.call("schedule.add", args);
        ok("расписание " + a.pos[1] + " добавлено; следующий запуск: " + formatTime(static_cast<std::time_t>(d.getInt("nextFire"))));
    } else if (sub == "remove") {
        c.call("schedule.remove", args);
        ok("расписание " + a.pos[1] + " удалено");
    } else if (sub == "enable" || sub == "disable") {
        c.call("schedule." + sub, args);
        ok("расписание " + a.pos[1] + (sub == "enable" ? " включено" : " выключено"));
    } else {
        throw AppError(kExitUsage, "неизвестная подкоманда schedule " + sub);
    }
    return kExitOk;
}

int cmdUser(const Args& a, const Client& c) {
    if (a.pos.empty()) throw AppError(kExitUsage, "использование: tsch user list|add|remove ...");
    const std::string sub = a.pos[0];
    if (sub == "list") {
        Json d = c.call("user.list");
        if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
        std::cout << "root и учётная запись службы всегда имеют роль admin.\n";
        if (!d.size()) { std::cout << "Роли пользователям не назначены\n"; return kExitOk; }
        Table t({"ПОЛЬЗОВАТЕЛЬ", "РОЛЬ", "НАЗНАЧИЛ", "КОГДА"});
        for (const auto& u : d.items())
            t.add({u.getString("name"), u.getString("role"), u.getString("grantedBy"),
                   formatTime(static_cast<std::time_t>(u.getInt("grantedAt")))});
        t.print();
        return kExitOk;
    }
    if (a.pos.size() != 2) throw AppError(kExitUsage, "использование: tsch user " + sub + " <пользователь> ...");
    Json args = Json::object();
    args["name"] = a.pos[1];
    if (sub == "add") {
        if (!a.opts.count("--role")) throw AppError(kExitUsage, "использование: tsch user add <пользователь> --role <viewer|operator|editor|admin>");
        args["role"] = a.get("--role");
        c.call("user.add", args);
        ok("пользователю " + a.pos[1] + " назначена роль " + a.get("--role"));
    } else if (sub == "remove") {
        c.call("user.remove", args);
        ok("роль пользователя " + a.pos[1] + " отозвана");
    } else {
        throw AppError(kExitUsage, "неизвестная подкоманда user " + sub);
    }
    return kExitOk;
}

int cmdAudit(const Args& a, const Client& c) {
    Json args = Json::object();
    args["limit"] = intOpt(a, "--limit", 30, 1, 10000);
    Json d = c.call("audit.list", args);
    if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
    Table t({"ВРЕМЯ", "ПОЛЬЗОВАТЕЛЬ", "РОЛЬ", "КОМАНДА", "ПАРАМЕТРЫ", "РЕЗУЛЬТАТ"});
    for (const auto& r : d.items()) {
        std::string details = r.getString("details");
        if (details.size() > 60) {
            size_t cut = 57;
            while (cut > 0 && (static_cast<unsigned char>(details[cut]) & 0xC0) == 0x80) --cut;  // не режем символ UTF-8
            details = details.substr(0, cut) + "...";
        }
        std::string res = r.getString("result");
        t.add({msTime(r.getInt("ts")), r.getString("user"), r.getString("role"), r.getString("command"), details,
               startsWith(res, "OK") ? paint(res, "32") : paint(res, "31")});
    }
    t.print();
    return kExitOk;
}

int cmdWhoami(const Client& c) {
    Json d = c.call("whoami");
    if (c.json()) { std::cout << d.dump(2) << "\n"; return kExitOk; }
    std::cout << "Пользователь: " << bold(d.getString("user")) << " (uid " << d.getInt("uid") << ")\n"
              << "Роль: " << bold(d.getString("role")) << " — " << d.getString("roleDescription") << "\n"
              << "Права: " << (d["permissions"].size() ? join(d["permissions"].asStringList(), ", ") : "нет") << "\n";
    return kExitOk;
}

}  // namespace

int runCli(int argc, char** argv) {
    std::vector<std::string> all(argv + 1, argv + argc);
    if (all.empty() || all[0] == "help" || all[0] == "--help" || all[0] == "-h") {
        std::cout << kHelp;
        return all.empty() ? kExitUsage : kExitOk;
    }
    if (all[0] == "version" || all[0] == "--version") {
        std::cout << "tsch " << kVersion << "\n";
        return kExitOk;
    }
    const std::string cmd = all[0];
    std::vector<std::string> rest(all.begin() + 1, all.end());
    try {
        // Для каждой команды — свой набор допустимых параметров
        static const std::map<std::string, std::pair<std::set<std::string>, std::set<std::string>>> spec = {
            {"add", {{"--exe", "--workdir", "--timeout", "--retries", "--after"}, {}}},
            {"edit", {{"--exe", "--workdir", "--timeout", "--retries"}, {"--clear-args"}}},
            {"remove", {{}, {}}},
            {"depend", {{"--on"}, {}}},
            {"undepend", {{"--on"}, {}}},
            {"list", {{}, {}}},
            {"validate", {{"--file"}, {}}},
            {"import", {{}, {}}},
            {"export", {{}, {}}},
            {"run", {{"--target"}, {"--wait"}}},
            {"cancel", {{}, {}}},
            {"runs", {{"--limit"}, {}}},
            {"show", {{}, {}}},
            {"status", {{}, {}}},
            {"watch", {{"--interval"}, {}}},
            {"logs", {{"--tail"}, {}}},
            {"stats", {{}, {}}},
            {"schedule", {{"--cron", "--target"}, {}}},
            {"user", {{"--role"}, {}}},
            {"audit", {{"--limit"}, {}}},
            {"whoami", {{}, {}}},
        };
        auto it = spec.find(cmd);
        if (it == spec.end()) throw AppError(kExitUsage, "неизвестная команда \"" + cmd + "\" (см. tsch help)");
        Args a = parseArgs(rest, it->second.first, it->second.second);
        if (a.hasRest && cmd != "add" && cmd != "edit") throw AppError(kExitUsage, "разделитель -- допустим только в add и edit");
        Client c(a);
        if (cmd == "add") return cmdAdd(a, c);
        if (cmd == "edit") return cmdEdit(a, c);
        if (cmd == "remove") {
            expectPositional(a, 1, 1, "remove <id>");
            Json args = Json::object();
            args["id"] = a.pos[0];
            c.call("task.remove", args);
            ok("задача " + a.pos[0] + " удалена");
            return kExitOk;
        }
        if (cmd == "depend") return cmdDepend(a, c, true);
        if (cmd == "undepend") return cmdDepend(a, c, false);
        if (cmd == "list") return cmdList(c);
        if (cmd == "validate") return cmdValidate(a, c);
        if (cmd == "import") return cmdImport(a, c);
        if (cmd == "export") return cmdExport(a, c);
        if (cmd == "run") return cmdRun(a, c);
        if (cmd == "cancel") return cmdCancel(a, c);
        if (cmd == "runs") return cmdRuns(a, c);
        if (cmd == "show") return cmdShow(a, c);
        if (cmd == "status") return cmdStatus(c);
        if (cmd == "watch") return cmdWatch(a, c);
        if (cmd == "logs") return cmdLogs(a, c);
        if (cmd == "stats") return cmdStats(c);
        if (cmd == "schedule") return cmdSchedule(a, c);
        if (cmd == "user") return cmdUser(a, c);
        if (cmd == "audit") return cmdAudit(a, c);
        if (cmd == "whoami") return cmdWhoami(c);
    } catch (const AppError& e) {
        std::cerr << paint("ошибка: ", "31") << e.what() << "\n";
        return e.code();
    } catch (const JsonError& e) {
        std::cerr << paint("ошибка: ", "31") << e.what() << "\n";
        return kExitUsage;
    } catch (const GraphError& e) {
        std::cerr << paint("ошибка: ", "31") << e.what() << "\n";
        return kExitUsage;
    } catch (const std::exception& e) {
        std::cerr << paint("ошибка: ", "31") << e.what() << "\n";
        return kExitInternal;
    }
    return kExitUsage;
}

}  // namespace tsch
