#include "daemon_config.hpp"

#include <cstdlib>
#include <fstream>

#include "util.hpp"

namespace tsch {

namespace {

int toIntSetting(const std::string& key, const std::string& value, int lo, int hi) {
    long long v;
    if (!parseInt(value, v) || v < lo || v > hi)
        throw AppError(kExitUsage, "параметр " + key + ": ожидается целое " + std::to_string(lo) + ".." +
                                       std::to_string(hi) + ", получено \"" + value + "\"");
    return static_cast<int>(v);
}

}  // namespace

DaemonConfig DaemonConfig::load(const std::string& path) {
    DaemonConfig cfg;
    std::ifstream in(path);
    if (!in) throw AppError(kExitUsage, "не удалось открыть файл настроек " + path);
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            throw AppError(kExitUsage, path + ":" + std::to_string(lineNo) + ": ожидается \"ключ = значение\"");
        std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (key == "socket") cfg.socketPath = value;
        else if (key == "database") cfg.databasePath = value;
        else if (key == "runs_dir") cfg.runsDir = value;
        else if (key == "default_workdir") cfg.defaultWorkdir = value;
        else if (key == "log_file") cfg.logFile = value;
        else if (key == "max_parallel") cfg.maxParallel = toIntSetting(key, value, 1, 64);
        else if (key == "tick_ms") cfg.tickMs = toIntSetting(key, value, 50, 5000);
        else if (key == "history_limit") cfg.historyLimit = toIntSetting(key, value, 10, 100000);
        else if (key == "kill_grace_sec") cfg.killGraceSec = toIntSetting(key, value, 1, 600);
        else throw AppError(kExitUsage, path + ":" + std::to_string(lineNo) + ": неизвестный параметр \"" + key + "\"");
    }
    for (const std::string* p : {&cfg.socketPath, &cfg.databasePath, &cfg.runsDir, &cfg.defaultWorkdir})
        if (p->empty() || (*p)[0] != '/') throw AppError(kExitUsage, "в " + path + " пути должны быть абсолютными");
    return cfg;
}

std::string resolveClientSocket(const std::string& cliOption) {
    if (!cliOption.empty()) return cliOption;
    if (const char* env = std::getenv("TSCH_SOCKET"))
        if (*env) return env;
    return DaemonConfig{}.socketPath;
}

}  // namespace tsch
