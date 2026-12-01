#include "core/roles.hpp"
#include "test_framework.hpp"

using namespace tsch;

TEST("Роли: конфигуратор редактирует, но не запускает") {
    CHECK(hasPermission(Role::Editor, Permission::EditConfig));
    CHECK(hasPermission(Role::Editor, Permission::ManageSchedules));
    CHECK(!hasPermission(Role::Editor, Permission::RunTasks));
    CHECK(!hasPermission(Role::Editor, Permission::ToggleSchedules));
}

TEST("Роли: оператор запускает, но не редактирует") {
    CHECK(hasPermission(Role::Operator, Permission::RunTasks));
    CHECK(hasPermission(Role::Operator, Permission::CancelRuns));
    CHECK(hasPermission(Role::Operator, Permission::ToggleSchedules));
    CHECK(!hasPermission(Role::Operator, Permission::EditConfig));
    CHECK(!hasPermission(Role::Operator, Permission::ManageUsers));
}

TEST("Роли: наблюдатель только смотрит") {
    CHECK(hasPermission(Role::Viewer, Permission::ViewStatus));
    CHECK(hasPermission(Role::Viewer, Permission::ViewLogs));
    for (Permission p : {Permission::EditConfig, Permission::RunTasks, Permission::CancelRuns, Permission::ManageUsers,
                         Permission::ViewAudit, Permission::ToggleSchedules, Permission::ManageSchedules})
        CHECK(!hasPermission(Role::Viewer, p));
}

TEST("Роли: администратор может всё; разбор имён ролей") {
    for (Permission p : allPermissions()) CHECK(hasPermission(Role::Admin, p));
    CHECK(roleFromString("operator") == Role::Operator);
    CHECK(!roleFromString("root").has_value());
}
