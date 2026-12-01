// Режим службы: «tsch daemon --config /etc/tsch/tsch.conf».
#include <cerrno>
#include <csignal>
#include <cstring>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../common/daemon_config.hpp"
#include "../common/log.hpp"
#include "../common/util.hpp"
#include "../storage/database.hpp"
#include "process_runner.hpp"
#include "request_handler.hpp"
#include "scheduler.hpp"
#include "server.hpp"

namespace tsch {

namespace {

volatile sig_atomic_t g_stop = 0;
void onStop(int) { g_stop = 1; }

// Блокировка единственного экземпляра службы на один файл базы данных
int lockInstance(const std::string& dbPath) {
    std::string lockPath = dbPath + ".lock";
    int fd = ::open(lockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0640);
    if (fd < 0) throw AppError(kExitInternal, "не удалось открыть " + lockPath + ": " + std::strerror(errno));
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0)
        throw AppError(kExitInternal, "другой экземпляр службы уже работает с " + dbPath);
    return fd;
}

}  // namespace

int runDaemon(const std::string& configPath) {
    DaemonConfig cfg = DaemonConfig::load(configPath);
    logSetFile(cfg.logFile);
    logInfo(std::string("tsch ") + kVersion + ": запуск службы, настройки " + configPath);

    ::umask(0077);  // данные службы недоступны другим пользователям — только через сокет
    makeDirs(dirName(cfg.databasePath), 0700);
    makeDirs(cfg.runsDir, 0700);
    makeDirs(cfg.defaultWorkdir, 0750);
    int lockFd = lockInstance(cfg.databasePath);

    struct sigaction sa{};
    sa.sa_handler = onStop;
    sigemptyset(&sa.sa_mask);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);
    ::signal(SIGPIPE, SIG_IGN);
    ::signal(SIGHUP, SIG_IGN);

    Database db(cfg.databasePath);
    ProcessRunner runner(cfg.runsDir, cfg.defaultWorkdir, cfg.killGraceSec);
    Scheduler scheduler(db, runner, cfg);
    scheduler.recover();  // контроль итогов задач, выполнявшихся во время простоя службы
    RequestHandler handler(db, scheduler, runner, cfg);
    Server server(cfg.socketPath, handler);
    db.audit("tsch", "system", "daemon.start", "pid " + std::to_string(::getpid()), "OK");

    while (!g_stop) {
        server.pollOnce(cfg.tickMs);
        try {
            scheduler.tick();
        } catch (const std::exception& e) {
            logError(std::string("ошибка цикла планировщика: ") + e.what());
        }
    }

    size_t running = scheduler.runningTaskCount();
    logInfo("остановка службы; выполняющихся задач: " + std::to_string(running) +
            (running ? " — они продолжат работу и будут подхвачены при следующем запуске" : ""));
    db.audit("tsch", "system", "daemon.stop", "running tasks: " + std::to_string(running), "OK");
    ::close(lockFd);
    return kExitOk;
}

}  // namespace tsch
