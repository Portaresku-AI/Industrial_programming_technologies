// Граф задач (DAG): хранение, редактирование, проверка, обходы.
// Модуль не зависит от ОС и базы данных — его можно тестировать отдельно.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "../common/json.hpp"
#include "task.hpp"

namespace tsch {

// Ошибка операции над графом (неизвестный ID, цикл и т. п.)
class GraphError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class TaskGraph {
public:
    // Ограничения размера (NFR-01)
    static constexpr size_t kMaxTasks = 1000;
    static constexpr size_t kMaxEdges = 10000;

    // --- Редактирование (каждая операция сохраняет граф корректным) ---
    void addTask(const Task& task);  // без зависимостей; dependsOn игнорируется
    void updateTask(const Task& task);  // меняет параметры, сохраняя зависимости
    void removeTask(const std::string& id);
    void addDependency(const std::string& id, const std::string& predecessor);
    void removeDependency(const std::string& id, const std::string& predecessor);

    // --- Чтение ---
    bool has(const std::string& id) const { return tasks_.count(id) != 0; }
    const Task& get(const std::string& id) const;
    std::vector<const Task*> tasks() const;  // упорядочены по ID
    size_t size() const { return tasks_.size(); }
    size_t edgeCount() const;
    bool empty() const { return tasks_.empty(); }

    // Прямые потомки (задачи, зависящие от id)
    std::vector<std::string> dependents(const std::string& id) const;
    // Все транзитивные предшественники / потомки
    std::set<std::string> ancestors(const std::string& id) const;
    std::set<std::string> descendants(const std::string& id) const;

    // --- Проверка ---
    // Полная проверка: ID, пути, ссылки, дубли, самозависимости, цикл, лимиты.
    // Возвращает список найденных ошибок (пустой — граф корректен).
    std::vector<std::string> validate() const;
    // Поиск цикла: возвращает путь вида A -> B -> C -> A
    std::optional<std::vector<std::string>> findCycle() const;
    // Топологический порядок (при равенстве — лексикографически меньший ID первым)
    std::vector<std::string> topologicalOrder() const;

    // Подграф: target и все его предшественники (как цель в make)
    TaskGraph subgraphFor(const std::string& target) const;

    // --- Сериализация (формат файла конфигурации, раздел 6.1 SRS) ---
    Json toJson() const;
    // Строгий разбор: неизвестные поля и неверные типы отклоняются.
    // Проверка ссылок и циклов выполняется отдельно через validate().
    static TaskGraph fromJson(const Json& j);

    // Проверка одной задачи (ID, путь, числа)
    static void checkTaskFields(const Task& t);

private:
    std::map<std::string, Task> tasks_;  // std::map даёт упорядоченность по ID
};

}  // namespace tsch
