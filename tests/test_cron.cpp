#include "core/cron.hpp"
#include "test_framework.hpp"

using namespace tsch;

namespace {

std::tm at(int year, int mon, int day, int hour, int min) {
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = mon - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_isdst = -1;
    std::time_t tt = std::mktime(&t);  // нормализует и вычисляет день недели
    std::tm out{};
    localtime_r(&tt, &out);
    return out;
}

}  // namespace

TEST("Cron: каждые 15 минут") {
    CronExpr c = CronExpr::parse("*/15 * * * *");
    CHECK(c.matches(at(2026, 11, 30, 10, 0)));
    CHECK(c.matches(at(2026, 11, 30, 10, 45)));
    CHECK(!c.matches(at(2026, 11, 30, 10, 7)));
}

TEST("Cron: рабочие дни в 9:30, имена дней") {
    CronExpr c = CronExpr::parse("30 9 * * mon-fri");
    CHECK(c.matches(at(2026, 11, 30, 9, 30)));   // 30.11.2026 — понедельник
    CHECK(!c.matches(at(2026, 12, 5, 9, 30)));   // суббота
    CHECK(!c.matches(at(2026, 11, 30, 9, 31)));
}

TEST("Cron: списки, диапазоны с шагом, месяцы по имени") {
    CronExpr c = CronExpr::parse("0 8-18/2 1,15 jan,jul *");
    CHECK(c.matches(at(2027, 1, 15, 10, 0)));
    CHECK(!c.matches(at(2027, 1, 15, 11, 0)));
    CHECK(!c.matches(at(2027, 2, 15, 10, 0)));
}

TEST("Cron: если заданы и день месяца, и день недели — достаточно любого") {
    CronExpr c = CronExpr::parse("0 0 13 * 5");
    CHECK(c.matches(at(2026, 12, 13, 0, 0)));  // 13-е число (воскресенье)
    CHECK(c.matches(at(2026, 12, 4, 0, 0)));   // пятница
    CHECK(!c.matches(at(2026, 12, 5, 0, 0)));
}

TEST("Cron: макросы и 7 = воскресенье") {
    CHECK(CronExpr::parse("@daily").matches(at(2026, 12, 1, 0, 0)));
    CHECK(CronExpr::parse("@hourly").matches(at(2026, 12, 1, 5, 0)));
    CHECK(CronExpr::parse("0 0 * * 7").matches(at(2026, 12, 6, 0, 0)));  // воскресенье
}

TEST("Cron: вычисление следующего срабатывания") {
    std::tm base = at(2026, 11, 30, 10, 7);
    std::time_t t = std::mktime(&base);
    std::time_t n = CronExpr::parse("*/15 * * * *").next(t);
    std::tm r{};
    localtime_r(&n, &r);
    CHECK_EQ(r.tm_hour, 10);
    CHECK_EQ(r.tm_min, 15);
    n = CronExpr::parse("0 3 1 1 *").next(t);
    localtime_r(&n, &r);
    CHECK_EQ(r.tm_year + 1900, 2027);
    CHECK_EQ(r.tm_mon, 0);
    CHECK_EQ(r.tm_hour, 3);
}

TEST("Cron: ошибки выражений") {
    CHECK_THROWS(CronExpr::parse("* * * *"), CronError);
    CHECK_THROWS(CronExpr::parse("60 * * * *"), CronError);
    CHECK_THROWS(CronExpr::parse("*/0 * * * *"), CronError);
    CHECK_THROWS(CronExpr::parse("5-1 * * * *"), CronError);
    CHECK_THROWS(CronExpr::parse("* * * foo *"), CronError);
    CHECK_THROWS(CronExpr::parse("@sometimes"), CronError);
}
