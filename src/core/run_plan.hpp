// План одного запуска графа: состояния задач и правила перехода.
// Чистая логика без процессов и БД — поэтому легко покрывается модульными тестами.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "task_graph.hpp"

namespace tsch {

class RunPlan {
public:
    RunPlan() = default;
    explicit RunPlan(TaskGraph graph);

    const TaskGraph& graph() const { return graph_; }

    TaskStatus status(const std::string& id) const;
    const std::map<std::string, TaskStatus>& statuses() const { return status_; }
    void setStatus(const std::string& id, TaskStatus s);  // для восстановления из БД

    // Готовые к запуску задачи: Pending и все предшественники Succeeded.
    // Порядок — лексикографический по ID (правило из раздела 2.5 SRS).
    std::vector<std::string> readyTasks() const;

    void markRunning(const std::string& id);
    void markSucceeded(const std::string& id);
    void markPendingForRetry(const std::string& id);
    // Отмечает задачу Failed и все её ещё не начатые потомки — Skipped.
    // Возвращает список пропущенных задач.
    std::vector<std::string> markFailed(const std::string& id);
    // Отмена: все Pending -> Cancelled. Возвращает их список.
    std::vector<std::string> cancelPending();
    void markCancelled(const std::string& id);

    bool finished() const;      // нет Pending и Running
    bool allSucceeded() const;
    size_t count(TaskStatus s) const;

private:
    TaskGraph graph_;
    std::map<std::string, TaskStatus> status_;
};

}  // namespace tsch
