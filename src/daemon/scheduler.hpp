// Планировщик: запуски графа, диспетчеризация задач, cron-расписания,
// восстановление после сбоя службы.
#pragma once

#include <ctime>
#include <map>
#include <string>

#include "../common/daemon_config.hpp"
#include "../common/json.hpp"
#include "../core/run_plan.hpp"
#include "../storage/database.hpp"
#include "process_runner.hpp"

namespace tsch {

class Scheduler {
public:
    Scheduler(Database& db, ProcessRunner& runner, const DaemonConfig& cfg);

    // Восстановление незавершённых запусков после старта службы
    void recover();

    // Новый запуск графа (target = "" — весь граф). Возвращает ID запуска.
    // Бросает AppError(kExitUsage), если конфигурация некорректна.
    long long startRun(const std::string& trigger, const std::string& target, const std::string& user);
    void cancelRun(long long runId);

    // Один шаг цикла: cron, проверка выполняющихся задач, запуск готовых
    void tick();

    Json status() const;
    bool isActive(long long runId) const { return runs_.count(runId) != 0; }
    size_t activeRunCount() const { return runs_.size(); }
    size_t runningTaskCount() const;

private:
    struct ActiveRun {
        RunRec rec;
        RunPlan plan;
        std::map<std::string, TaskRunRec> tasks;
    };

    void checkSchedules(std::time_t now);
    void pollRunning();
    void dispatch();
    void startTask(ActiveRun& ar, const std::string& taskId);
    void completeTask(ActiveRun& ar, TaskRunRec& tr, const TaskOutcome& outcome);
    bool finishIfDone(ActiveRun& ar);

    Database& db_;
    ProcessRunner& runner_;
    const DaemonConfig& cfg_;
    std::map<long long, ActiveRun> runs_;
    std::time_t lastCronMinute_ = 0;
};

}  // namespace tsch
