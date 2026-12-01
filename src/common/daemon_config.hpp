// Настройки службы: файл /etc/tsch/tsch.conf в формате "ключ = значение".
#pragma once

#include <string>

namespace tsch {

struct DaemonConfig {
    std::string socketPath = "/run/tsch/tsch.sock";
    std::string databasePath = "/var/lib/tsch/tsch.db";
    std::string runsDir = "/var/lib/tsch/runs";       // журналы и файлы результатов задач
    std::string defaultWorkdir = "/var/lib/tsch/work"; // рабочий каталог задач по умолчанию
    std::string logFile;                                  // пусто = stderr (journald)
    int maxParallel = 2;                                  // одновременно выполняемых задач
    int tickMs = 200;                                     // период цикла планировщика
    int historyLimit = 500;                               // сколько запусков хранить в истории
    int killGraceSec = 5;                                 // SIGTERM -> SIGKILL при отмене/тайм-ауте

    static DaemonConfig load(const std::string& path);  // бросает AppError
};

// Путь к сокету для клиента: --socket, затем $TSCH_SOCKET, затем значение по умолчанию
std::string resolveClientSocket(const std::string& cliOption);

}  // namespace tsch
