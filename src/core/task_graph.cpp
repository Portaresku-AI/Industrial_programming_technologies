#include "task_graph.hpp"

#include <algorithm>
#include <functional>

#include "../common/util.hpp"

namespace tsch {

void TaskGraph::checkTaskFields(const Task& t) {
    if (!isValidId(t.id))
        throw GraphError("недопустимый ID задачи \"" + t.id +
                         "\": разрешены латиница, цифры, '_', '-', '.', длина 1–64");
    if (t.executable.empty() || t.executable[0] != '/')
        throw GraphError("задача " + t.id + ": путь к программе должен быть абсолютным (начинаться с '/'): \"" +
                         t.executable + "\"");
    if (!t.workdir.empty() && t.workdir[0] != '/')
        throw GraphError("задача " + t.id + ": рабочий каталог должен быть абсолютным путём");
    if (t.timeoutSec < 0 || t.timeoutSec > 7 * 24 * 3600)
        throw GraphError("задача " + t.id + ": timeoutSec должен быть в диапазоне 0..604800");
    if (t.retries < 0 || t.retries > 10)
        throw GraphError("задача " + t.id + ": retries должен быть в диапазоне 0..10");
}

void TaskGraph::addTask(const Task& task) {
    checkTaskFields(task);
    if (has(task.id)) throw GraphError("задача " + task.id + " уже существует");
    if (tasks_.size() >= kMaxTasks) throw GraphError("превышен лимит числа задач (" + std::to_string(kMaxTasks) + ")");
    Task copy = task;
    copy.dependsOn.clear();
    tasks_[copy.id] = copy;
}

void TaskGraph::updateTask(const Task& task) {
    checkTaskFields(task);
    auto it = tasks_.find(task.id);
    if (it == tasks_.end()) throw GraphError("задача " + task.id + " не найдена");
    Task copy = task;
    copy.dependsOn = it->second.dependsOn;
    it->second = copy;
}

void TaskGraph::removeTask(const std::string& id) {
    if (!has(id)) throw GraphError("задача " + id + " не найдена");
    auto deps = dependents(id);
    if (!deps.empty())
        throw GraphError("нельзя удалить " + id + ": от неё зависят задачи " + join(deps, ", ") +
                         " (сначала удалите связи командой undepend)");
    tasks_.erase(id);
}

void TaskGraph::addDependency(const std::string& id, const std::string& predecessor) {
    if (!has(id)) throw GraphError("задача " + id + " не найдена");
    if (!has(predecessor)) throw GraphError("задача-предшественник " + predecessor + " не найдена");
    if (id == predecessor) throw GraphError("задача не может зависеть сама от себя: " + id);
    Task& t = tasks_[id];
    if (std::find(t.dependsOn.begin(), t.dependsOn.end(), predecessor) != t.dependsOn.end())
        throw GraphError("связь " + predecessor + " -> " + id + " уже существует");
    if (edgeCount() >= kMaxEdges) throw GraphError("превышен лимит числа связей (" + std::to_string(kMaxEdges) + ")");
    // Новое ребро predecessor -> id создаёт цикл, если predecessor уже зависит от id
    if (ancestors(predecessor).count(id))
        throw GraphError("связь " + predecessor + " -> " + id + " создаёт цикл: " + predecessor +
                         " уже (транзитивно) зависит от " + id);
    t.dependsOn.push_back(predecessor);
    std::sort(t.dependsOn.begin(), t.dependsOn.end());
}

void TaskGraph::removeDependency(const std::string& id, const std::string& predecessor) {
    if (!has(id)) throw GraphError("задача " + id + " не найдена");
    Task& t = tasks_[id];
    auto it = std::find(t.dependsOn.begin(), t.dependsOn.end(), predecessor);
    if (it == t.dependsOn.end()) throw GraphError("связь " + predecessor + " -> " + id + " не существует");
    t.dependsOn.erase(it);
}

const Task& TaskGraph::get(const std::string& id) const {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) throw GraphError("задача " + id + " не найдена");
    return it->second;
}

std::vector<const Task*> TaskGraph::tasks() const {
    std::vector<const Task*> out;
    out.reserve(tasks_.size());
    for (const auto& kv : tasks_) out.push_back(&kv.second);
    return out;
}

size_t TaskGraph::edgeCount() const {
    size_t n = 0;
    for (const auto& kv : tasks_) n += kv.second.dependsOn.size();
    return n;
}

std::vector<std::string> TaskGraph::dependents(const std::string& id) const {
    std::vector<std::string> out;
    for (const auto& kv : tasks_)
        if (std::find(kv.second.dependsOn.begin(), kv.second.dependsOn.end(), id) != kv.second.dependsOn.end())
            out.push_back(kv.first);
    return out;
}

std::set<std::string> TaskGraph::ancestors(const std::string& id) const {
    std::set<std::string> seen;
    std::vector<std::string> stack{id};
    while (!stack.empty()) {
        std::string cur = stack.back();
        stack.pop_back();
        auto it = tasks_.find(cur);
        if (it == tasks_.end()) continue;
        for (const auto& p : it->second.dependsOn)
            if (seen.insert(p).second) stack.push_back(p);
    }
    seen.erase(id);
    return seen;
}

std::set<std::string> TaskGraph::descendants(const std::string& id) const {
    // Строим обратные рёбра один раз — O(V + E)
    std::map<std::string, std::vector<std::string>> children;
    for (const auto& kv : tasks_)
        for (const auto& p : kv.second.dependsOn) children[p].push_back(kv.first);
    std::set<std::string> seen;
    std::vector<std::string> stack{id};
    while (!stack.empty()) {
        std::string cur = stack.back();
        stack.pop_back();
        for (const auto& c : children[cur])
            if (seen.insert(c).second) stack.push_back(c);
    }
    seen.erase(id);
    return seen;
}

std::optional<std::vector<std::string>> TaskGraph::findCycle() const {
    // DFS с тремя цветами: 0 — не посещена, 1 — в стеке, 2 — обработана.
    // Идём по рёбрам «задача -> предшественник», найденный путь разворачиваем,
    // чтобы показать его в порядке выполнения.
    std::map<std::string, int> color;
    std::vector<std::string> path;
    std::optional<std::vector<std::string>> result;

    std::function<bool(const std::string&)> dfs = [&](const std::string& v) -> bool {
        color[v] = 1;
        path.push_back(v);
        for (const auto& p : tasks_.at(v).dependsOn) {
            if (!has(p)) continue;  // неизвестные ссылки сообщаются отдельно
            if (color[p] == 1) {
                auto start = std::find(path.begin(), path.end(), p);
                std::vector<std::string> cycle(start, path.end());
                cycle.push_back(p);
                std::reverse(cycle.begin(), cycle.end());
                result = cycle;
                return true;
            }
            if (color[p] == 0 && dfs(p)) return true;
        }
        path.pop_back();
        color[v] = 2;
        return false;
    };

    for (const auto& kv : tasks_)
        if (color[kv.first] == 0 && dfs(kv.first)) return result;
    return std::nullopt;
}

std::vector<std::string> TaskGraph::validate() const {
    std::vector<std::string> errors;
    if (tasks_.size() > kMaxTasks)
        errors.push_back("превышен лимит числа задач: " + std::to_string(tasks_.size()) + " > " +
                         std::to_string(kMaxTasks));
    if (edgeCount() > kMaxEdges)
        errors.push_back("превышен лимит числа связей: " + std::to_string(edgeCount()) + " > " +
                         std::to_string(kMaxEdges));
    for (const auto& kv : tasks_) {
        const Task& t = kv.second;
        try {
            checkTaskFields(t);
        } catch (const GraphError& e) {
            errors.push_back(e.what());
        }
        std::set<std::string> seen;
        for (const auto& p : t.dependsOn) {
            if (p == t.id) errors.push_back("задача " + t.id + " зависит сама от себя");
            else if (!has(p)) errors.push_back("задача " + t.id + " ссылается на неизвестную задачу " + p);
            if (!seen.insert(p).second) errors.push_back("задача " + t.id + ": повторная зависимость от " + p);
        }
    }
    if (errors.empty()) {
        if (auto cycle = findCycle()) errors.push_back("обнаружена циклическая зависимость: " + join(*cycle, " -> "));
    }
    return errors;
}

std::vector<std::string> TaskGraph::topologicalOrder() const {
    // Алгоритм Кана: множество std::set всегда отдаёт минимальный ID первым
    std::map<std::string, size_t> indegree;
    std::map<std::string, std::vector<std::string>> children;
    for (const auto& kv : tasks_) {
        indegree[kv.first] += 0;
        for (const auto& p : kv.second.dependsOn) {
            if (!has(p)) continue;
            indegree[kv.first]++;
            children[p].push_back(kv.first);
        }
    }
    std::set<std::string> ready;
    for (const auto& kv : indegree)
        if (kv.second == 0) ready.insert(kv.first);
    std::vector<std::string> order;
    while (!ready.empty()) {
        std::string v = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(v);
        for (const auto& c : children[v])
            if (--indegree[c] == 0) ready.insert(c);
    }
    return order;  // если есть цикл, порядок будет неполным
}

TaskGraph TaskGraph::subgraphFor(const std::string& target) const {
    if (!has(target)) throw GraphError("целевая задача " + target + " не найдена");
    std::set<std::string> keep = ancestors(target);
    keep.insert(target);
    TaskGraph g;
    for (const auto& id : keep) g.tasks_[id] = tasks_.at(id);
    return g;
}

Json TaskGraph::toJson() const {
    Json arr = Json::array();
    for (const auto& kv : tasks_) {
        const Task& t = kv.second;
        Json o = Json::object();
        o["id"] = t.id;
        o["executable"] = t.executable;
        o["args"] = Json(t.args);
        o["dependsOn"] = Json(t.dependsOn);
        if (!t.workdir.empty()) o["workdir"] = t.workdir;
        if (t.timeoutSec) o["timeoutSec"] = t.timeoutSec;
        if (t.retries) o["retries"] = t.retries;
        arr.push(o);
    }
    Json root = Json::object();
    root["tasks"] = arr;
    return root;
}

TaskGraph TaskGraph::fromJson(const Json& j) {
    if (!j.isObject()) throw GraphError("корень конфигурации должен быть объектом {\"tasks\": [...]}");
    for (const auto& k : j.keys())
        if (k != "tasks") throw GraphError("неизвестное поле верхнего уровня \"" + k + "\"");
    if (!j["tasks"].isArray()) throw GraphError("поле \"tasks\" обязательно и должно быть массивом");

    static const std::set<std::string> required{"id", "executable", "args", "dependsOn"};
    static const std::set<std::string> optional{"workdir", "timeoutSec", "retries"};

    TaskGraph g;
    size_t index = 0;
    for (const auto& item : j["tasks"].items()) {
        std::string where = "tasks[" + std::to_string(index++) + "]";
        if (!item.isObject()) throw GraphError(where + ": задача должна быть объектом");
        for (const auto& k : item.keys())
            if (!required.count(k) && !optional.count(k))
                throw GraphError(where + ": неизвестное поле \"" + k + "\"");
        for (const auto& k : required)
            if (!item.has(k)) throw GraphError(where + ": отсутствует обязательное поле \"" + k + "\"");
        Task t;
        try {
            t.id = item["id"].asString();
            where += " (" + t.id + ")";
            t.executable = item["executable"].asString();
            t.args = item["args"].asStringList();
            t.dependsOn = item["dependsOn"].asStringList();
            if (item.has("workdir")) t.workdir = item["workdir"].asString();
            if (item.has("timeoutSec")) t.timeoutSec = static_cast<int>(item["timeoutSec"].asInt());
            if (item.has("retries")) t.retries = static_cast<int>(item["retries"].asInt());
        } catch (const JsonError& e) {
            throw GraphError(where + ": " + e.what());
        }
        if (g.has(t.id)) throw GraphError(where + ": повторяющийся ID задачи " + t.id);
        g.tasks_[t.id] = t;
    }
    return g;
}

}  // namespace tsch
