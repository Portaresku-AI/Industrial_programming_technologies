#include "roles.hpp"

namespace tsch {

const char* toString(Role r) {
    switch (r) {
        case Role::Viewer: return "viewer";
        case Role::Operator: return "operator";
        case Role::Editor: return "editor";
        case Role::Admin: return "admin";
    }
    return "?";
}

const char* toString(Permission p) {
    switch (p) {
        case Permission::ViewStatus: return "view-status";
        case Permission::ViewConfig: return "view-config";
        case Permission::ViewLogs: return "view-logs";
        case Permission::EditConfig: return "edit-config";
        case Permission::ManageSchedules: return "manage-schedules";
        case Permission::ToggleSchedules: return "toggle-schedules";
        case Permission::RunTasks: return "run-tasks";
        case Permission::CancelRuns: return "cancel-runs";
        case Permission::ManageUsers: return "manage-users";
        case Permission::ViewAudit: return "view-audit";
    }
    return "?";
}

std::optional<Role> roleFromString(const std::string& s) {
    if (s == "viewer") return Role::Viewer;
    if (s == "operator") return Role::Operator;
    if (s == "editor") return Role::Editor;
    if (s == "admin") return Role::Admin;
    return std::nullopt;
}

bool hasPermission(Role role, Permission p) {
    switch (p) {
        // Наблюдение доступно всем ролям
        case Permission::ViewStatus:
        case Permission::ViewConfig:
        case Permission::ViewLogs:
            return true;
        // Изменение конфигурации — только конфигуратор и администратор
        case Permission::EditConfig:
        case Permission::ManageSchedules:
            return role == Role::Editor || role == Role::Admin;
        // Управление выполнением — только оператор и администратор
        case Permission::ToggleSchedules:
        case Permission::RunTasks:
        case Permission::CancelRuns:
            return role == Role::Operator || role == Role::Admin;
        // Администрирование
        case Permission::ManageUsers:
        case Permission::ViewAudit:
            return role == Role::Admin;
    }
    return false;
}

std::vector<Permission> allPermissions() {
    return {Permission::ViewStatus,      Permission::ViewConfig,      Permission::ViewLogs, Permission::EditConfig,
            Permission::ManageSchedules, Permission::ToggleSchedules, Permission::RunTasks, Permission::CancelRuns,
            Permission::ManageUsers,     Permission::ViewAudit};
}

const char* describe(Role r) {
    switch (r) {
        case Role::Viewer: return "наблюдатель: мониторинг и журналы";
        case Role::Operator: return "оператор: запуск и отмена, вкл/выкл расписаний";
        case Role::Editor: return "конфигуратор: задачи, зависимости, расписания";
        case Role::Admin: return "администратор: все операции, пользователи, аудит";
    }
    return "?";
}

}  // namespace tsch
