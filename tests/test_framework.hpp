// Минимальный фреймворк модульных тестов (без внешних зависимостей).
#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace testfw {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const std::string& name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

struct Failure {
    std::string msg;
};

}  // namespace testfw

#define TF_CONCAT2(a, b) a##b
#define TF_CONCAT(a, b) TF_CONCAT2(a, b)

#define TEST(name)                                                                       \
    static void TF_CONCAT(test_fn_, __LINE__)();                                         \
    static testfw::Registrar TF_CONCAT(test_reg_, __LINE__)(name, TF_CONCAT(test_fn_, __LINE__)); \
    static void TF_CONCAT(test_fn_, __LINE__)()

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            std::ostringstream os_;                                                          \
            os_ << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ") не выполнено";          \
            throw testfw::Failure{os_.str()};                                                \
        }                                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                                                  \
    do {                                                                                                \
        auto va_ = (a);                                                                                 \
        auto vb_ = (b);                                                                                 \
        if (!(va_ == vb_)) {                                                                            \
            std::ostringstream os_;                                                                     \
            os_ << __FILE__ << ":" << __LINE__ << ": CHECK_EQ(" #a ", " #b ") — " << va_ << " != " << vb_; \
            throw testfw::Failure{os_.str()};                                                           \
        }                                                                                               \
    } while (0)

#define CHECK_THROWS(expr, ExType)                                                                    \
    do {                                                                                              \
        bool thrown_ = false;                                                                         \
        try {                                                                                         \
            (void)(expr);                                                                             \
        } catch (const ExType&) {                                                                     \
            thrown_ = true;                                                                           \
        }                                                                                             \
        if (!thrown_) {                                                                               \
            std::ostringstream os_;                                                                   \
            os_ << __FILE__ << ":" << __LINE__ << ": ожидалось исключение " #ExType " в " #expr;       \
            throw testfw::Failure{os_.str()};                                                         \
        }                                                                                             \
    } while (0)
