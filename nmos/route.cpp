#include "route.hpp"

#include "files.hpp"
#include "json.hpp"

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

// The object in a state file; empty when there is no file, discarded when it cannot be used.
nlohmann::json read_state(const std::string& path)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        return nlohmann::json::object();
    }
    std::ifstream in(path);
    const auto doc = parse_json(std::string(std::istreambuf_iterator<char>(in), {}), false);
    return doc.is_object() ? doc : nlohmann::json(nlohmann::json::value_t::discarded);
}

} // namespace

void set_input_route(bool video, NmosInputRoute route)
{
    std::lock_guard lock(g_mu);
    (video ? g_video : g_audio) = std::move(route);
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

} // namespace avsync
