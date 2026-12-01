// Вспомогательные функции: время, строки, файлы.
#pragma once

#include <cstdint>
#include <ctime>
#include <stdexcept>
#include <string>
#include <vector>

namespace tsch {

constexpr const char* kVersion = "1.0.0";

// Коды завершения консольного клиента (продолжение нумерации из SRS v1.1)
enum ExitCode : int {
    kExitOk = 0,           // успех
    kExitTasksFailed = 1,  // запуск завершился с Failed/Skipped/Cancelled
    kExitUsage = 2,        // ошибка аргументов, конфигурации или недопустимая операция
    kExitInternal = 3,     // внутренняя ошибка, ошибка ввода-вывода
    kExitDenied = 4,       // недостаточно прав (роль)
    kExitNoDaemon = 5      // служба недоступна
};

// Ошибка, которую нужно показать пользователю с конкретным кодом завершения.
class AppError : public std::runtime_error {
public:
    AppError(int code, const std::string& msg) : std::runtime_error(msg), code_(code) {}
    int code() const { return code_; }

private:
    int code_;
};

// --- Время ---
int64_t nowMs();
std::time_t nowSec();
std::string formatTime(std::time_t t);           // "2026-11-30 14:05:01" (локальное время)
std::string formatDuration(int64_t ms);          // "1.2 с", "3 мин 05 с"

// --- Строки ---
std::string trim(const std::string& s);
std::vector<std::string> split(const std::string& s, char sep);
std::string join(const std::vector<std::string>& parts, const std::string& sep);
bool startsWith(const std::string& s, const std::string& prefix);
std::string toLower(std::string s);
size_t displayWidth(const std::string& utf8);    // количество символов UTF-8
std::string padRight(const std::string& s, size_t width);
std::string quoteArg(const std::string& s);      // для отображения аргументов в кавычках
bool parseInt(const std::string& s, long long& out);

// Допустимый идентификатор задачи / расписания / пользователя: [A-Za-z0-9_.-], 1..64 символа
bool isValidId(const std::string& id);

// --- Файлы ---
bool fileExists(const std::string& path);
std::string readFile(const std::string& path);                       // бросает AppError
std::string readFileTail(const std::string& path, size_t maxBytes);  // последние maxBytes байт
// Атомарная запись: временный файл в том же каталоге + fsync + rename
void writeFileAtomic(const std::string& path, const std::string& content, unsigned mode = 0644);
void makeDirs(const std::string& path, unsigned mode = 0750);
std::string dirName(const std::string& path);

}  // namespace tsch
