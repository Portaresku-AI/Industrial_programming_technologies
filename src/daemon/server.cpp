#include "server.hpp"

#include <cerrno>
#include <cstring>

#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "../common/log.hpp"
#include "../common/util.hpp"

namespace tsch {

namespace {

constexpr size_t kMaxRequest = 4 * 1024 * 1024;  // 4 МБ — с запасом для импорта конфигурации

sockaddr_un makeAddr(const std::string& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path) throw AppError(kExitUsage, "слишком длинный путь к сокету: " + path);
    std::strncpy(addr.sun_path, path.c_str(), sizeof addr.sun_path - 1);
    return addr;
}

void setTimeouts(int fd, int sec) {
    timeval tv{sec, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

bool readLine(int fd, std::string& out) {
    char buf[8192];
    while (out.size() < kMaxRequest) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return !out.empty() && out.back() == '\n';
        out.append(buf, static_cast<size_t>(n));
        if (out.back() == '\n') return true;
    }
    return false;
}

bool writeAll(int fd, const std::string& s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

Server::Server(std::string socketPath, RequestHandler& handler) : path_(std::move(socketPath)), handler_(handler) {
    sockaddr_un addr = makeAddr(path_);
    makeDirs(dirName(path_), 0750);

    // Если по пути уже есть сокет — проверяем, не работает ли другой экземпляр
    struct stat st{};
    if (::lstat(path_.c_str(), &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) throw AppError(kExitInternal, path_ + " существует и не является сокетом");
        int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        bool busy = probe >= 0 && ::connect(probe, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
        if (probe >= 0) ::close(probe);
        if (busy) throw AppError(kExitInternal, "служба уже запущена (сокет " + path_ + " занят)");
        ::unlink(path_.c_str());  // остался от аварийно завершённого процесса
    }

    listenFd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listenFd_ < 0) throw AppError(kExitInternal, std::string("socket(): ") + std::strerror(errno));
    mode_t old = ::umask(0117);  // сокет создаётся с правами 0660
    int rc = ::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    ::umask(old);
    if (rc != 0) throw AppError(kExitInternal, "bind(" + path_ + "): " + std::strerror(errno));
    ::chmod(path_.c_str(), 0660);  // подключаться могут владелец и группа службы
    if (::listen(listenFd_, 32) != 0) throw AppError(kExitInternal, std::string("listen(): ") + std::strerror(errno));
    logInfo("служба слушает " + path_);
}

Server::~Server() {
    if (listenFd_ >= 0) {
        ::close(listenFd_);
        ::unlink(path_.c_str());
    }
}

void Server::pollOnce(int timeoutMs) {
    // Обслуживаем до 16 ожидающих клиентов за один шаг цикла
    for (int i = 0; i < 16; ++i) {
        pollfd p{listenFd_, POLLIN, 0};
        int rc = ::poll(&p, 1, i == 0 ? timeoutMs : 0);
        if (rc <= 0 || !(p.revents & POLLIN)) return;
        int fd = ::accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) return;
        try {
            serveClient(fd);
        } catch (const std::exception& e) {
            logError(std::string("ошибка обработки запроса: ") + e.what());
        }
        ::close(fd);
    }
}

void Server::serveClient(int fd) {
    setTimeouts(fd, 5);
    // Учётные данные процесса на другом конце сокета сообщает ядро
    ucred cred{};
    socklen_t len = sizeof cred;
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return;
    Peer peer;
    peer.uid = cred.uid;
    peer.pid = cred.pid;
    const passwd* pw = ::getpwuid(cred.uid);
    peer.user = pw ? pw->pw_name : "uid" + std::to_string(cred.uid);

    std::string line;
    Json response;
    if (!readLine(fd, line)) {
        response = Json::object();
        response["ok"] = false;
        response["code"] = kExitUsage;
        response["error"] = "запрос не получен или слишком велик";
    } else {
        try {
            response = handler_.handle(Json::parse(line), peer);
        } catch (const JsonError& e) {
            response = Json::object();
            response["ok"] = false;
            response["code"] = kExitUsage;
            response["error"] = std::string("неверный запрос: ") + e.what();
        }
    }
    writeAll(fd, response.dump() + "\n");
}

Json sendRequest(const std::string& socketPath, const Json& request, int timeoutSec) {
    sockaddr_un addr = makeAddr(socketPath);
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) throw AppError(kExitInternal, std::string("socket(): ") + std::strerror(errno));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        int e = errno;
        ::close(fd);
        std::string hint;
        if (e == EACCES || e == EPERM)
            hint = "\nнет доступа к сокету: добавьте пользователя в группу tsch (sudo usermod -aG tsch $USER) "
                   "и перезайдите в систему";
        else
            hint = "\nпроверьте, что служба запущена: systemctl status tsch";
        throw AppError(kExitNoDaemon, "не удалось подключиться к службе (" + socketPath + "): " + std::strerror(e) + hint);
    }
    setTimeouts(fd, timeoutSec);
    if (!writeAll(fd, request.dump() + "\n")) {
        ::close(fd);
        throw AppError(kExitNoDaemon, "ошибка отправки запроса службе");
    }
    std::string line;
    bool ok = readLine(fd, line);
    ::close(fd);
    if (!ok) throw AppError(kExitNoDaemon, "служба не ответила на запрос");
    return Json::parse(line);
}

}  // namespace tsch
