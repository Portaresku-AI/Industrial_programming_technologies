#include "common/util.hpp"
#include "core/run_plan.hpp"
#include "test_framework.hpp"

using namespace tsch;

namespace {

Task mk(const std::string& id) {
    Task t;
    t.id = id;
    t.executable = "/bin/true";
    return t;
}

// A -> B -> D, C независима (сценарий AT-05)
TaskGraph sample() {
    TaskGraph g;
    for (auto id : {"A", "B", "C", "D"}) g.addTask(mk(id));
    g.addDependency("B", "A");
    g.addDependency("D", "B");
    return g;
}

}  // namespace

TEST("План: готовы только задачи без предшественников, по возрастанию ID") {
    RunPlan p(sample());
    CHECK_EQ(join(p.readyTasks(), ","), std::string("A,C"));
}

TEST("План: потомок готов только после успеха предшественника (AT-01)") {
    RunPlan p(sample());
    p.markRunning("A");
    CHECK_EQ(join(p.readyTasks(), ","), std::string("C"));
    p.markSucceeded("A");
    CHECK_EQ(join(p.readyTasks(), ","), std::string("B,C"));
}

TEST("План: сбой пропускает транзитивных потомков, независимая ветвь выполняется (AT-05)") {
    RunPlan p(sample());
    p.markRunning("A");
    auto skipped = p.markFailed("A");
    CHECK_EQ(join(skipped, ","), std::string("B,D"));
    CHECK(p.status("B") == TaskStatus::Skipped);
    CHECK_EQ(join(p.readyTasks(), ","), std::string("C"));
    p.markRunning("C");
    p.markSucceeded("C");
    CHECK(p.finished());
    CHECK(!p.allSucceeded());
    CHECK_EQ(p.count(TaskStatus::Skipped), static_cast<size_t>(2));
}

TEST("План: ромб — D ждёт обе ветви (AT-02)") {
    TaskGraph g;
    for (auto id : {"A", "B", "C", "D"}) g.addTask(mk(id));
    g.addDependency("B", "A");
    g.addDependency("C", "A");
    g.addDependency("D", "B");
    g.addDependency("D", "C");
    RunPlan p(g);
    p.markRunning("A");
    p.markSucceeded("A");
    p.markRunning("B");
    p.markSucceeded("B");
    CHECK_EQ(join(p.readyTasks(), ","), std::string("C"));  // D ещё не готова
    p.markRunning("C");
    p.markSucceeded("C");
    CHECK_EQ(join(p.readyTasks(), ","), std::string("D"));
}

TEST("План: повтор возвращает задачу в Pending, отмена — оставшиеся в Cancelled") {
    RunPlan p(sample());
    p.markRunning("A");
    p.markPendingForRetry("A");
    CHECK(p.status("A") == TaskStatus::Pending);
    auto cancelled = p.cancelPending();
    CHECK_EQ(cancelled.size(), static_cast<size_t>(4));
    CHECK(p.finished());
    CHECK_THROWS(p.markRunning("A"), GraphError);
}
