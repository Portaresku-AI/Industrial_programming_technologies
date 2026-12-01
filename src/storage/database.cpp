#include "database.hpp"

#include <sqlite3.h>

#include "../common/util.hpp"

namespace tsch {

namespace {

[[noreturn]] void sqlFail(sqlite3* db, const std::string& what) {
    throw AppError(kExitInternal, "ошибка базы данных (" + what + "): " + (db ? sqlite3_errmsg(db) : "?"));
}

// Обёртка над подготовленным выражением SQLite (RAII)
class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &st_, nullptr) != SQLITE_OK) sqlFail(db, sql);
    }
    ~Stmt() { sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    Stmt& bind(int i, const std::string& v) {
        sqlite3_bind_text(st_, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        return *this;
    }
    Stmt& bind(int i, long long v) {
        sqlite3_bind_int64(st_, i, v);
        return *this;
    }
    Stmt& bind(int i, int v) { return bind(i, static_cast<long long>(v)); }
    Stmt& bindNull(int i) {
        sqlite3_bind_null(st_, i);
        return *this;
    }
    // true — получена строка результата; false — выражение выполнено
    bool step() {
        int rc = sqlite3_step(st_);
        if (rc == SQLITE_ROW) return true;
        if (rc == SQLITE_DONE) return false;
        sqlFail(db_, "step");
    }
    void run() {
        while (step()) {
        }
    }
    std::string text(int col) {
        const unsigned char* p = sqlite3_column_text(st_, col);
        return p ? reinterpret_cast<const char*>(p) : "";
    }
    long long i64(int col) { return sqlite3_column_int64(st_, col); }
    double dbl(int col) { return sqlite3_column_double(st_, col); }
    bool isNull(int col) { return sqlite3_column_type(st_, col) == SQLITE_NULL; }

private:
    sqlite3* db_;
    sqlite3_stmt* st_ = nullptr;
};

RunRec readRun(Stmt& s) {
    RunRec r;
    r.id = s.i64(0);
    r.trigger = s.text(1);
    r.target = s.text(2);
    r.startedBy = s.text(3);
    r.status = s.text(4);
    r.startedAt = s.i64(5);
    r.finishedAt = s.i64(6);
    r.recovered = static_cast<int>(s.i64(7));
    r.snapshot = s.text(8);
    return r;
}

const char* kRunColumns = "id, trigger, target, started_by, status, started_at, finished_at, recovered, snapshot";

}  // namespace

Database::Database(const std::string& path) {
    if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "?";
        sqlite3_close(db_);
        db_ = nullptr;
        throw AppError(kExitInternal, "не удалось открыть базу данных " + path + ": " + msg);
    }
    sqlite3_busy_timeout(db_, 5000);
    // WAL + synchronous=FULL: каждое подтверждённое изменение переживает сбой процесса и ОС
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=FULL;");
    exec("PRAGMA foreign_keys=ON;");
    migrate();
}

Database::~Database() {
    if (db_) sqlite3_close(db_);
}

void Database::exec(const std::string& sql) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "?";
        sqlite3_free(err);
        throw AppError(kExitInternal, "ошибка базы данных: " + msg);
    }
}

Database::Transaction::Transaction(Database& db) : db_(db) { db_.exec("BEGIN IMMEDIATE;"); }

Database::Transaction::~Transaction() {
    if (!done_) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
    }
}

void Database::Transaction::commit() {
    db_.exec("COMMIT;");
    done_ = true;
}

void Database::migrate() {
    exec(R"SQL(
CREATE TABLE IF NOT EXISTS meta(
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS tasks(
    id          TEXT PRIMARY KEY,
    executable  TEXT NOT NULL,
    args        TEXT NOT NULL,              -- JSON-массив строк
    workdir     TEXT NOT NULL DEFAULT '',
    timeout_sec INTEGER NOT NULL DEFAULT 0,
    retries     INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS dependencies(
    task_id    TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
    depends_on TEXT NOT NULL REFERENCES tasks(id),
    PRIMARY KEY(task_id, depends_on));
CREATE TABLE IF NOT EXISTS schedules(
    name       TEXT PRIMARY KEY,
    cron       TEXT NOT NULL,
    target     TEXT NOT NULL DEFAULT '',
    enabled    INTEGER NOT NULL DEFAULT 1,
    last_fire  INTEGER NOT NULL DEFAULT 0,
    created_by TEXT NOT NULL,
    created_at INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS users(
    name       TEXT PRIMARY KEY,
    role       TEXT NOT NULL CHECK(role IN ('viewer','operator','editor','admin')),
    granted_by TEXT NOT NULL,
    granted_at INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS runs(
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    trigger     TEXT NOT NULL,
    target      TEXT NOT NULL DEFAULT '',
    started_by  TEXT NOT NULL,
    status      TEXT NOT NULL,
    started_at  INTEGER NOT NULL,
    finished_at INTEGER NOT NULL DEFAULT 0,
    recovered   INTEGER NOT NULL DEFAULT 0,
    snapshot    TEXT NOT NULL);
CREATE INDEX IF NOT EXISTS idx_runs_status ON runs(status);
CREATE TABLE IF NOT EXISTS task_runs(
    run_id      INTEGER NOT NULL REFERENCES runs(id) ON DELETE CASCADE,
    task_id     TEXT NOT NULL,
    status      TEXT NOT NULL,
    attempt     INTEGER NOT NULL DEFAULT 0,
    pid         INTEGER NOT NULL DEFAULT 0,
    pid_start   INTEGER NOT NULL DEFAULT 0,
    exit_code   INTEGER,
    reason      TEXT NOT NULL DEFAULT '',
    started_at  INTEGER NOT NULL DEFAULT 0,
    finished_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(run_id, task_id));
CREATE TABLE IF NOT EXISTS audit(
    id      INTEGER PRIMARY KEY AUTOINCREMENT,
    ts      INTEGER NOT NULL,
    user    TEXT NOT NULL,
    role    TEXT NOT NULL,
    command TEXT NOT NULL,
    details TEXT NOT NULL,
    result  TEXT NOT NULL);
INSERT OR IGNORE INTO meta(key, value) VALUES('schema_version', '1');
)SQL");
}

// ---------------------------------------------------------------------------
// Граф
// ---------------------------------------------------------------------------
TaskGraph Database::loadGraph() {
    Json root = Json::object();
    Json arr = Json::array();
    Stmt q(db_, "SELECT id, executable, args, workdir, timeout_sec, retries FROM tasks ORDER BY id");
    while (q.step()) {
        Json t = Json::object();
        t["id"] = q.text(0);
        t["executable"] = q.text(1);
        t["args"] = Json::parse(q.text(2));
        Json deps = Json::array();
        Stmt d(db_, "SELECT depends_on FROM dependencies WHERE task_id = ? ORDER BY depends_on");
        d.bind(1, q.text(0));
        while (d.step()) deps.push(d.text(0));
        t["dependsOn"] = deps;
        if (!q.text(3).empty()) t["workdir"] = q.text(3);
        if (q.i64(4)) t["timeoutSec"] = q.i64(4);
        if (q.i64(5)) t["retries"] = q.i64(5);
        arr.push(t);
    }
    root["tasks"] = arr;
    return TaskGraph::fromJson(root);
}

void Database::saveGraph(const TaskGraph& g) {
    Transaction tx(*this);
    exec("DELETE FROM dependencies; DELETE FROM tasks;");
    for (const Task* t : g.tasks()) {
        Stmt one(db_, "INSERT INTO tasks(id, executable, args, workdir, timeout_sec, retries) VALUES(?,?,?,?,?,?)");
        one.bind(1, t->id).bind(2, t->executable).bind(3, Json(t->args).dump()).bind(4, t->workdir)
            .bind(5, t->timeoutSec).bind(6, t->retries).run();
    }
    for (const Task* t : g.tasks()) {
        for (const auto& p : t->dependsOn) {
            Stmt d(db_, "INSERT INTO dependencies(task_id, depends_on) VALUES(?,?)");
            d.bind(1, t->id).bind(2, p).run();
        }
    }
    tx.commit();
}

// ---------------------------------------------------------------------------
// Расписания
// ---------------------------------------------------------------------------
std::vector<ScheduleRec> Database::listSchedules() {
    std::vector<ScheduleRec> out;
    Stmt q(db_, "SELECT name, cron, target, enabled, last_fire, created_by, created_at FROM schedules ORDER BY name");
    while (q.step()) {
        ScheduleRec s;
        s.name = q.text(0);
        s.cron = q.text(1);
        s.target = q.text(2);
        s.enabled = q.i64(3) != 0;
        s.lastFire = static_cast<std::time_t>(q.i64(4));
        s.createdBy = q.text(5);
        s.createdAt = static_cast<std::time_t>(q.i64(6));
        out.push_back(s);
    }
    return out;
}

std::optional<ScheduleRec> Database::getSchedule(const std::string& name) {
    for (auto& s : listSchedules())
        if (s.name == name) return s;
    return std::nullopt;
}

void Database::addSchedule(const ScheduleRec& s) {
    Stmt q(db_, "INSERT INTO schedules(name, cron, target, enabled, last_fire, created_by, created_at) VALUES(?,?,?,?,?,?,?)");
    q.bind(1, s.name).bind(2, s.cron).bind(3, s.target).bind(4, s.enabled ? 1 : 0)
        .bind(5, static_cast<long long>(s.lastFire)).bind(6, s.createdBy).bind(7, static_cast<long long>(s.createdAt)).run();
}

bool Database::removeSchedule(const std::string& name) {
    Stmt q(db_, "DELETE FROM schedules WHERE name = ?");
    q.bind(1, name).run();
    return sqlite3_changes(db_) > 0;
}

bool Database::setScheduleEnabled(const std::string& name, bool enabled) {
    Stmt q(db_, "UPDATE schedules SET enabled = ? WHERE name = ?");
    q.bind(1, enabled ? 1 : 0).bind(2, name).run();
    return sqlite3_changes(db_) > 0;
}

void Database::setScheduleLastFire(const std::string& name, std::time_t t) {
    Stmt q(db_, "UPDATE schedules SET last_fire = ? WHERE name = ?");
    q.bind(1, static_cast<long long>(t)).bind(2, name).run();
}

// ---------------------------------------------------------------------------
// Пользователи
// ---------------------------------------------------------------------------
std::optional<Role> Database::userRole(const std::string& name) {
    Stmt q(db_, "SELECT role FROM users WHERE name = ?");
    q.bind(1, name);
    if (q.step()) return roleFromString(q.text(0));
    return std::nullopt;
}

void Database::setUser(const std::string& name, Role role, const std::string& grantedBy) {
    Stmt q(db_,
           "INSERT INTO users(name, role, granted_by, granted_at) VALUES(?,?,?,?) "
           "ON CONFLICT(name) DO UPDATE SET role = excluded.role, granted_by = excluded.granted_by, "
           "granted_at = excluded.granted_at");
    q.bind(1, name).bind(2, std::string(toString(role))).bind(3, grantedBy).bind(4, static_cast<long long>(nowSec())).run();
}

bool Database::removeUser(const std::string& name) {
    Stmt q(db_, "DELETE FROM users WHERE name = ?");
    q.bind(1, name).run();
    return sqlite3_changes(db_) > 0;
}

std::vector<UserRec> Database::listUsers() {
    std::vector<UserRec> out;
    Stmt q(db_, "SELECT name, role, granted_by, granted_at FROM users ORDER BY name");
    while (q.step()) out.push_back({q.text(0), q.text(1), q.text(2), static_cast<std::time_t>(q.i64(3))});
    return out;
}

int Database::countAdmins() {
    Stmt q(db_, "SELECT COUNT(*) FROM users WHERE role = 'admin'");
    q.step();
    return static_cast<int>(q.i64(0));
}

// ---------------------------------------------------------------------------
// Запуски
// ---------------------------------------------------------------------------
long long Database::createRun(const std::string& trigger, const std::string& target, const std::string& startedBy,
                              const TaskGraph& snapshot) {
    Transaction tx(*this);
    Stmt q(db_, "INSERT INTO runs(trigger, target, started_by, status, started_at, snapshot) VALUES(?,?,?,?,?,?)");
    q.bind(1, trigger).bind(2, target).bind(3, startedBy).bind(4, std::string("Running"))
        .bind(5, static_cast<long long>(nowMs())).bind(6, snapshot.toJson().dump()).run();
    long long id = sqlite3_last_insert_rowid(db_);
    for (const Task* t : snapshot.tasks()) {
        Stmt tr(db_, "INSERT INTO task_runs(run_id, task_id, status) VALUES(?,?,'Pending')");
        tr.bind(1, id).bind(2, t->id).run();
    }
    tx.commit();
    return id;
}

void Database::updateTaskRun(const TaskRunRec& tr) {
    Stmt q(db_,
           "UPDATE task_runs SET status=?, attempt=?, pid=?, pid_start=?, exit_code=?, reason=?, started_at=?, "
           "finished_at=? WHERE run_id=? AND task_id=?");
    q.bind(1, tr.status).bind(2, tr.attempt).bind(3, tr.pid).bind(4, tr.pidStart);
    if (tr.exitCode) q.bind(5, *tr.exitCode);
    else q.bindNull(5);
    q.bind(6, tr.reason).bind(7, static_cast<long long>(tr.startedAt)).bind(8, static_cast<long long>(tr.finishedAt))
        .bind(9, tr.runId).bind(10, tr.taskId).run();
}

void Database::finishRun(long long id, const std::string& status, int64_t finishedAt) {
    Stmt q(db_, "UPDATE runs SET status = ?, finished_at = ? WHERE id = ?");
    q.bind(1, status).bind(2, static_cast<long long>(finishedAt)).bind(3, id).run();
}

void Database::markRunRecovered(long long id) {
    Stmt q(db_, "UPDATE runs SET recovered = recovered + 1 WHERE id = ?");
    q.bind(1, id).run();
}

std::optional<RunRec> Database::getRun(long long id) {
    Stmt q(db_, (std::string("SELECT ") + kRunColumns + " FROM runs WHERE id = ?").c_str());
    q.bind(1, id);
    if (q.step()) return readRun(q);
    return std::nullopt;
}

std::vector<RunRec> Database::listRuns(int limit) {
    std::vector<RunRec> out;
    Stmt q(db_, (std::string("SELECT ") + kRunColumns + " FROM runs ORDER BY id DESC LIMIT ?").c_str());
    q.bind(1, limit);
    while (q.step()) out.push_back(readRun(q));
    return out;
}

std::vector<RunRec> Database::activeRuns() {
    std::vector<RunRec> out;
    Stmt q(db_, (std::string("SELECT ") + kRunColumns + " FROM runs WHERE status = 'Running' ORDER BY id").c_str());
    while (q.step()) out.push_back(readRun(q));
    return out;
}

std::optional<RunRec> Database::lastRunByTrigger(const std::string& trigger) {
    Stmt q(db_, (std::string("SELECT ") + kRunColumns + " FROM runs WHERE trigger = ? ORDER BY id DESC LIMIT 1").c_str());
    q.bind(1, trigger);
    if (q.step()) return readRun(q);
    return std::nullopt;
}

std::vector<TaskRunRec> Database::taskRuns(long long runId) {
    std::vector<TaskRunRec> out;
    Stmt q(db_,
           "SELECT run_id, task_id, status, attempt, pid, pid_start, exit_code, reason, started_at, finished_at "
           "FROM task_runs WHERE run_id = ? ORDER BY CASE WHEN started_at = 0 THEN 1 ELSE 0 END, started_at, task_id");
    q.bind(1, runId);
    while (q.step()) {
        TaskRunRec r;
        r.runId = q.i64(0);
        r.taskId = q.text(1);
        r.status = q.text(2);
        r.attempt = static_cast<int>(q.i64(3));
        r.pid = static_cast<int>(q.i64(4));
        r.pidStart = q.i64(5);
        if (!q.isNull(6)) r.exitCode = static_cast<int>(q.i64(6));
        r.reason = q.text(7);
        r.startedAt = q.i64(8);
        r.finishedAt = q.i64(9);
        out.push_back(r);
    }
    return out;
}

std::vector<long long> Database::pruneHistory(int keep) {
    std::vector<long long> ids;
    Stmt q(db_, "SELECT id FROM runs WHERE status <> 'Running' ORDER BY id DESC LIMIT -1 OFFSET ?");
    q.bind(1, keep);
    while (q.step()) ids.push_back(q.i64(0));
    for (long long id : ids) {
        Stmt d(db_, "DELETE FROM runs WHERE id = ?");
        d.bind(1, id).run();
    }
    return ids;
}

// ---------------------------------------------------------------------------
// Аудит
// ---------------------------------------------------------------------------
void Database::audit(const std::string& user, const std::string& role, const std::string& command,
                     const std::string& details, const std::string& result) {
    Stmt q(db_, "INSERT INTO audit(ts, user, role, command, details, result) VALUES(?,?,?,?,?,?)");
    q.bind(1, static_cast<long long>(nowMs())).bind(2, user).bind(3, role).bind(4, command).bind(5, details)
        .bind(6, result).run();
}

std::vector<AuditRec> Database::listAudit(int limit) {
    std::vector<AuditRec> out;
    Stmt q(db_, "SELECT id, ts, user, role, command, details, result FROM audit ORDER BY id DESC LIMIT ?");
    q.bind(1, limit);
    while (q.step())
        out.push_back({q.i64(0), q.i64(1), q.text(2), q.text(3), q.text(4), q.text(5), q.text(6)});
    return out;
}

// ---------------------------------------------------------------------------
// Статистика
// ---------------------------------------------------------------------------
Json Database::taskStats() {
    Json arr = Json::array();
    Stmt q(db_,
           "SELECT task_id, COUNT(*), "
           "SUM(status = 'Succeeded'), SUM(status = 'Failed'), SUM(status = 'Skipped'), SUM(status = 'Cancelled'), "
           "AVG(CASE WHEN finished_at > 0 AND started_at > 0 THEN finished_at - started_at END), "
           "MAX(CASE WHEN finished_at > 0 AND started_at > 0 THEN finished_at - started_at END), "
           "MAX(finished_at) "
           "FROM task_runs GROUP BY task_id ORDER BY task_id");
    while (q.step()) {
        Json o = Json::object();
        o["task"] = q.text(0);
        o["total"] = q.i64(1);
        o["succeeded"] = q.i64(2);
        o["failed"] = q.i64(3);
        o["skipped"] = q.i64(4);
        o["cancelled"] = q.i64(5);
        o["avgMs"] = q.isNull(6) ? -1LL : static_cast<long long>(q.dbl(6));
        o["maxMs"] = q.isNull(7) ? -1LL : q.i64(7);
        o["lastFinished"] = q.i64(8);
        arr.push(o);
    }
    return arr;
}

Json Database::runStats() {
    Json o = Json::object();
    Stmt q(db_, "SELECT status, COUNT(*) FROM runs GROUP BY status");
    while (q.step()) o[q.text(0)] = q.i64(1);
    return o;
}

}  // namespace tsch
