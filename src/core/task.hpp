// Предметная модель: задача и её состояния.
#pragma once

#include <string>
#include <vector>

namespace tsch {

// Описание задачи — внешней программы, которую запускает планировщик.
struct Task {
    std::string id;                      // уникальный идентификатор
    std::string executable;              // абсолютный путь к программе
    std::vector<std::string> args;       // аргументы (передаются без оболочки)
    std::vector<std::string> dependsOn;  // ID предшественников
    std::string workdir;                 // рабочий каталог ("" = каталог по умолчанию)
    int timeoutSec = 0;                  // ограничение времени (0 = без ограничения)
    int retries = 0;                     // число повторов после неуспеха
};

// Состояние задачи в рамках одного запуска графа.
//   Pending -> Running -> Succeeded | Failed | Cancelled
//   Pending -> Skipped (сбой предшественника) | Cancelled (отмена запуска)
enum class TaskStatus { Pending, Running, Succeeded, Failed, Skipped, Cancelled };

inline const char* toString(TaskStatus s) {
    switch (s) {
        case TaskStatus::Pending: return "Pending";
        case TaskStatus::Running: return "Running";
        case TaskStatus::Succeeded: return "Succeeded";
        case TaskStatus::Failed: return "Failed";
        case TaskStatus::Skipped: return "Skipped";
        case TaskStatus::Cancelled: return "Cancelled";
    }
    return "?";
}

inline TaskStatus taskStatusFromString(const std::string& s) {
    if (s == "Running") return TaskStatus::Running;
    if (s == "Succeeded") return TaskStatus::Succeeded;
    if (s == "Failed") return TaskStatus::Failed;
    if (s == "Skipped") return TaskStatus::Skipped;
    if (s == "Cancelled") return TaskStatus::Cancelled;
    return TaskStatus::Pending;
}

inline bool isFinal(TaskStatus s) {
    return s == TaskStatus::Succeeded || s == TaskStatus::Failed || s == TaskStatus::Skipped ||
           s == TaskStatus::Cancelled;
}

}  // namespace tsch
