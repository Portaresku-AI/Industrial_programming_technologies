// Обработка команд клиента: определение роли, проверка прав, выполнение, аудит.
#pragma once

#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "../common/daemon_config.hpp"
#include "../common/json.hpp"
#include "../core/roles.hpp"
#include "../storage/database.hpp"
#include "process_runner.hpp"
#include "scheduler.hpp"

namespace tsch {

// Кто обратился к службе (определяется ядром ОС через SO_PEERCRED — подделать нельзя)
struct Peer {
    unsigned uid = 0;
    int pid = 0;
    std::string user;
};

class RequestHandler {
public:
    RequestHandler(Database& db, Scheduler& sched, ProcessRunner& runner, const DaemonConfig& cfg);

    // Запрос: {"cmd": "...", "args": {...}}; ответ: {"ok": true, "data": ...}
    // или {"ok": false, "code": N, "error": "..."}
    Json handle(const Json& request, const Peer& peer);

private:
    struct Command {
        std::optional<Permission> permission;  // nullopt — доступно всем
        bool audited;                          // записывать в журнал аудита
        std::function<Json(const Json& args, const Peer& peer)> fn;
    };

    std::optional<Role> resolveRole(const Peer& peer);
    void registerCommands();
    // Изменение графа: копия -> операция -> проверка -> сохранение в одной транзакции
    void mutateGraph(const std::function<void(TaskGraph&)>& op);

    Database& db_;
    Scheduler& sched_;
    ProcessRunner& runner_;
    const DaemonConfig& cfg_;
    std::time_t startedAt_;
    std::map<std::string, Command> commands_;
};

}  // namespace tsch
