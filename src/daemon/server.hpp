// Сервер на Unix-сокете. Протокол: клиент отправляет одну строку JSON,
// получает одну строку JSON в ответ, соединение закрывается.
// Личность клиента берётся из ядра ОС (SO_PEERCRED).
#pragma once

#include <string>

#include "request_handler.hpp"

namespace tsch {

class Server {
public:
    Server(std::string socketPath, RequestHandler& handler);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Ждёт подключения не дольше timeoutMs и обслуживает его
    void pollOnce(int timeoutMs);

private:
    void serveClient(int fd);

    std::string path_;
    RequestHandler& handler_;
    int listenFd_ = -1;
};

// Клиентская сторона протокола: отправить запрос и получить ответ.
// Бросает AppError(kExitNoDaemon), если служба недоступна.
Json sendRequest(const std::string& socketPath, const Json& request, int timeoutSec = 30);

}  // namespace tsch
