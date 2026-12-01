#include <chrono>

#include "common/util.hpp"
#include "core/task_graph.hpp"
#include "test_framework.hpp"

using namespace tsch;

namespace {

Task mk(const std::string& id) {
    Task t;
    t.id = id;
    t.executable = "/bin/true";
    return t;
}

TaskGraph chain() {  // A -> B -> C
    TaskGraph g;
    g.addTask(mk("A"));
    g.addTask(mk("B"));
    g.addTask(mk("C"));
    g.addDependency("B", "A");
    g.addDependency("C", "B");
    return g;
}

}  // namespace

TEST("Граф: цепочка A->B->C, топологический порядок") {
    TaskGraph g = chain();
    CHECK_EQ(join(g.topologicalOrder(), ","), std::string("A,B,C"));
    CHECK(g.validate().empty());
}

TEST("Граф: при равенстве выбирается меньший ID (ромб)") {
    TaskGraph g;
    for (auto id : {"D", "C", "B", "A"}) g.addTask(mk(id));
    g.addDependency("B", "A");
    g.addDependency("C", "A");
    g.addDependency("D", "B");
    g.addDependency("D", "C");
    CHECK_EQ(join(g.topologicalOrder(), ","), std::string("A,B,C,D"));
}

TEST("Граф: цикл и самозависимость отклоняются при редактировании (AT-03)") {
    TaskGraph g = chain();
    CHECK_THROWS(g.addDependency("A", "C"), GraphError);  // C -> A замкнёт цикл
    CHECK_THROWS(g.addDependency("A", "A"), GraphError);
    CHECK_THROWS(g.addDependency("B", "A"), GraphError);  // повторная связь
    CHECK_THROWS(g.addDependency("B", "X"), GraphError);  // неизвестный ID
    CHECK(g.validate().empty());                          // граф не испорчен
}

TEST("Граф: validate находит цикл в загруженном JSON с путём цикла") {
    Json j = Json::parse(R"({"tasks": [
        {"id": "A", "executable": "/bin/true", "args": [], "dependsOn": ["B"]},
        {"id": "B", "executable": "/bin/true", "args": [], "dependsOn": ["A"]}]})");
    TaskGraph g = TaskGraph::fromJson(j);
    auto errors = g.validate();
    CHECK_EQ(errors.size(), static_cast<size_t>(1));
    CHECK(errors[0].find("цикл") != std::string::npos);
}

TEST("Граф: строгая схема JSON (AT-04)") {
    CHECK_THROWS(TaskGraph::fromJson(Json::parse(R"({"tasks": [{"id": "A", "executable": "/bin/true", "args": []}]})")), GraphError);
    CHECK_THROWS(TaskGraph::fromJson(Json::parse(R"({"tasks": [{"id": "A", "executable": "/bin/true", "args": [], "dependsOn": [], "x": 1}]})")), GraphError);
    CHECK_THROWS(TaskGraph::fromJson(Json::parse(R"({"tasks": [{"id": "A", "executable": "/bin/true", "args": [1], "dependsOn": []}]})")), GraphError);
    CHECK_THROWS(TaskGraph::fromJson(Json::parse(R"({"tasks": [
        {"id": "A", "executable": "/bin/true", "args": [], "dependsOn": []},
        {"id": "A", "executable": "/bin/true", "args": [], "dependsOn": []}]})")), GraphError);
    TaskGraph g = TaskGraph::fromJson(Json::parse(R"({"tasks": [
        {"id": "A", "executable": "bin/true", "args": [], "dependsOn": ["Z", "A"]}]})"));
    auto errors = g.validate();
    CHECK(errors.size() >= 3);  // относительный путь, неизвестная Z, самозависимость
}

TEST("Граф: удаление задачи, от которой зависят, запрещено (AT-14)") {
    TaskGraph g = chain();
    CHECK_THROWS(g.removeTask("A"), GraphError);
    g.removeDependency("B", "A");
    g.removeTask("A");
    CHECK(!g.has("A"));
    CHECK_THROWS(g.removeDependency("B", "A"), GraphError);
}

TEST("Граф: подграф цели включает всех предшественников") {
    TaskGraph g = chain();
    g.addTask(mk("X"));
    TaskGraph s = g.subgraphFor("B");
    CHECK_EQ(s.size(), static_cast<size_t>(2));
    CHECK(s.has("A") && s.has("B") && !s.has("C") && !s.has("X"));
}

TEST("Граф: сериализация туда-обратно") {
    TaskGraph g = chain();
    Task t = mk("D");
    t.args = {"файл с пробелами.txt", "a&b|c"};
    t.timeoutSec = 10;
    t.retries = 2;
    g.addTask(t);
    TaskGraph g2 = TaskGraph::fromJson(Json::parse(g.toJson().dump(2)));
    CHECK_EQ(g2.toJson().dump(), g.toJson().dump());
    CHECK_EQ(g2.get("D").args[1], std::string("a&b|c"));
}

TEST("Граф: проверка 1000 задач и 10000 связей быстрее 1 с (NFR-01)") {
    TaskGraph g;
    for (int i = 0; i < 1000; ++i) {
        char id[16];
        std::snprintf(id, sizeof id, "t%04d", i);
        g.addTask(mk(id));
    }
    Json j = g.toJson();
    // 10 связей на задачу с предшественниками из более ранних задач (ацикличный граф)
    Json tasks = Json::array();
    int edges = 0;
    for (size_t i = 0; i < j["tasks"].items().size(); ++i) {
        Json t = j["tasks"].items()[i];
        Json deps = Json::array();
        for (int k = 1; k <= 10 && static_cast<int>(i) - k >= 0 && edges < 10000; ++k, ++edges) {
            char id[16];
            std::snprintf(id, sizeof id, "t%04d", static_cast<int>(i) - k);
            deps.push(id);
        }
        t["dependsOn"] = deps;
        tasks.push(t);
    }
    Json root = Json::object();
    root["tasks"] = tasks;
    auto start = std::chrono::steady_clock::now();
    TaskGraph big = TaskGraph::fromJson(root);
    auto errors = big.validate();
    auto order = big.topologicalOrder();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CHECK(errors.empty());
    CHECK_EQ(order.size(), static_cast<size_t>(1000));
    CHECK(ms < 1000);
}
