#include "http.hpp"

#include "uuid.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace avsync {
namespace {

std::string lower(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

std::string status_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 101: return "Switching Protocols";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}

// A client may take this long per read or send before its connection is dropped, so a client
// that connects and sends nothing, or reads its reply very slowly, cannot hold the server.
constexpr int kReadTimeoutSeconds = 3;
constexpr int kSendTimeoutSeconds = 2;
// Connections served at the same time (one thread each); more get 503 at once.
constexpr int kMaxConnections = 32;
constexpr int kRequestSeconds = 10; // after this, a body still on its way makes room when all places are taken

void set_timeout(int fd, int option, int seconds)
{
    timeval tv{};
    tv.tv_sec = seconds;
    setsockopt(fd, SOL_SOCKET, option, &tv, sizeof(tv));
}

// send() can take only part of the data (and stops at the send timeout): loop until all is sent.
bool send_all(int fd, const std::string& data)
{
    size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

} // namespace

std::map<std::string, std::string> query_map(const std::string& query)
{
    std::map<std::string, std::string> out;
    std::stringstream ss(query);
    std::string part;
    while (std::getline(ss, part, '&')) {
        const auto eq = part.find('=');
        if (eq == std::string::npos) {
            out[part] = "";
        } else {
            out[part.substr(0, eq)] = part.substr(eq + 1);
        }
    }
    return out;
}

void HttpServer::add(const std::string& method, const std::string& path, Handler handler)
{
    routes_.emplace_back(method, path, std::move(handler));
}

void HttpServer::stop()
{
    stop_ = true;
    if (listen_fd_ >= 0) {
        shutdown(listen_fd_, SHUT_RDWR);
        close(listen_fd_);
        listen_fd_ = -1;
    }
    {
        std::lock_guard lock(reading_mu_);
        for (const auto& connection : reading_) shutdown(connection.fd, SHUT_RDWR);
    }
    // Connection threads end within the read + send timeouts; wait for them (they use this object).
    for (int i = 0; i < 100 && active_.load() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void HttpServer::serve(int port)
{
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        throw std::runtime_error("socket");
    }
    int yes = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(listen_fd_);
        listen_fd_ = -1;
        throw std::runtime_error("port " + std::to_string(port) + " is not available");
    }
    if (listen(listen_fd_, 16) != 0) {
        close(listen_fd_);
        listen_fd_ = -1;
        throw std::runtime_error("listen");
    }
    // Each connection is served on its own thread: before, one connection at a time, so a client
    // that connected and sent nothing (or read slowly) froze every request, /livez included.
    while (!stop_) {
        const int fd = accept(listen_fd_, nullptr, nullptr);
        if (fd < 0) {
            if (!stop_) { // for example no free file descriptor: try again
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        set_timeout(fd, SO_RCVTIMEO, kReadTimeoutSeconds);
        set_timeout(fd, SO_SNDTIMEO, kSendTimeoutSeconds);
        bool full = active_.load() >= kMaxConnections;
        if (full) {
            // The oldest connection without a request makes room, or one that has been sending its body for
            // too long. One that is being answered never does.
            const auto late = std::chrono::steady_clock::now() - std::chrono::seconds(kRequestSeconds);
            std::lock_guard lock(reading_mu_);
            const auto oldest = std::find_if(reading_.begin(), reading_.end(), [&](const Reading& c) { return !c.head || c.since < late; });
            if (oldest != reading_.end() && active_.load() < 2 * kMaxConnections) {
                shutdown(oldest->fd, SHUT_RDWR); // its thread closes it
                reading_.erase(oldest);
                full = false;
            }
        }
        if (full) {
            send_all(fd, "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            close(fd);
            continue;
        }
        ++active_;
        {
            std::lock_guard lock(reading_mu_);
            reading_.push_back({fd, std::chrono::steady_clock::now(), false});
        }
        std::thread([this, fd] {
            handle(fd);
            --active_;
        }).detach();
    }
}

void HttpServer::handle(int fd)
{
    std::string data;
    char buf[4096];
    while (data.find("\r\n\r\n") == std::string::npos) {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        data.append(buf, buf + n);
        if (data.size() > 2 * 1024 * 1024) {
            break;
        }
    }
    const auto reading_done = [&] {
        std::lock_guard lock(reading_mu_);
        std::erase_if(reading_, [&](const Reading& c) { return c.fd == fd; });
    };
    const auto head_end = data.find("\r\n\r\n");
    if (head_end == std::string::npos) {
        reading_done();
        close(fd); // no complete request within the read timeout
        return;
    }
    {
        std::lock_guard lock(reading_mu_);
        for (auto& connection : reading_) connection.head |= connection.fd == fd;
    }
    HttpRequest request;
    request.fd = fd;
    std::string head = head_end == std::string::npos ? data : data.substr(0, head_end);
    std::string body = head_end == std::string::npos ? "" : data.substr(head_end + 4);
    std::stringstream hs(head);
    std::string start;
    std::getline(hs, start);
    if (!start.empty() && start.back() == '\r') {
        start.pop_back();
    }
    std::stringstream ss(start);
    std::string target;
    ss >> request.method >> target;
    const auto q = target.find('?');
    request.path = q == std::string::npos ? target : target.substr(0, q);
    request.query = q == std::string::npos ? "" : target.substr(q + 1);
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto colon = line.find(':');
        if (colon != std::string::npos) {
            request.headers[lower(line.substr(0, colon))] = line.substr(colon + 1 + (line.size() > colon + 1 && line[colon + 1] == ' ' ? 1 : 0));
        }
    }
    int length = 0;
    if (auto it = request.headers.find("content-length"); it != request.headers.end()) {
        length = std::atoi(it->second.c_str());
    }
    if (length > 8 * 1024 * 1024) {
        reading_done();
        const char* too_large = "HTTP/1.1 413 Payload Too Large\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(fd, too_large);
        close(fd);
        return;
    }
    while (static_cast<int>(body.size()) < length) {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        body.append(buf, buf + n);
    }
    reading_done();
    request.body = body.substr(0, static_cast<size_t>(std::max(0, length)));
    const bool upgrade = request.headers.count("upgrade") && lower(request.headers["upgrade"]) == "websocket";
    HttpResponse response{404, "application/json", "{\"error\":\"not found\"}", {}};
    bool matched = false;
    for (const auto& [method, path, handler] : routes_) {
        if (method == request.method && (path == request.path || (!path.empty() && path.back() == '*' && request.path.rfind(path.substr(0, path.size() - 1), 0) == 0))) {
            // A request must never end the process: what a handler does not catch is answered here.
            std::string error;
            try {
                std::lock_guard lock(handler_mu_); // only the handler; reading and sending run unlocked
                response = handler(request);
            } catch (const nlohmann::json::exception& ex) {
                response.status = 400; // broken JSON, or a value of the wrong type
                error = ex.what();
            } catch (const std::exception& ex) {
                response.status = 500;
                error = ex.what();
            }
            if (!error.empty()) {
                response.body = nlohmann::json{{"error", error}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                std::cerr << nlohmann::json{{"level", "warn"}, {"event", "request_failed"}, {"method", method}, {"path", path},
                    {"status", response.status}, {"reason", error}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
            }
            matched = true;
            break;
        }
    }
    if (upgrade && matched && response.status == 101) {
        const std::string key = request.headers.count("sec-websocket-key") ? request.headers["sec-websocket-key"] : "";
        std::ostringstream out;
        out << "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
            << websocket_accept(key) << "\r\n\r\n";
        send_all(fd, out.str());
        // One text frame with the current body, then close. Live pushes are the REST document.
        const std::string payload = response.body;
        std::string frame;
        frame.push_back(static_cast<char>(0x81));
        if (payload.size() < 126) {
            frame.push_back(static_cast<char>(payload.size()));
        } else if (payload.size() <= 0xFFFF) {
            frame.push_back(126);
            frame.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
            frame.push_back(static_cast<char>(payload.size() & 0xFF));
        } else {
            frame.push_back(127); // 64-bit length; before, a payload over 64 KB went out broken
            for (int shift = 56; shift >= 0; shift -= 8) {
                frame.push_back(static_cast<char>((static_cast<uint64_t>(payload.size()) >> shift) & 0xFF));
            }
        }
        frame += payload;
        send_all(fd, frame);
        close(fd);
        return;
    }
    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << ' ' << status_text(response.status) << "\r\n";
    out << "Content-Type: " << response.content_type << "\r\n";
    out << "Content-Length: " << response.body.size() << "\r\n";
    out << "Connection: close\r\n";
    for (const auto& [name, value] : response.headers) {
        out << name << ": " << value << "\r\n";
    }
    out << "\r\n" << response.body;
    send_all(fd, out.str());
    close(fd);
}

} // namespace avsync
