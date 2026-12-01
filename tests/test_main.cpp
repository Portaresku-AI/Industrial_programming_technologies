#include "test_framework.hpp"

int main() {
    int failed = 0;
    for (const auto& t : testfw::registry()) {
        try {
            t.fn();
            std::cout << "[ OK ] " << t.name << "\n";
        } catch (const testfw::Failure& f) {
            ++failed;
            std::cout << "[FAIL] " << t.name << "\n       " << f.msg << "\n";
        } catch (const std::exception& e) {
            ++failed;
            std::cout << "[FAIL] " << t.name << "\n       необработанное исключение: " << e.what() << "\n";
        }
    }
    std::cout << "\nВсего тестов: " << testfw::registry().size() << ", провалено: " << failed << "\n";
    return failed ? 1 : 0;
}
