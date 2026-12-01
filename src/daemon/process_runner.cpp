#include "process_runner.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../common/json.hpp"
#include "../common/util.hpp"

namespace tsch {

std::string TaskOutcome::describe() const {
    if (kind == "exit") return code == 0 ? "успешно (код 0)" : "код выхода " + std::to_string(code);
    if (kind == "signal") return "завершено сигналом " + std::to_string(code) + " (" + strsignal(code) + ")";
    if (kind == "timeout") return "превышено время выполнения, процесс остановлен";
    if (kind == "cancelled") return "остановлено по запросу отмены";
    if (kind == "exec_error") return "не удалось запустить программу: " + message;
    if (kind == "lost") return message.empty() ? "процесс потерян" : message;
    return kind;
}

ProcessRunner::ProcessRunner(std::string runsDir, std::string defaultWorkdir, int killGraceSec)
    : runsDir_(std::move(runsDir)), defaultWorkdir_(std::move(defaultWorkdir)), killGraceSec_(killGraceSec),
      selfExe_(selfExe()) {}

std::string ProcessRunner::selfExe() {
    char buf[4096];
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return "/usr/local/bin/tsch";
    buf[n] = '\0';
    std::string p(buf);
    const std::string deleted = " (deleted)";  // бинарник заменён при обновлении
    if (p.size() > deleted.size() && p.compare(p.size() - deleted.size(), deleted.size(), deleted) == 0)
        p.resize(p.size() - deleted.size());
    return p;
}

std::string ProcessRunner::runDir(long long runId) const { return runsDir_ + "/" + std::to_string(runId); }

std::string ProcessRunner::logPath(long long runId, const std::string& taskId) const {
    return runDir(runId) + "/" + taskId + ".log";
}

ProcessId ProcessRunner::spawn(long long runId, const Task& task, int attempt) {
    std::string dir = runDir(runId);
    makeDirs(dir, 0750);
    std::string workdir = task.workdir.empty() ? defaultWorkdir_ : task.workdir;

    std::vector<std::string> args = {selfExe_,  "__shim",    "--dir",     dir,
                                     "--run",   std::to_string(runId),   "--task",    task.id,
                                     "--attempt", std::to_string(attempt), "--timeout", std::to_string(task.timeoutSec),
                                     "--grace", std::to_string(killGraceSec_), "--workdir", workdir,
                                     "--",      task.executable};
    args.insert(args.end(), task.args.begin(), task.args.end());
    // Массив argv готовим до fork(): после fork в дочернем процессе — только системные вызовы
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(&a[0]);
    argv.push_back(nullptr);
    long maxFd = ::sysconf(_SC_OPEN_MAX);
    if (maxFd < 0 || maxFd > 65536) maxFd = 65536;

    pid_t pid = ::fork();
    if (pid < 0) throw AppError(kExitInternal, std::string("fork() не удался: ") + std::strerror(errno));
    if (pid == 0) {
        ::setsid();  // отдельная сессия: shim не получит сигналы, адресованные службе
        sigset_t none;
        sigemptyset(&none);
        ::sigprocmask(SIG_SETMASK, &none, nullptr);
        for (int s : {SIGTERM, SIGINT, SIGHUP, SIGPIPE, SIGCHLD}) ::signal(s, SIG_DFL);
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, 0);
            ::dup2(devnull, 1);
            ::dup2(devnull, 2);
        }
        for (long fd = 3; fd < maxFd; ++fd) ::close(static_cast<int>(fd));
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ProcessId p;
    p.pid = pid;
    p.startTime = processStartTime(pid);
    return p;
}

std::optional<TaskOutcome> ProcessRunner::readOutcome(long long runId, const std::string& taskId, int attempt) const {
    std::string path = runDir(runId) + "/" + taskId + "." + std::to_string(attempt) + ".exit";
    if (!fileExists(path)) return std::nullopt;
    try {
        Json j = Json::parse(readFile(path));
        TaskOutcome o;
        o.kind = j.getString("kind", "lost");
        o.code = static_cast<int>(j.getInt("code", 0));
        o.message = j.getString("message");
        o.finishedAt = j.getInt("finishedAt", nowMs());
        return o;
    } catch (const std::exception& e) {
        TaskOutcome o;
        o.kind = "lost";
        o.message = std::string("повреждён файл результата: ") + e.what();
        o.finishedAt = nowMs();
        return o;
    }
}

std::optional<ProcessId> ProcessRunner::readPidFile(long long runId, const std::string& taskId, int attempt) const {
    std::string path = runDir(runId) + "/" + taskId + "." + std::to_string(attempt) + ".pid";
    std::ifstream in(path);
    ProcessId p;
    if (in >> p.pid >> p.startTime) return p;
    return std::nullopt;
}

void ProcessRunner::requestStop(const ProcessId& p) const {
    if (isAlive(p)) ::kill(p.pid, SIGTERM);
}

void ProcessRunner::reapChildren() const {
    while (::waitpid(-1, nullptr, WNOHANG) > 0) {
    }
}

void ProcessRunner::removeRunDir(long long runId) const {
    std::string dir = runDir(runId);
    DIR* d = ::opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = ::readdir(d)) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        ::unlink((dir + "/" + name).c_str());
    }
    ::closedir(d);
    ::rmdir(dir.c_str());
}

long long ProcessRunner::processStartTime(int pid) {
    if (pid <= 0) return -1;
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    if (!in) return -1;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Формат: pid (comm) state ppid ... ; comm может содержать пробелы и скобки,
    // поэтому ищем последнюю ')'
    size_t rp = content.rfind(')');
    if (rp == std::string::npos) return -1;
    std::istringstream ss(content.substr(rp + 2));
    std::vector<std::string> f;
    std::string tok;
    while (ss >> tok) f.push_back(tok);
    // f[0] — поле 3 (state), значит поле 22 (starttime) — это f[19]
    if (f.size() < 20) return -1;
    if (f[0] == "Z" || f[0] == "X") return -1;  // зомби — фактически завершён
    long long st;
    return parseInt(f[19], st) ? st : -1;
}

bool ProcessRunner::isAlive(const ProcessId& p) {
    if (p.pid <= 0) return false;
    long long st = processStartTime(p.pid);
    return st >= 0 && st == p.startTime;
}

}  // namespace tsch
