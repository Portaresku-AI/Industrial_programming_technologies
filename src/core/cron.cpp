#include "cron.hpp"

#include <sstream>
#include <vector>

#include "../common/util.hpp"

namespace tsch {

namespace {

const char* kMonthNames[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
const char* kDowNames[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};

int parseValue(const std::string& s, int lo, int hi, const char* const* names, int nameBase, const std::string& field) {
    if (names) {
        std::string l = toLower(s);
        int count = nameBase == 1 ? 12 : 7;  // месяцы или дни недели
        for (int i = 0; i < count; ++i)
            if (l == names[i]) return i + nameBase;
    }
    long long v;
    if (!parseInt(s, v)) throw CronError("поле \"" + field + "\": неверное значение \"" + s + "\"");
    if (v < lo || v > hi)
        throw CronError("поле \"" + field + "\": значение " + s + " вне диапазона " + std::to_string(lo) + "-" +
                        std::to_string(hi));
    return static_cast<int>(v);
}

// Разбор одного поля в битовую маску. Возвращает true, если поле — «*».
template <size_t N>
bool parseField(const std::string& text, int lo, int hi, std::bitset<N>& bits, const char* const* names,
                int nameBase, const std::string& field) {
    if (text.empty()) throw CronError("пустое поле \"" + field + "\"");
    bool any = text == "*" || text == "?";
    for (const std::string& part : split(text, ',')) {
        if (part.empty()) throw CronError("поле \"" + field + "\": пустой элемент списка");
        std::string range = part;
        int step = 1;
        size_t slash = part.find('/');
        if (slash != std::string::npos) {
            range = part.substr(0, slash);
            long long st;
            if (!parseInt(part.substr(slash + 1), st) || st <= 0 || st > hi)
                throw CronError("поле \"" + field + "\": неверный шаг в \"" + part + "\"");
            step = static_cast<int>(st);
        }
        int from, to;
        if (range == "*" || range == "?") {
            from = lo;
            to = hi;
        } else {
            size_t dash = range.find('-');
            if (dash != std::string::npos) {
                from = parseValue(range.substr(0, dash), lo, hi, names, nameBase, field);
                to = parseValue(range.substr(dash + 1), lo, hi, names, nameBase, field);
                if (from > to) throw CronError("поле \"" + field + "\": начало диапазона больше конца в \"" + part + "\"");
            } else {
                from = parseValue(range, lo, hi, names, nameBase, field);
                to = slash != std::string::npos ? hi : from;  // "5/10" = с 5 до конца с шагом 10
            }
        }
        for (int v = from; v <= to; v += step) bits.set(static_cast<size_t>(v));
    }
    return any;
}

}  // namespace

CronExpr CronExpr::parse(const std::string& exprIn) {
    std::string expr = trim(exprIn);
    CronExpr c;
    c.text_ = expr;
    if (expr == "@hourly") expr = "0 * * * *";
    else if (expr == "@daily" || expr == "@midnight") expr = "0 0 * * *";
    else if (expr == "@weekly") expr = "0 0 * * 0";
    else if (expr == "@monthly") expr = "0 0 1 * *";
    else if (expr == "@yearly" || expr == "@annually") expr = "0 0 1 1 *";
    else if (!expr.empty() && expr[0] == '@') throw CronError("неизвестный макрос " + expr);

    std::istringstream ss(expr);
    std::vector<std::string> f;
    std::string tok;
    while (ss >> tok) f.push_back(tok);
    if (f.size() != 5)
        throw CronError("cron-выражение должно содержать 5 полей (минута час день месяц день_недели), получено " +
                        std::to_string(f.size()));

    parseField(f[0], 0, 59, c.minute_, nullptr, 0, "минута");
    parseField(f[1], 0, 23, c.hour_, nullptr, 0, "час");
    c.domAny_ = parseField(f[2], 1, 31, c.dom_, nullptr, 0, "день месяца");
    parseField(f[3], 1, 12, c.month_, kMonthNames, 1, "месяц");
    c.dowAny_ = parseField(f[4], 0, 7, c.dow_, kDowNames, 0, "день недели");
    if (c.dow_.test(7)) c.dow_.set(0);  // 7 — тоже воскресенье
    return c;
}

bool CronExpr::matches(const std::tm& t) const {
    if (!minute_.test(static_cast<size_t>(t.tm_min))) return false;
    if (!hour_.test(static_cast<size_t>(t.tm_hour))) return false;
    if (!month_.test(static_cast<size_t>(t.tm_mon + 1))) return false;
    bool domOk = dom_.test(static_cast<size_t>(t.tm_mday));
    bool dowOk = dow_.test(static_cast<size_t>(t.tm_wday));
    // Правило cron: если ограничены оба поля дня — достаточно совпадения любого
    if (!domAny_ && !dowAny_) return domOk || dowOk;
    return domOk && dowOk;
}

bool CronExpr::matches(std::time_t t) const {
    std::tm tm{};
    localtime_r(&t, &tm);
    return matches(tm);
}

std::time_t CronExpr::next(std::time_t after) const {
    std::time_t t = after - (after % 60) + 60;  // начало следующей минуты
    // Простой перебор по минутам; не более 4 лет — достаточно для любых выражений
    const std::time_t limit = after + 4LL * 366 * 24 * 3600;
    while (t <= limit) {
        std::tm tm{};
        localtime_r(&t, &tm);
        if (!month_.test(static_cast<size_t>(tm.tm_mon + 1))) {
            t += 3600 - tm.tm_min * 60;  // пропускаем час целиком (ускорение)
            continue;
        }
        if (matches(tm)) return t;
        t += 60;
    }
    return 0;
}

}  // namespace tsch
