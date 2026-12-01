// tsch — планировщик задач с зависимостями.
// Один исполняемый файл работает в трёх режимах:
//   tsch <команда> ...        — консольный клиент (по умолчанию)
//   tsch daemon [--config F]  — служба (запускается systemd)
//   tsch __shim ...           — служебный процесс-надзиратель задачи
#include <iostream>
#include <string>

#include "client/cli.hpp"
#include "common/util.hpp"
#include "daemon/process_runner.hpp"

namespace tsch {
int runDaemon(const std::string& configPath);
}

int main(int argc, char** argv) {
    using namespace tsch;
    if (argc >= 2 && std::string(argv[1]) == "__shim") return runShim(argc - 2, argv + 2);

    if (argc >= 2 && std::string(argv[1]) == "daemon") {
        std::string config = "/etc/tsch/tsch.conf";
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--config" && i + 1 < argc) {
                config = argv[++i];
            } else {
                std::cerr << "использование: tsch daemon [--config <файл>]\n";
                return kExitUsage;
            }
        }
        try {
            return runDaemon(config);
        } catch (const AppError& e) {
            std::cerr << "tsch daemon: " << e.what() << "\n";
            return e.code();
        } catch (const std::exception& e) {
            std::cerr << "tsch daemon: внутренняя ошибка: " << e.what() << "\n";
            return kExitInternal;
        }
    }
    return runCli(argc, argv);
}
