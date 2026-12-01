#include "run_plan.hpp"

namespace tsch {

RunPlan::RunPlan(TaskGraph graph) : graph_(std::move(graph)) {
    for (const Task* t : graph_.tasks()) status_[t->id] = TaskStatus::Pending;
}

TaskStatus RunPlan::status(const std::string& id) const {
    auto it = status_.find(id);
    if (it == status_.end()) throw GraphError("задача " + id + " не входит в запуск");
    return it->second;
}

void RunPlan::setStatus(const std::string& id, TaskStatus s) {
    if (!status_.count(id)) throw GraphError("задача " + id + " не входит в запуск");
    status_[id] = s;
}

std::vector<std::string> RunPlan::readyTasks() const {
    std::vector<std::string> ready;
    for (const auto& kv : status_) {  // std::map — уже по возрастанию ID
        if (kv.second != TaskStatus::Pending) continue;
        bool ok = true;
        for (const auto& p : graph_.get(kv.first).dependsOn) {
            if (status(p) != TaskStatus::Succeeded) { ok = false; break; }
        }
        if (ok) ready.push_back(kv.first);
    }
    return ready;
}

void RunPlan::markRunning(const std::string& id) {
    if (status(id) != TaskStatus::Pending) throw GraphError("задача " + id + " не в состоянии Pending");
    status_[id] = TaskStatus::Running;
}

void RunPlan::markSucceeded(const std::string& id) { status_.at(id) = TaskStatus::Succeeded; }

void RunPlan::markPendingForRetry(const std::string& id) { status_.at(id) = TaskStatus::Pending; }

std::vector<std::string> RunPlan::markFailed(const std::string& id) {
    status_.at(id) = TaskStatus::Failed;
    std::vector<std::string> skipped;
    for (const auto& d : graph_.descendants(id)) {
        if (status_.at(d) == TaskStatus::Pending) {
            status_[d] = TaskStatus::Skipped;
            skipped.push_back(d);
        }
    }
    return skipped;
}

std::vector<std::string> RunPlan::cancelPending() {
    std::vector<std::string> out;
    for (auto& kv : status_) {
        if (kv.second == TaskStatus::Pending) {
            kv.second = TaskStatus::Cancelled;
            out.push_back(kv.first);
        }
    }
    return out;
}

void RunPlan::markCancelled(const std::string& id) { status_.at(id) = TaskStatus::Cancelled; }

bool RunPlan::finished() const {
    for (const auto& kv : status_)
        if (kv.second == TaskStatus::Pending || kv.second == TaskStatus::Running) return false;
    return true;
}

bool RunPlan::allSucceeded() const {
    for (const auto& kv : status_)
        if (kv.second != TaskStatus::Succeeded) return false;
    return true;
}

size_t RunPlan::count(TaskStatus s) const {
    size_t n = 0;
    for (const auto& kv : status_)
        if (kv.second == s) ++n;
    return n;
}

}  // namespace tsch
