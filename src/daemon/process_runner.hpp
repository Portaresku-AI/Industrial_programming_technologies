// Запуск задач через процесс-надзиратель (shim) и контроль их состояния.
//
// Схема процессов:
//   tsch daemon ──fork/exec──> tsch __shim (новая сессия, setsid)
//                                   └──fork/execv──> программа задачи (своя группа процессов)
//
// Shim не зависит от службы: если служба упала или перезапущена, shim
// продолжает ждать программу и записывает итог в файл <task>.<attempt>.exit.
// После перезапуска служба читает этот файл или «подхватывает» живой shim.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "../core/task.hpp"

namespace tsch {

// Итог выполнения, записанный shim'ом
struct TaskOutcome {
    std::string kind;     // exit | signal | timeout | cancelled | exec_error | lost
    int code = 0;         // код выхода или номер сигнала
    std::string message;  // пояснение (для exec_error)
    int64_t finishedAt = 0;

    bool succeeded() const { return kind == "exit" && code == 0; }
    std::string describe() const;  // человекочитаемая причина
};

struct ProcessId {
    int pid = 0;
    long long startTime = 0;  // поле starttime из /proc/<pid>/stat
};

class ProcessRunner {
public:
    ProcessRunner(std::string runsDir, std::string defaultWorkdir, int killGraceSec);

    // Запускает shim для задачи. Бросает AppError при ошибке fork.
    ProcessId spawn(long long runId, const Task& task, int attempt);

    std::optional<TaskOutcome> readOutcome(long long runId, const std::string& taskId, int attempt) const;
    std::optional<ProcessId> readPidFile(long long runId, const std::string& taskId, int attempt) const;

    // Просит shim остановить задачу (SIGTERM; shim сам доведёт до SIGKILL)
    void requestStop(const ProcessId& p) const;
    // Забирает статусы завершившихся дочерних процессов (чтобы не было зомби)
    void reapChildren() const;

    std::string runDir(long long runId) const;
    std::string logPath(long long runId, const std::string& taskId) const;
    void removeRunDir(long long runId) const;

    // starttime процесса из /proc; -1, если процесса нет или он зомби
    static long long processStartTime(int pid);
    // Жив ли именно тот процесс (PID мог быть переиспользован ОС)
    static bool isAlive(const ProcessId& p);
    static std::string selfExe();

private:
    std::string runsDir_;
    std::string defaultWorkdir_;
    int killGraceSec_;
    std::string selfExe_;
};

// Точка входа режима «tsch __shim ...»
int runShim(int argc, char** argv);

}  // namespace tsch
