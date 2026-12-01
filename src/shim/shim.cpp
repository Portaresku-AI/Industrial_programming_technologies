// Процесс-надзиратель (shim) одной задачи.
//
// Обязанности:
//  1) записать свой PID в <task>.<attempt>.pid (для восстановления после сбоя службы);
//  2) запустить программу задачи через execv (без оболочки), направив вывод в <task>.log;
//  3) следить за тайм-аутом и запросом отмены (SIGTERM), при необходимости — SIGKILL;
//  4) атомарно записать итог в <task>.<attempt>.exit.
// Shim работает независимо от службы, поэтому итог задачи не теряется,
// даже если служба упала во время её выполнения.
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../common/json.hpp"
#include "../common/util.hpp"
#include "../daemon/process_runner.hpp"

namespace tsch {

namespace {

volatile sig_atomic_t g_stopRequested = 0;

void onStopSignal(int) { g_stopRequested = 1; }

void writeAll(int fd, const std::string& s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = ::write(fd, s.data() + off, s.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        off += static_cast<size_t>(n);
    }
}

void sleepMs(int ms) {
    timespec ts{ms / 1000, (ms % 1000) * 1000000L};
    ::nanosleep(&ts, nullptr);
}

struct ShimArgs {
    std::string dir, task, workdir, run;
    int attempt = 1;
    int timeoutSec = 0;
    int graceSec = 5;
    std::vector<std::string> command;
};

bool parseArgs(int argc, char** argv, ShimArgs& a) {
    int i = 0;
    for (; i < argc; ++i) {
        std::string k = argv[i];
        if (k == "--") { ++i; break; }
        if (i + 1 >= argc) return false;
        std::string v = argv[++i];
        long long n = 0;
        if (k == "--dir") a.dir = v;
        else if (k == "--task") a.task = v;
        else if (k == "--run") a.run = v;
        else if (k == "--workdir") a.workdir = v;
        else if (k == "--attempt" && parseInt(v, n)) a.attempt = static_cast<int>(n);
        else if (k == "--timeout" && parseInt(v, n)) a.timeoutSec = static_cast<int>(n);
        else if (k == "--grace" && parseInt(v, n)) a.graceSec = static_cast<int>(n);
        else return false;
    }
    for (; i < argc; ++i) a.command.emplace_back(argv[i]);
    return !a.dir.empty() && !a.task.empty() && !a.command.empty();
}

}  // namespace

int runShim(int argc, char** argv) {
    ShimArgs a;
    if (!parseArgs(argc, argv, a)) {
        std::fprintf(stderr, "tsch __shim: неверные аргументы (служебный режим)\n");
        return kExitUsage;
    }
    const std::string base = a.dir + "/" + a.task + "." + std::to_string(a.attempt);
    const int64_t startedAt = nowMs();

    // 1. PID-файл: "<pid> <starttime>"
    long long myStart = ProcessRunner::processStartTime(::getpid());
    try {
        writeFileAtomic(base + ".pid", std::to_string(::getpid()) + " " + std::to_string(myStart) + "\n", 0640);
    } catch (...) {
    }

    // Сигналы: SIGTERM/SIGINT — запрос отмены; SIGHUP/SIGPIPE игнорируем
    struct sigaction sa{};
    sa.sa_handler = onStopSignal;
    sigemptyset(&sa.sa_mask);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);
    ::signal(SIGHUP, SIG_IGN);
    ::signal(SIGPIPE, SIG_IGN);

    int logFd = ::open((a.dir + "/" + a.task + ".log").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    std::string cmdline;
    for (const auto& c : a.command) cmdline += (cmdline.empty() ? "" : " ") + quoteArg(c);
    if (logFd >= 0)
        writeAll(logFd, "===== " + formatTime(nowSec()) + " | попытка " + std::to_string(a.attempt) + " | " + cmdline +
                            " =====\n");

    // Канал для сообщения об ошибке exec: закрывается автоматически при успешном exec (O_CLOEXEC)
    int pipefd[2];
    if (::pipe2(pipefd, O_CLOEXEC) != 0) return kExitInternal;

    std::vector<char*> cargv;
    for (auto& c : a.command) cargv.push_back(&c[0]);
    cargv.push_back(nullptr);
    std::string envRun = a.run, envTask = a.task, envAttempt = std::to_string(a.attempt);

    pid_t child = ::fork();
    if (child == 0) {
        ::setpgid(0, 0);  // своя группа процессов — чтобы остановить и потомков задачи
        for (int s : {SIGTERM, SIGINT, SIGHUP, SIGPIPE}) ::signal(s, SIG_DFL);
        ::close(pipefd[0]);
        int devnull = ::open("/dev/null", O_RDONLY);
        if (devnull >= 0) ::dup2(devnull, 0);
        if (logFd >= 0) {
            ::dup2(logFd, 1);
            ::dup2(logFd, 2);
        }
        int stage = 0;
        if (!a.workdir.empty() && ::chdir(a.workdir.c_str()) != 0) {
            stage = 1;
        } else {
            ::setenv("TSCH_RUN_ID", envRun.c_str(), 1);
            ::setenv("TSCH_TASK_ID", envTask.c_str(), 1);
            ::setenv("TSCH_ATTEMPT", envAttempt.c_str(), 1);
            ::execv(cargv[0], cargv.data());  // без оболочки: аргументы передаются буквально
            stage = 2;
        }
        int info[2] = {stage, errno};
        ssize_t ignored = ::write(pipefd[1], info, sizeof info);
        (void)ignored;
        ::_exit(stage == 1 ? 126 : 127);
    }

    TaskOutcome out;
    if (child < 0) {
        out.kind = "exec_error";
        out.message = std::string("fork: ") + std::strerror(errno);
    } else {
        ::setpgid(child, child);
        ::close(pipefd[1]);
        int info[2] = {0, 0};
        ssize_t n;
        do {
            n = ::read(pipefd[0], info, sizeof info);
        } while (n < 0 && errno == EINTR);
        ::close(pipefd[0]);

        int status = 0;
        if (n == static_cast<ssize_t>(sizeof info)) {
            // exec не удался
            while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            out.kind = "exec_error";
            out.message = std::string(info[0] == 1 ? "рабочий каталог " + a.workdir + ": " : "") + std::strerror(info[1]);
        } else {
            // Ожидание завершения с контролем тайм-аута и отмены
            using Clock = std::chrono::steady_clock;
            auto start = Clock::now();
            bool termSent = false, killSent = false, timedOut = false, cancelled = false;
            Clock::time_point killAt;
            while (true) {
                pid_t r = ::waitpid(child, &status, WNOHANG);
                if (r == child) break;
                if (r < 0 && errno != EINTR) break;
                auto now = Clock::now();
                if (g_stopRequested && !termSent) {
                    cancelled = true;
                    ::kill(-child, SIGTERM);
                    termSent = true;
                    killAt = now + std::chrono::seconds(a.graceSec);
                }
                if (a.timeoutSec > 0 && !termSent && now - start >= std::chrono::seconds(a.timeoutSec)) {
                    timedOut = true;
                    ::kill(-child, SIGTERM);
                    termSent = true;
                    killAt = now + std::chrono::seconds(a.graceSec);
                }
                if (termSent && !killSent && now >= killAt) {
                    ::kill(-child, SIGKILL);
                    killSent = true;
                }
                sleepMs(100);
            }
            if (cancelled) {
                out.kind = "cancelled";
            } else if (timedOut) {
                out.kind = "timeout";
                out.code = a.timeoutSec;
            } else if (WIFEXITED(status)) {
                out.kind = "exit";
                out.code = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                out.kind = "signal";
                out.code = WTERMSIG(status);
            } else {
                out.kind = "lost";
                out.message = "не удалось получить статус процесса";
            }
        }
    }
    out.finishedAt = nowMs();

    if (logFd >= 0) {
        writeAll(logFd, "===== " + formatTime(nowSec()) + " | итог: " + out.describe() + " | длительность " +
                            formatDuration(out.finishedAt - startedAt) + " =====\n");
        ::close(logFd);
    }

    // 4. Файл результата (атомарно — служба никогда не увидит его наполовину записанным)
    Json j = Json::object();
    j["kind"] = out.kind;
    j["code"] = out.code;
    j["message"] = out.message;
    j["startedAt"] = static_cast<long long>(startedAt);
    j["finishedAt"] = static_cast<long long>(out.finishedAt);
    try {
        writeFileAtomic(base + ".exit", j.dump() + "\n", 0640);
    } catch (...) {
        return kExitInternal;
    }
    return kExitOk;
}

}  // namespace tsch
