#pragma once

#include <array>
#include <string>

namespace avsync {

struct NmosInputRoute {
    bool enable = false;
    std::string domain_id;
    std::string flow_id;
    std::string sender_id;
};

inline bool operator==(const NmosInputRoute& a, const NmosInputRoute& b)
{
    return a.enable == b.enable && a.domain_id == b.domain_id && a.flow_id == b.flow_id && a.sender_id == b.sender_id;
}

// True when this is a change.
bool set_input_route(bool video, NmosInputRoute route);
NmosInputRoute get_input_route(bool video);

// IS-05 master_enable of the senders. All are on until a controller switches one off.
enum class SenderPort { video, audio, result };
constexpr std::array<const char*, 3> kSenderPorts{"video", "audio", "result"};

bool sender_enabled(SenderPort port);
// True when this is a change.
bool set_sender_enabled(SenderPort port, bool enable);

// senders.json in the state directory. load: false when there is a file that cannot be used (then all are on).
bool load_senders(const std::string& state_dir);
bool save_senders(const std::string& state_dir);

// routes.json, the connections of the receivers. load: false when there is a file that cannot be used (then a
// receiver without a usable connection is off).
bool load_routes(const std::string& state_dir);
bool save_routes(const std::string& state_dir);

} // namespace avsync
