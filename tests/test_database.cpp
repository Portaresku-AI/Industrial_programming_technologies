#include <cstdio>
#include <string>

#include <unistd.h>

#include "storage/database.hpp"
#include "test_framework.hpp"

using namespace tsch;

namespace {

std::string tempDb() {
    std::string p = "/tmp/tsch_test_" + std::to_string(::getpid()) + ".db";
    for (const char* suffix : {"", "-wal", "-shm"}) std::remove((p + suffix).c_str());
    return p;
}

}  // namespace

TEST("БД: граф сохраняется и загружается без изменений") {
    std::string path = tempDb();
    {
        Database db(path);
        TaskGraph g;
        Task a;
        a.id = "A";
        a.executable = "/bin/echo";
        a.args = {"привет", "мир с пробелом"};
        Task b = a;
        b.id = "B";
        b.timeoutSec = 30;
        g.addTask(a);
        g.addTask(b);
        g.addDependency("B", "A");
        db.saveGraph(g);
    }
    Database db(path);  // новое соединение — данные пережили «перезапуск»
    TaskGraph g = db.loadGraph();
    CHECK_EQ(g.size(), static_cast<size_t>(2));
    CHECK_EQ(g.get("B").dependsOn.front(), std::string("A"));
    CHECK_EQ(g.get("A").args[1], std::string("мир с пробелом"));
    CHECK_EQ(g.get("B").timeoutSec, 30);
    std::remove(path.c_str());
}

TEST("БД: запуск и состояния задач для восстановления") {
    std::string path = tempDb();
    Database db(path);
    TaskGraph g;
    Task a;
    a.id = "A";
    a.executable = "/bin/true";
    g.addTask(a);
    long long id = db.createRun("manual", "", "tester", g);
    CHECK_EQ(db.activeRuns().size(), static_cast<size_t>(1));
    TaskRunRec tr;
    tr.runId = id;
    tr.taskId = "A";
    tr.status = "Running";
    tr.attempt = 1;
    tr.pid = 12345;
    tr.pidStart = 999;
    db.updateTaskRun(tr);
    auto trs = db.taskRuns(id);
    CHECK_EQ(trs[0].pid, 12345);
    CHECK_EQ(trs[0].status, std::string("Running"));
    db.finishRun(id, "Succeeded", 1);
    CHECK(db.activeRuns().empty());
    std::remove(path.c_str());
}

TEST("БД: роли пользователей и аудит") {
    std::string path = tempDb();
    Database db(path);
    db.setUser("alice", Role::Editor, "root");
    CHECK(db.userRole("alice") == Role::Editor);
    db.setUser("alice", Role::Operator, "root");  // переназначение
    CHECK(db.userRole("alice") == Role::Operator);
    CHECK(!db.userRole("bob").has_value());
    CHECK(db.removeUser("alice"));
    db.audit("root", "admin", "task.add", "{}", "OK");
    CHECK_EQ(db.listAudit(10).size(), static_cast<size_t>(1));
    std::remove(path.c_str());
}
