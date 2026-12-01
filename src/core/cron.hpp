// Разбор и вычисление cron-выражений (формат crontab(5), 5 полей).
//   ┌──── минута (0-59)
//   │ ┌── час (0-23)
//   │ │ ┌ день месяца (1-31)
//   │ │ │ ┌ месяц (1-12 или jan-dec)
//   │ │ │ │ ┌ день недели (0-7 или sun-sat; 0 и 7 — воскресенье)
//   * * * * *
// Поддерживаются: *, списки (1,5,9), диапазоны (1-5), шаги (*/15, 10-50/10)
// и макросы @hourly, @daily, @weekly, @monthly, @yearly.
#pragma once

#include <bitset>
#include <ctime>
#include <stdexcept>
#include <string>

namespace tsch {

class CronError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class CronExpr {
public:
    static CronExpr parse(const std::string& expr);  // бросает CronError

    bool matches(const std::tm& t) const;             // совпадение с минутой времени t
    bool matches(std::time_t t) const;                // в локальном часовом поясе
    // Ближайший момент (начало минуты) строго после after; 0 — если не найден за 4 года
    std::time_t next(std::time_t after) const;
    const std::string& text() const { return text_; }

private:
    std::string text_;
    std::bitset<60> minute_;
    std::bitset<24> hour_;
    std::bitset<32> dom_;
    std::bitset<13> month_;
    std::bitset<8> dow_;
    bool domAny_ = true;
    bool dowAny_ = true;
};

}  // namespace tsch
