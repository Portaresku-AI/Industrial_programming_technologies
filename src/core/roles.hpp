// Ролевая модель доступа (RBAC).
//
//  Роль       | Назначение
//  -----------+-----------------------------------------------------------
//  viewer     | наблюдатель: мониторинг, история, журналы задач
//  operator   | оператор: запуск/отмена графа, вкл/выкл расписаний
//  editor     | конфигуратор: правка задач, связей, расписаний; без запуска
//  admin      | администратор: всё, включая пользователей и аудит
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace tsch {

enum class Role { Viewer, Operator, Editor, Admin };

enum class Permission {
    ViewStatus,       // status, watch, runs, show, stats
    ViewConfig,       // list, export, validate, schedule list
    ViewLogs,         // logs
    EditConfig,       // add, edit, remove, depend, undepend, import
    ManageSchedules,  // schedule add/remove
    ToggleSchedules,  // schedule enable/disable
    RunTasks,         // run
    CancelRuns,       // cancel
    ManageUsers,      // user add/remove/list
    ViewAudit         // audit
};

const char* toString(Role r);
const char* toString(Permission p);
std::optional<Role> roleFromString(const std::string& s);
bool hasPermission(Role role, Permission p);
std::vector<Permission> allPermissions();
// Человекочитаемое описание роли
const char* describe(Role r);

}  // namespace tsch
