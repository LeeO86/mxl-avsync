#include "route.hpp"

#include "files.hpp"
#include "json.hpp"
#include "uuid.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>

namespace avsync {
namespace {

std::mutex g_mu;
NmosInputRoute g_video;
NmosInputRoute g_audio;
std::array<bool, kSenderPorts.size()> g_senders{true, true, true};

bool uuid_or_empty(const std::string& text)
{
    return text.empty() || uuid_ok(text);
}

// The object in a state file; empty when there is no file, discarded when it cannot be used.
nlohmann::json read_state(const std::string& path)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        return nlohmann::json::object();
    }
    try {
        std::ifstream in(path);
        const auto doc = parse_json(std::string(std::istreambuf_iterator<char>(in), {}), false);
        if (doc.is_object()) {
            return doc;
        }
    } catch (const std::exception&) { // a read error, for example a directory
    }
    return nlohmann::json(nlohmann::json::value_t::discarded);
}

} // namespace

bool set_input_route(bool video, NmosInputRoute route)
{
    std::lock_guard lock(g_mu);
    NmosInputRoute& now = video ? g_video : g_audio;
    const bool changed = !(now == route);
    now = std::move(route);
    return changed;
}

NmosInputRoute get_input_route(bool video)
{
    std::lock_guard lock(g_mu);
    return video ? g_video : g_audio;
}

bool sender_enabled(SenderPort port)
{
    std::lock_guard lock(g_mu);
    return g_senders[static_cast<size_t>(port)];
}

bool set_sender_enabled(SenderPort port, bool enable)
{
    std::lock_guard lock(g_mu);
    bool& now = g_senders[static_cast<size_t>(port)];
    const bool changed = now != enable;
    now = enable;
    return changed;
}

bool load_senders(const std::string& state_dir)
{
    const auto doc = read_state(state_dir + "/senders.json");
    for (size_t i = 0; i < kSenderPorts.size(); ++i) {
        const auto it = doc.is_object() ? doc.find(kSenderPorts[i]) : doc.end();
        set_sender_enabled(static_cast<SenderPort>(i), it == doc.end() || !it->is_boolean() || it->get<bool>());
    }
    return !doc.is_discarded();
}

bool save_senders(const std::string& state_dir)
{
    nlohmann::json doc = nlohmann::json::object();
    for (size_t i = 0; i < kSenderPorts.size(); ++i) {
        doc[kSenderPorts[i]] = sender_enabled(static_cast<SenderPort>(i));
    }
    std::error_code ec;
    std::filesystem::create_directories(state_dir, ec);
    return replace_file(state_dir + "/senders.json", doc.dump() + "\n");
}

bool load_routes(const std::string& state_dir)
{
    const auto doc = read_state(state_dir + "/routes.json");
    // Without any known name it is the file of something else.
    bool ok = doc.is_object() && (doc.empty() || doc.contains("video") || doc.contains("audio"));
    for (const bool video : {true, false}) {
        NmosInputRoute route;
        const auto it = doc.is_object() ? doc.find(video ? "video" : "audio") : doc.end();
        if (it != doc.end()) {
            try {
                route.enable = it->at("enable").get<bool>();
                route.domain_id = lower_case(it->at("domain_id").get<std::string>());
                route.flow_id = lower_case(it->at("flow_id").get<std::string>());
                route.sender_id = lower_case(it->at("sender_id").get<std::string>());
                if (!uuid_or_empty(route.domain_id) || !uuid_or_empty(route.flow_id) || !uuid_or_empty(route.sender_id)) {
                    throw std::runtime_error("not a UUID");
                }
            } catch (const std::exception&) {
                route = {};
                ok = false;
            }
        }
        set_input_route(video, std::move(route));
    }
    return ok;
}

bool save_routes(const std::string& state_dir)
{
    nlohmann::json doc = nlohmann::json::object();
    for (const bool video : {true, false}) {
        const auto route = get_input_route(video);
        doc[video ? "video" : "audio"] = {{"enable", route.enable}, {"domain_id", route.domain_id}, {"flow_id", route.flow_id}, {"sender_id", route.sender_id}};
    }
    std::error_code ec;
    std::filesystem::create_directories(state_dir, ec);
    return replace_file(state_dir + "/routes.json", doc.dump() + "\n");
}

} // namespace avsync
