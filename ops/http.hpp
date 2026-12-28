#pragma once

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <map>
#include <string>
#include <vector>

namespace avsync {

struct HttpRequest {
    std::string method;
    std::string path;
    std::string query;
    std::map<std::string, std::string> headers;
    std::string body;
    int fd = -1;
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json";
    std::string body;
    std::map<std::string, std::string> headers;
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    void add(const std::string& method, const std::string& path, Handler handler);
    // Binds or throws std::runtime_error. Serves until stop().
    void serve(int port);
    void stop();

private:
    // One connection: read the request, run the handler, send the reply (own thread).
    void handle(int fd);

    std::vector<std::tuple<std::string, std::string, Handler>> routes_;
    int listen_fd_ = -1;
    std::atomic<bool> stop_{false};
    std::atomic<int> active_{0}; // connections being served right now
    struct Reading {
        int fd;
        std::chrono::steady_clock::time_point since;
        bool head; // the request head is complete, the body is not
    };
    std::mutex reading_mu_;
    std::deque<Reading> reading_; // connections without a complete request yet, oldest first
    std::mutex handler_mu_;      // handlers run one at a time, as before
};

std::map<std::string, std::string> query_map(const std::string& query);

} // namespace avsync
