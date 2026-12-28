#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "http.hpp"
#include "json.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int free_port()
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(addr);
    bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &size);
    close(fd);
    return ntohs(addr.sin_port);
}

std::string request(int port, const std::string& text)
{
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    for (int attempt = 0; attempt < 100; ++attempt) {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            send(fd, text.data(), text.size(), MSG_NOSIGNAL);
            std::string reply;
            char buffer[1024];
            for (ssize_t n; (n = recv(fd, buffer, sizeof(buffer), 0)) > 0;) reply.append(buffer, static_cast<size_t>(n));
            close(fd);
            return reply;
        }
        close(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return {};
}

std::string put(int port, const std::string& path, const std::string& body)
{
    return request(port, "PUT " + path + " HTTP/1.1\r\nHost: x\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
}

} // namespace

TEST_CASE("an exception in a handler is answered and the server goes on")
{
    avsync::HttpServer server;
    server.add("PUT", "/json", [](const avsync::HttpRequest& r) {
        return avsync::HttpResponse{200, "text/plain", std::to_string(avsync::parse_json(r.body).at("a").get<int>()), {}};
    });
    server.add("PUT", "/throws", [](const avsync::HttpRequest&) -> avsync::HttpResponse { throw std::runtime_error("handler failed"); });
    const int port = free_port();
    std::thread thread([&] { server.serve(port); });
    CHECK(put(port, "/json", R"({"a":7})").find("HTTP/1.1 200") == 0);
    for (const char* body : {"{", "", "[1]", R"({"b":1})", R"({"a":"x"})", "\xff\xfe"}) {
        CAPTURE(body);
        CHECK(put(port, "/json", body).find("HTTP/1.1 400") == 0);
    }
    const std::string failed = put(port, "/throws", "");
    CHECK(failed.find("HTTP/1.1 500") == 0);
    CHECK(failed.find("handler failed") != std::string::npos);
    CHECK(request(port, "PUT /json HTTP/1.1\r\nContent-Length: abc\r\n\r\n{}").find("HTTP/1.1 400") == 0);
    CHECK(put(port, "/json", R"({"a":7})").find("HTTP/1.1 200") == 0);
    server.stop();
    thread.join();
}

TEST_CASE("connections that send nothing do not take the server away")
{
    avsync::HttpServer server;
    server.add("GET", "/livez", [](const avsync::HttpRequest&) { return avsync::HttpResponse{200, "text/plain", "ok", {}}; });
    const int port = free_port();
    std::thread thread([&] { server.serve(port); });
    const std::string get = "GET /livez HTTP/1.1\r\nHost: x\r\n\r\n";
    CHECK(request(port, get).find("HTTP/1.1 200") == 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    std::vector<int> idle;
    for (int i = 0; i < 200; ++i) {
        idle.push_back(socket(AF_INET, SOCK_STREAM, 0));
        CHECK(connect(idle.back(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (i % 20 == 19) {
            CHECK(request(port, get).find("HTTP/1.1 200") == 0);
        }
    }
    for (const int fd : idle) close(fd);
    server.stop();
    thread.join();
}

TEST_CASE("very deep JSON is refused before the parse")
{
    auto nested = [](size_t depth) { return R"({"a":)" + std::string(depth - 1, '[') + std::string(depth - 1, ']') + "}"; };
    CHECK_NOTHROW(avsync::parse_json(nested(64)));
    CHECK_THROWS_AS(avsync::parse_json(nested(65)), nlohmann::json::exception);
    CHECK_THROWS_AS(avsync::parse_json(nested(100000)), nlohmann::json::exception);
    CHECK_THROWS_AS(avsync::parse_json(std::string(100000, '[')), nlohmann::json::exception);
    CHECK(avsync::parse_json(nested(65), false).is_discarded());
    CHECK(avsync::parse_json("[\"" + std::string(100, '[') + "\\\"" + std::string(100, '{') + "\"]").size() == 1);
    std::string flat = "[0";
    for (int i = 0; i < 1000; ++i) flat += ",[]";
    CHECK(avsync::parse_json(flat + "]").size() == 1001);
}
