// Слой хранения на SQLite: конфигурация графа, расписания, пользователи,
// история запусков (для мониторинга и восстановления) и журнал аудита.
#pragma once

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../common/json.hpp"
#include "../core/roles.hpp"
#include "../core/task_graph.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace tsch {

struct ScheduleRec {
    std::string name;
    std::string cron;
    std::string target;  // "" — весь граф
    bool enabled = true;
    std::time_t lastFire = 0;
    std::string createdBy;
    std::time_t createdAt = 0;
};

struct UserRec {
    std::string name;
    std::string role;
    std::string grantedBy;
    std::time_t grantedAt = 0;
};

struct RunRec {
    long long id = 0;
    std::string trigger;    // manual / cron:<имя>
    std::string target;     // "" — весь граф
    std::string startedBy;  // пользователь ОС или "cron"
    std::string status;     // Running / Succeeded / Failed / Cancelled
    int64_t startedAt = 0;  // мс
    int64_t finishedAt = 0;
    int recovered = 0;      // сколько раз запуск подхватывался после сбоя службы
    std::string snapshot;   // JSON графа на момент старта
};

struct TaskRunRec {
    long long runId = 0;
    std::string taskId;
    std::string status = "Pending";
    int attempt = 0;
    int pid = 0;                 // PID процесса-надзирателя (shim)
    long long pidStart = 0;      // время старта процесса из /proc (защита от повторного PID)
    std::optional<int> exitCode;
    std::string reason;
    int64_t startedAt = 0;
    int64_t finishedAt = 0;
};

struct AuditRec {
    long long id = 0;
    int64_t ts = 0;
    std::string user, role, command, details, result;
};

class Database {
public:
    explicit Database(const std::string& path);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    void exec(const std::string& sql);

    // RAII-транзакция: BEGIN IMMEDIATE ... COMMIT, при исключении — ROLLBACK
    class Transaction {
    public:
        explicit Transaction(Database& db);
        ~Transaction();
        void commit();

    private:
        Database& db_;
        bool done_ = false;
    };

    // --- Граф задач ---
    TaskGraph loadGraph();
    void saveGraph(const TaskGraph& g);  // полная замена в одной транзакции

    // --- Расписания ---
    std::vector<ScheduleRec> listSchedules();
    std::optional<ScheduleRec> getSchedule(const std::string& name);
    void addSchedule(const ScheduleRec& s);
    bool removeSchedule(const std::string& name);
    bool setScheduleEnabled(const std::string& name, bool enabled);
    void setScheduleLastFire(const std::string& name, std::time_t t);

    // --- Пользователи и роли ---
    std::optional<Role> userRole(const std::string& name);
    void setUser(const std::string& name, Role role, const std::string& grantedBy);
    bool removeUser(const std::string& name);
    std::vector<UserRec> listUsers();
    int countAdmins();

    // --- История запусков ---
    long long createRun(const std::string& trigger, const std::string& target, const std::string& startedBy,
                        const TaskGraph& snapshot);
    void updateTaskRun(const TaskRunRec& tr);
    void finishRun(long long id, const std::string& status, int64_t finishedAt);
    void markRunRecovered(long long id);
    std::optional<RunRec> getRun(long long id);
    std::vector<RunRec> listRuns(int limit);
    std::vector<RunRec> activeRuns();
    std::vector<TaskRunRec> taskRuns(long long runId);
    std::optional<RunRec> lastRunByTrigger(const std::string& trigger);
    std::vector<long long> pruneHistory(int keep);  // удаляет старые завершённые запуски

    // --- Аудит ---
    void audit(const std::string& user, const std::string& role, const std::string& command,
               const std::string& details, const std::string& result);
    std::vector<AuditRec> listAudit(int limit);

    // --- Статистика для мониторинга ---
    Json taskStats();
    Json runStats();

private:
    void migrate();
    sqlite3* db_ = nullptr;
};

}  // namespace tsch
