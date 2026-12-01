#include "log.hpp"

#include <cstdio>
#include <fstream>

#include "util.hpp"

namespace tsch {

namespace {

std::ofstream& logFile() {
    static std::ofstream f;
    return f;
}

void write(const char* level, const std::string& msg) {
    std::string line = formatTime(nowSec()) + " [" + level + "] " + msg + "\n";
    std::fputs(line.c_str(), stderr);
    std::fflush(stderr);
    auto& f = logFile();
    if (f.is_open()) {
        f << line;
        f.flush();
    }
}

}  // namespace

void logSetFile(const std::string& path) {
    if (path.empty()) return;
    logFile().open(path, std::ios::app);
    if (!logFile()) std::fprintf(stderr, "не удалось открыть файл журнала %s\n", path.c_str());
}

void logInfo(const std::string& msg) { write("INFO", msg); }
void logWarn(const std::string& msg) { write("WARN", msg); }
void logError(const std::string& msg) { write("ERROR", msg); }

}  // namespace tsch
