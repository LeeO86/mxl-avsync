#include "node.hpp"

#include "avsync/avsync.hpp"
#include "ids.hpp"
#include "route.hpp"
#include "uuid.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

#if defined(AVSYNC_WITH_NMOS)
#include "cpprest/host_utils.h"
#include "cpprest/http_client.h"
#include "nmos/channels.h"
#include "nmos/clock_name.h"
#include "nmos/colorspace.h"
#include "nmos/connection_resources.h"
#include "nmos/format.h"
#include "nmos/group_hint.h"
#include "nmos/interlace_mode.h"
#include "nmos/log_gate.h"
#include "nmos/model.h"
#include "nmos/mxl.h"
#include "nmos/node_interfaces.h"
#include "nmos/node_resource.h"
#include "nmos/node_resources.h"
#include "nmos/node_server.h"
#include "nmos/resources.h"
#include "nmos/server.h"
#include "nmos/settings.h"
#include "nmos/transfer_characteristic.h"
#include "nmos/transport.h"
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sdp/json.h"
#endif

namespace avsync {
namespace {

#if defined(AVSYNC_WITH_NMOS)
utility::string_t us(const std::string& text)
{
    return utility::conversions::to_string_t(text);
}

std::string su(const utility::string_t& text)
{
    return utility::conversions::to_utf8string(text);
}

void tag_group(nmos::resource& resource, const std::string& group, const std::string& role)
{
    if (!resource.data.has_field(U("tags"))) {
        resource.data[U("tags")] = web::json::value::object();
    }
    web::json::push_back(resource.data[U("tags")][U("urn:x-nmos:tag:grouphint/v1.0")], nmos::make_group_hint({us(group), us(role)}));
}

// NMOS_TAGS of the platform. Called first, so the tags of the function itself stay as they are.
void tag_platform(nmos::resource& resource, const nlohmann::json& tags)
{
    if (!resource.data.has_field(U("tags"))) {
        resource.data[U("tags")] = web::json::value::object();
    }
    for (auto it = tags.begin(); it != tags.end(); ++it) {
        resource.data[U("tags")][us(it.key())] = web::json::value::parse(us(it->dump()));
    }
}

void tag_test(nmos::resource& resource)
{
    if (!resource.data.has_field(U("tags"))) {
        resource.data[U("tags")] = web::json::value::object();
    }
    resource.data[U("tags")][U("urn:x-mxl:tag:test-signal/v1.0")] = web::json::value_of({web::json::value::string(U("mxl-avsync"))});
}

// The generator's emit offset (commit time - content timestamp) for one flow, read by analyzers via the Query API.
void tag_emit_offset(nmos::resource& resource, double offset_ms)
{
    if (!resource.data.has_field(U("tags"))) {
        resource.data[U("tags")] = web::json::value::object();
    }
    std::ostringstream text;
    text << offset_ms;
    resource.data[U("tags")][us(kEmitOffsetTag)] = web::json::value_of({web::json::value::string(us(text.str()))});
}

std::string video_flow_description(int numerator, int denominator, double offset_ms)
{
    std::string rate = denominator == 1 ? std::to_string(numerator) : std::to_string(numerator) + "/" + std::to_string(denominator);
    if (numerator == 60000 && denominator == 1001) {
        rate = "59.94";
    }
    std::ostringstream offset;
    offset.setf(std::ios::fixed);
    if (std::abs(offset_ms - std::round(offset_ms)) < 0.05) {
        offset << std::lround(offset_ms);
    } else {
        offset.precision(1);
        offset << offset_ms;
    }
    return "TEST SIGNAL — AV sync, " + rate + "/s, offset " + offset.str() + " ms";
}

// nmos-cpp ends the process with a trap when both of its ports are taken, so look before it opens them.
void require_free_port(int port)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    const int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(static_cast<uint16_t>(port));
    const bool taken = ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 && errno == EADDRINUSE;
    ::close(fd);
    if (taken) {
        throw std::runtime_error("port " + std::to_string(port) + " is in use (NMOS_PORT and NMOS_PORT + 1)");
    }
}

void apply_route(const nmos::resource& connection, const std::string& receiver_id, const NmosIds& ids, const std::string& state_dir)
{
    if (su(connection.id) != receiver_id || !connection.data.has_field(U("active"))) {
        return;
    }
    const auto& active = connection.data.at(U("active"));
    NmosInputRoute next;
    next.enable = active.has_field(U("master_enable")) && active.at(U("master_enable")).as_bool();
    if (active.has_field(U("transport_params")) && active.at(U("transport_params")).is_array() && active.at(U("transport_params")).size() > 0) {
        const auto& params = active.at(U("transport_params")).at(0);
        if (params.has_field(U("mxl_domain_id")) && params.at(U("mxl_domain_id")).is_string()) {
            next.domain_id = lower_case(su(params.at(U("mxl_domain_id")).as_string()));
        }
        if (params.has_field(U("mxl_flow_id")) && params.at(U("mxl_flow_id")).is_string()) {
            next.flow_id = lower_case(su(params.at(U("mxl_flow_id")).as_string()));
        }
    }
    if ((!next.domain_id.empty() && !uuid_ok(next.domain_id)) || (!next.flow_id.empty() && !uuid_ok(next.flow_id))) {
        throw std::runtime_error("mxl_domain_id and mxl_flow_id must be UUIDs");
    }
    if (next.domain_id == "00000000-0000-0000-0000-000000000000") {
        next.domain_id.clear();
    }
    if (active.has_field(U("sender_id")) && active.at(U("sender_id")).is_string()) {
        next.sender_id = lower_case(su(active.at(U("sender_id")).as_string()));
    }
    if (set_input_route(receiver_id == ids.video_receiver, next) && !save_routes(state_dir)) {
        std::cerr << nlohmann::json{{"level", "error"}, {"event", "route_state_not_saved"}, {"path", state_dir + "/routes.json"}}.dump() << std::endl;
    }
}

// The stored connection on IS-05 (/active and /staged) and in the IS-04 subscription of a new receiver.
void restore_route(nmos::resource& receiver, nmos::resource& connection, const NmosInputRoute& route)
{
    auto& active = connection.data[U("active")];
    auto& staged = connection.data[U("staged")];
    active[U("master_enable")] = staged[U("master_enable")] = web::json::value::boolean(route.enable);
    const auto text = [](const std::string& id) { return id.empty() ? web::json::value::null() : web::json::value::string(us(id)); };
    active[U("sender_id")] = staged[U("sender_id")] = text(route.sender_id);
    for (const auto& [key, id] : {std::pair{U("mxl_domain_id"), route.domain_id}, std::pair{U("mxl_flow_id"), route.flow_id}}) {
        active[U("transport_params")][0][key] = text(id);
        if (!id.empty()) { // else the default of a new receiver
            staged[U("transport_params")][0][key] = text(id);
        }
    }
    nmos::set_resource_subscription(receiver, route.enable, us(route.sender_id), nmos::tai_now());
}
#endif

} // namespace

struct NmosNode::Impl {
    Config config;
    NmosIds ids;
    std::atomic<bool> running{false};
    std::atomic<bool> registered{false};
    std::atomic<uint64_t> activations{0};
    std::mutex ready_mu;
    std::condition_variable ready_cv;
    bool ready = false;
    std::string error;
#if defined(AVSYNC_WITH_NMOS)
    std::thread thread;
    std::mutex client_mu;
    std::map<std::string, std::string> clients; // per own sender: who asked for its next activation

    std::string sender_id(size_t port) const
    {
        const std::string* all[] = {&ids.video_sender, &ids.audio_sender, &ids.result_sender};
        return *all[port];
    }

    // The client of a request that can change a sender. A scheduled activation keeps the client that made it.
    void note_client(const web::http::http_request& request, nmos::node_model& model)
    {
        const auto path = su(request.request_uri().path());
        const bool bulk = request.method() == web::http::methods::POST && path.find("/bulk/senders") != std::string::npos;
        if (!bulk && request.method() != web::http::methods::PATCH) {
            return;
        }
        for (size_t port = 0; port < kSenderPorts.size(); ++port) {
            const auto id = sender_id(port);
            if (!bulk && path.find(id) == std::string::npos) {
                continue;
            }
            bool scheduled = false;
            {
                auto lock = model.read_lock();
                const auto found = nmos::find_resource(model.connection_resources, us(id));
                if (found == model.connection_resources.end()) {
                    continue;
                }
                const auto& mode = found->data.at(U("staged")).at(U("activation")).at(U("mode"));
                scheduled = mode.is_string() && su(mode.as_string()).rfind("activate_scheduled", 0) == 0;
            }
            if (!scheduled) {
                std::lock_guard lock(client_mu);
                clients[id] = su(request.remote_address());
            }
        }
    }

    void sender_activated(const nmos::resource& connection)
    {
        const auto id = su(connection.id);
        for (size_t port = 0; port < kSenderPorts.size(); ++port) {
            const bool enable = connection.data.at(U("active")).at(U("master_enable")).as_bool();
            if (id != sender_id(port) || !set_sender_enabled(static_cast<SenderPort>(port), enable)) {
                continue;
            }
            std::string client;
            {
                std::lock_guard lock(client_mu);
                client = clients[id];
            }
            std::cerr << nlohmann::json{{"level", "info"}, {"event", enable ? "sender_enabled" : "sender_disabled"},
                {"sender", kSenderPorts[port]}, {"client", client}}.dump() << std::endl;
            if (!save_senders(config.state_dir)) {
                std::cerr << nlohmann::json{{"level", "error"}, {"event", "sender_state_not_saved"}, {"path", config.state_dir + "/senders.json"}}.dump() << std::endl;
            }
        }
    }
#endif

    explicit Impl(Config cfg)
        : config(std::move(cfg))
        , ids(make_nmos_ids(config.seed(), config.video_format, config.audio_channels, config.result_format))
    {
    }
};

NmosNode::NmosNode(Config config)
    : impl_(std::make_unique<Impl>(std::move(config)))
{
}

NmosNode::~NmosNode()
{
    stop();
}

#if !defined(AVSYNC_WITH_NMOS)
void NmosNode::start()
{
    if (impl_->config.nmos_enable) {
        throw std::runtime_error("this binary was built without nmos-cpp");
    }
}

void NmosNode::stop() {}

bool NmosNode::registered() const
{
    return impl_->registered.load();
}

uint64_t NmosNode::activations() const
{
    return impl_->activations.load();
}
#else
void NmosNode::start()
{
    if (!impl_->config.nmos_enable) {
        return;
    }
    require_free_port(impl_->config.nmos_port);
    require_free_port(impl_->config.nmos_port + 1);
    impl_->thread = std::thread([this] {
        nmos::experimental::log_model log_model;
        std::ostream error_log(std::cerr.rdbuf());
        std::filebuf discarded;
        std::ostream access_log(&discarded);
        nmos::experimental::log_gate gate(error_log, access_log, log_model);
        try {
            nmos::node_model node_model;
            const auto& config = impl_->config;
            const auto& ids = impl_->ids;
            web::json::value settings = web::json::value::object();
            const auto node_label = config.label();
            settings[U("http_port")] = config.nmos_port;
            settings[U("label")] = web::json::value::string(us(node_label));
            settings[U("host_name")] = web::json::value::string(us(config.host_id));
            settings[U("description")] = web::json::value::string(U("mxl-avsync"));
            settings[U("seed_id")] = web::json::value::string(us(ids.node));
            settings[U("service_name_prefix")] = web::json::value::string(U("mxl-avsync"));
            settings[U("logging_level")] = 20;
            settings[U("control_protocol_ws_port")] = -1;
            if (!config.nmos_host_address.empty()) {
                settings[U("host_address")] = web::json::value::string(us(config.nmos_host_address));
                settings[U("host_addresses")] = web::json::value::array();
                for (const auto& address : config.nmos_host_addresses) {
                    web::json::push_back(settings[U("host_addresses")], web::json::value::string(us(address)));
                }
            }
            if (!config.nmos_dns_sd) {
                settings[U("pri")] = std::numeric_limits<int>::max();
                settings[U("highest_pri")] = std::numeric_limits<int>::max();
            }
            if (!config.nmos_registry_address.empty()) {
                settings[U("registry_address")] = web::json::value::string(us(config.nmos_registry_address));
                settings[U("registration_port")] = config.nmos_registry_port;
                if (!config.nmos_query_address.empty()) {
                    settings[U("query_address")] = web::json::value::string(us(config.nmos_query_address));
                }
                settings[U("query_port")] = config.nmos_query_port;
            }
            node_model.settings = settings;
            nmos::insert_node_default_settings(node_model.settings);
            log_model.settings = node_model.settings;
            log_model.level = nmos::fields::logging_level(log_model.settings);

            auto implementation = nmos::experimental::node_implementation()
                .on_parse_transport_file([](const nmos::resource&, const nmos::resource&, const utility::string_t&, const utility::string_t&,
                                              slog::base_gate&) -> web::json::value { throw std::runtime_error("MXL does not use a transport file"); })
                .on_resolve_auto([this](const nmos::resource&, const nmos::resource& connection, web::json::value& params) {
                    if (!params.is_array() || params.size() == 0) {
                        return;
                    }
                    auto& leg = params.at(0);
                    // A sender has one domain and one flow: null means these, like "auto" (BCP-007-03).
                    if (connection.type == nmos::types::sender) {
                        for (const auto* key : {U("mxl_domain_id"), U("mxl_flow_id")}) {
                            if (leg.at(key).is_null()) {
                                leg[key] = web::json::value::string(U("auto"));
                            }
                        }
                    }
                    const auto& ids = impl_->ids;
                    const auto id = su(connection.id);
                    const std::string flow = id == ids.video_sender ? ids.video_flow : id == ids.audio_sender ? ids.audio_flow : id == ids.result_sender ? ids.result_flow : "";
                    const std::string own_domain = impl_->config.mxl_output_domain_id.empty() ? ids.domain : impl_->config.mxl_output_domain_id;
                    nmos::details::resolve_auto(leg, U("mxl_domain_id"), [&] { return web::json::value::string(us(flow.empty() ? "00000000-0000-0000-0000-000000000000" : own_domain)); });
                    nmos::details::resolve_auto(leg, U("mxl_flow_id"), [&] { return flow.empty() ? web::json::value::null() : web::json::value::string(us(flow)); });
                })
                .on_set_transportfile([](const nmos::resource&, const nmos::resource&, web::json::value& transport_file) { transport_file = web::json::value::null(); })
                // Not an authorization, everything is allowed: the only hook that sees the client of a request.
                .on_validate_authorization([this, &node_model](const nmos::experimental::scope&) -> web::http::experimental::listener::route_handler {
                    return [this, &node_model](web::http::http_request request, web::http::http_response, const utility::string_t&,
                               const web::http::experimental::listener::route_parameters&) {
                        impl_->note_client(request, node_model);
                        return pplx::task_from_result(true);
                    };
                })
                .on_connection_activated([this](const nmos::resource&, const nmos::resource& connection) {
                    impl_->activations.fetch_add(1);
                    impl_->sender_activated(connection);
                    apply_route(connection, impl_->ids.video_receiver, impl_->ids, impl_->config.state_dir);
                    apply_route(connection, impl_->ids.audio_receiver, impl_->ids, impl_->config.state_dir);
                });

            auto server = nmos::experimental::make_node_server(node_model, implementation, log_model, gate);
            server.thread_functions.push_back([this, &node_model, node_label] {
                try {
                    auto lock = node_model.write_lock();
                    const auto& config = impl_->config;
                    const auto& ids = impl_->ids;
                    using web::json::value;
                    const bool generator = config.role == "generator";
                    const auto clocks = web::json::value_of({nmos::make_internal_clock(nmos::clock_names::clk0)});
                    const auto interfaces = nmos::experimental::node_interfaces(nmos::get_host_interfaces(node_model.settings));
                    auto node = nmos::make_node(us(ids.node), clocks, nmos::make_node_interfaces(interfaces), node_model.settings);
                    node.data[U("label")] = value::string(us(node_label));
                    node.data[U("hostname")] = value::string(us(config.host_id));
                    node.data[U("description")] = value::string(U("mxl-avsync"));
                    tag_platform(node, config.nmos_tags);
                    nmos::insert_resource(node_model.node_resources, std::move(node));

                    std::vector<nmos::id> senders;
                    std::vector<nmos::id> receivers;
                    if (generator) {
                        senders = {us(ids.video_sender), us(ids.audio_sender)};
                    } else {
                        receivers = {us(ids.video_receiver), us(ids.audio_receiver)};
                        if (config.result_enable) {
                            senders.push_back(us(ids.result_sender));
                        }
                    }
                    auto device = nmos::make_device(us(ids.device), us(ids.node), senders, receivers, node_model.settings);
                    device.data[U("label")] = value::string(us(config.label() + " " + config.role));
                    device.data[U("description")] = value::string(U("mxl-avsync"));
                    tag_platform(device, config.nmos_tags);
                    tag_test(device);
                    nmos::insert_resource(node_model.node_resources, std::move(device));

                    const auto parsed = parse_video_format(config.video_format);
                    const nmos::rational video_rate{parsed ? parsed->frame.num : 50, parsed ? parsed->frame.den : 1};
                    const unsigned width = parsed ? static_cast<unsigned>(parsed->width) : 1920;
                    const unsigned height = parsed ? static_cast<unsigned>(parsed->height) : 1080;
                    const auto interlace = parsed && parsed->interlaced ? nmos::interlace_modes::interlaced_tff : nmos::interlace_modes::progressive;
                    const auto domain = us(config.mxl_output_domain_id.empty() ? ids.domain : config.mxl_output_domain_id);
                    const auto host_interfaces = nmos::get_host_interfaces(node_model.settings);
                    std::vector<utility::string_t> bindings;
                    if (!host_interfaces.empty() && !host_interfaces.front().name.empty()) {
                        bindings.push_back(host_interfaces.front().name);
                    } else {
                        bindings.push_back(U("lo"));
                    }

                    auto add_video_sender = [&](const std::string& source_id, const std::string& flow_id, const std::string& sender_id, const std::string& label,
                                                const std::string& group, unsigned flow_width, unsigned flow_height, nmos::rational rate, const nmos::interlace_mode& mode,
                                                const std::string& description) {
                        auto source = nmos::make_video_source(us(source_id), us(ids.device), nmos::clock_names::clk0, rate, node_model.settings);
                        source.data[U("label")] = value::string(us(label));
                        tag_group(source, group, "Video");
                        tag_test(source);
                        nmos::insert_resource(node_model.node_resources, std::move(source));
                        auto flow = nmos::make_coded_video_flow(us(flow_id), us(source_id), us(ids.device), rate, flow_width, flow_height, mode,
                            nmos::colorspaces::BT709, nmos::transfer_characteristics::SDR, sdp::samplings::YCbCr_4_2_2, 10, nmos::media_types::video_v210, node_model.settings);
                        flow.data[U("label")] = value::string(us(label));
                        flow.data[U("description")] = value::string(us(description));
                        tag_group(flow, group, "Video");
                        tag_test(flow);
                        if (generator && flow_id == ids.video_flow) {
                            tag_emit_offset(flow, video_emit_offset_ms(config.video_lead_ms));
                        }
                        nmos::insert_resource(node_model.node_resources, std::move(flow));
                        auto sender = nmos::make_sender(us(sender_id), us(flow_id), nmos::transports::mxl, us(ids.device), {}, bindings, node_model.settings);
                        sender.data[U("label")] = value::string(us(label));
                        const bool enabled = sender_enabled(generator ? SenderPort::video : SenderPort::result);
                        sender.data[U("subscription")][U("active")] = value::boolean(enabled);
                        tag_group(sender, group, "Video");
                        tag_test(sender);
                        nmos::insert_resource(node_model.node_resources, std::move(sender));
                        auto connection = nmos::make_connection_mxl_sender(us(sender_id), domain, us(flow_id));
                        for (const auto* key : {U("active"), U("staged")}) {
                            connection.data[key][U("master_enable")] = value::boolean(enabled);
                            connection.data[key][U("transport_params")][0][U("mxl_domain_id")] = value::string(domain);
                            connection.data[key][U("transport_params")][0][U("mxl_flow_id")] = value::string(us(flow_id));
                        }
                        nmos::insert_resource(node_model.connection_resources, std::move(connection));
                    };

                    if (generator) {
                        add_video_sender(ids.video_source, ids.video_flow, ids.video_sender, "AVSync Test Video", "AVSync Test", width, height, video_rate, interlace,
                            video_flow_description(video_rate.numerator(), video_rate.denominator(), config.offset_ms));
                        std::vector<nmos::channel> channels;
                        for (int channel = 0; channel < config.audio_channels; ++channel) {
                            channels.push_back(nmos::channel{us("Ch" + std::to_string(channel + 1)), channel == 0 ? nmos::channel_symbols::M1 : nmos::channel_symbols::M2});
                        }
                        if (channels.size() > 2) {
                            channels.resize(2);
                            for (int channel = 2; channel < config.audio_channels; ++channel) {
                                channels.push_back(nmos::channel{us("Ch" + std::to_string(channel + 1)), nmos::channel_symbols::Undefined(static_cast<unsigned>(channel + 1))});
                            }
                        }
                        const nmos::rational audio_rate{48000, 1};
                        auto source = nmos::make_audio_source(us(ids.audio_source), us(ids.device), nmos::clock_names::clk0, audio_rate, channels, node_model.settings);
                        source.data[U("label")] = value::string(U("AVSync Test Audio"));
                        tag_group(source, "AVSync Test", "Audio");
                        tag_test(source);
                        nmos::insert_resource(node_model.node_resources, std::move(source));
                        auto flow = nmos::make_raw_audio_flow(us(ids.audio_flow), us(ids.audio_source), us(ids.device), audio_rate, nmos::media_types::audio_float32, 32, node_model.settings);
                        flow.data[U("label")] = value::string(U("AVSync Test Audio"));
                        flow.data[U("channel_count")] = config.audio_channels;
                        flow.data[U("description")] = value::string(U("TEST SIGNAL — AV sync chirps, 48000 Hz float32, " + std::to_string(config.audio_channels) + " ch"));
                        tag_group(flow, "AVSync Test", "Audio");
                        tag_test(flow);
                        tag_emit_offset(flow, audio_emit_offset_ms(config.audio_lead_ms));
                        nmos::insert_resource(node_model.node_resources, std::move(flow));
                        auto sender = nmos::make_sender(us(ids.audio_sender), us(ids.audio_flow), nmos::transports::mxl, us(ids.device), {}, bindings, node_model.settings);
                        sender.data[U("label")] = value::string(U("AVSync Test Audio"));
                        const bool enabled = sender_enabled(SenderPort::audio);
                        sender.data[U("subscription")][U("active")] = value::boolean(enabled);
                        tag_group(sender, "AVSync Test", "Audio");
                        tag_test(sender);
                        nmos::insert_resource(node_model.node_resources, std::move(sender));
                        auto connection = nmos::make_connection_mxl_sender(us(ids.audio_sender), domain, us(ids.audio_flow));
                        for (const auto* key : {U("active"), U("staged")}) {
                            connection.data[key][U("master_enable")] = value::boolean(enabled);
                            connection.data[key][U("transport_params")][0][U("mxl_domain_id")] = value::string(domain);
                            connection.data[key][U("transport_params")][0][U("mxl_flow_id")] = value::string(us(ids.audio_flow));
                        }
                        nmos::insert_resource(node_model.connection_resources, std::move(connection));
                    } else {
                        auto receiver = nmos::make_receiver(us(ids.video_receiver), us(ids.device), nmos::transports::mxl, bindings, nmos::formats::video,
                            {nmos::media_types::video_v210}, node_model.settings);
                        receiver.data[U("label")] = value::string(U("AVSync In Video"));
                        {
                            web::json::value sets = web::json::value::array();
                            auto push_format = [&](int frame_width, int frame_height, int numerator, int denominator, const utility::string_t& interlace_mode) {
                                web::json::value set = web::json::value::object();
                                set[U("urn:x-nmos:cap:format:media_type")] = value::string(U("video/v210"));
                                set[U("urn:x-nmos:cap:format:frame_width")] = frame_width;
                                set[U("urn:x-nmos:cap:format:frame_height")] = frame_height;
                                set[U("urn:x-nmos:cap:format:grain_rate")] = web::json::value_of({{U("numerator"), numerator}, {U("denominator"), denominator}});
                                set[U("urn:x-nmos:cap:format:interlace_mode")] = value::string(interlace_mode);
                                set[U("urn:x-nmos:cap:format:colorspace")] = value::string(nmos::colorspaces::BT709.name);
                                set[U("urn:x-nmos:cap:format:color_sampling")] = value::string(U("YCbCr-4:2:2"));
                                set[U("urn:x-nmos:cap:format:component_depth")] = 10;
                                web::json::push_back(sets, set);
                            };
                            push_format(1920, 1080, 25, 1, nmos::interlace_modes::progressive.name);
                            push_format(1920, 1080, 50, 1, nmos::interlace_modes::progressive.name);
                            push_format(1920, 1080, 60000, 1001, nmos::interlace_modes::progressive.name);
                            push_format(1920, 1080, 25, 1, nmos::interlace_modes::interlaced_tff.name);
                            push_format(3840, 2160, 50, 1, nmos::interlace_modes::progressive.name);
                            push_format(1280, 720, 50, 1, nmos::interlace_modes::progressive.name);
                            receiver.data[U("caps")][U("constraint_sets")] = sets;
                        }
                        tag_group(receiver, "AVSync In", "Video");
                        auto video_connection = nmos::make_connection_mxl_receiver(us(ids.video_receiver), utility::string_t{});
                        restore_route(receiver, video_connection, get_input_route(true));
                        nmos::insert_resource(node_model.node_resources, std::move(receiver));
                        nmos::insert_resource(node_model.connection_resources, std::move(video_connection));

                        auto audio_receiver = nmos::make_receiver(us(ids.audio_receiver), us(ids.device), nmos::transports::mxl, bindings, nmos::formats::audio,
                            {nmos::media_types::audio_float32}, node_model.settings);
                        audio_receiver.data[U("label")] = value::string(U("AVSync In Audio"));
                        {
                            web::json::value set = web::json::value::object();
                            set[U("urn:x-nmos:cap:format:media_type")] = value::string(U("audio/float32"));
                            set[U("urn:x-nmos:cap:format:sample_rate")] = web::json::value_of({{U("numerator"), 48000}, {U("denominator"), 1}});
                            set[U("urn:x-nmos:cap:format:sample_depth")] = 32;
                            web::json::value channels = web::json::value::object();
                            channels[U("minimum")] = 1;
                            channels[U("maximum")] = 64;
                            set[U("urn:x-nmos:cap:format:channel_count")] = channels;
                            audio_receiver.data[U("caps")][U("constraint_sets")] = web::json::value_of({set});
                        }
                        tag_group(audio_receiver, "AVSync In", "Audio");
                        auto audio_connection = nmos::make_connection_mxl_receiver(us(ids.audio_receiver), utility::string_t{});
                        restore_route(audio_receiver, audio_connection, get_input_route(false));
                        nmos::insert_resource(node_model.node_resources, std::move(audio_receiver));
                        nmos::insert_resource(node_model.connection_resources, std::move(audio_connection));

                        if (config.result_enable) {
                            VideoFormat result;
                            result.width = 960;
                            result.height = 540;
                            if (auto known = parse_video_format(config.result_format)) {
                                result = *known;
                            }
                            add_video_sender(ids.result_source, ids.result_flow, ids.result_sender, "AVSync Result Video", "AVSync Result",
                                static_cast<unsigned>(result.width), static_cast<unsigned>(result.height), nmos::rational{std::max(1, config.result_rate), 1},
                                nmos::interlace_modes::progressive,
                                video_flow_description(std::max(1, config.result_rate), 1, config.offset_ms));
                        }
                    }

                    node_model.notify();
                    lock.unlock();
                    {
                        std::lock_guard ready_lock(impl_->ready_mu);
                        impl_->ready = true;
                        impl_->ready_cv.notify_all();
                    }
                    auto wait_lock = node_model.write_lock();
                    node_model.wait(wait_lock, [&] { return node_model.shutdown; });
                } catch (const std::exception& ex) {
                    std::lock_guard ready_lock(impl_->ready_mu);
                    impl_->error = ex.what();
                    impl_->ready = true;
                    impl_->ready_cv.notify_all();
                }
            });
            nmos::server_guard guard(server);
            {
                std::unique_lock ready_lock(impl_->ready_mu);
                impl_->ready_cv.wait(ready_lock, [&] { return impl_->ready; });
                if (!impl_->error.empty()) {
                    throw std::runtime_error(impl_->error);
                }
                impl_->running.store(true);
            }
            int query_ticks = 0;
            while (impl_->running.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (config.nmos_registry_address.empty() || ++query_ticks < 10) {
                    continue;
                }
                query_ticks = 0;
                const auto host = config.nmos_query_address.empty() ? config.nmos_registry_address : config.nmos_query_address;
                const int port = config.nmos_query_port > 0 ? config.nmos_query_port : config.nmos_registry_port + 1;
                bool listed = false;
                try {
                    web::http::client::http_client_config client_config;
                    client_config.set_timeout(std::chrono::milliseconds(500));
                    web::http::client::http_client client(us("http://" + host + ":" + std::to_string(port)), client_config);
                    const auto response = client.request(web::http::methods::GET, us("/x-nmos/query/v1.3/nodes/" + ids.node)).get();
                    listed = response.status_code() == 200;
                } catch (const std::exception&) {
                    listed = false;
                }
                impl_->registered.store(listed);
            }
            if (!config.nmos_registry_address.empty()) {
                const auto host = config.nmos_query_address.empty() ? config.nmos_registry_address : config.nmos_query_address;
                const int port = config.nmos_query_port > 0 ? config.nmos_query_port : config.nmos_registry_port + 1;
                {
                    auto lock = node_model.write_lock();
                    nmos::erase_resource(node_model.node_resources, us(ids.node));
                    node_model.notify();
                }
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, config.shutdown_timeout_s) * 300);
                while (std::chrono::steady_clock::now() < until) {
                    try {
                        web::http::client::http_client_config client_config;
                        client_config.set_timeout(std::chrono::milliseconds(500));
                        web::http::client::http_client client(us("http://" + host + ":" + std::to_string(port)), client_config);
                        const auto response = client.request(web::http::methods::GET, us("/x-nmos/query/v1.3/nodes/" + ids.node)).get();
                        if (response.status_code() == 404) {
                            break;
                        }
                    } catch (const std::exception&) {
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
            {
                auto lock = node_model.write_lock();
                node_model.shutdown = true;
                node_model.notify();
            }
        } catch (const std::exception& ex) {
            std::lock_guard ready_lock(impl_->ready_mu);
            if (impl_->error.empty()) {
                impl_->error = ex.what();
            }
            impl_->ready = true;
            impl_->ready_cv.notify_all();
        }
    });

    std::unique_lock ready_lock(impl_->ready_mu);
    impl_->ready_cv.wait_for(ready_lock, std::chrono::seconds(30), [&] { return impl_->ready; });
    if (!impl_->error.empty() || !impl_->ready) {
        const auto message = impl_->error.empty() ? std::string("NMOS node did not become ready") : impl_->error;
        ready_lock.unlock();
        stop();
        throw std::runtime_error(message);
    }
    ready_lock.unlock();
    for (int attempt = 0; attempt < 40; ++attempt) {
        try {
            web::http::client::http_client client(us("http://127.0.0.1:" + std::to_string(impl_->config.nmos_port)));
            const auto response = client.request(web::http::methods::GET, U("/x-nmos/node/v1.3/self")).get();
            const auto body = response.extract_string().get();
            if (response.status_code() == 200 && su(body).find(impl_->ids.node) != std::string::npos) {
                return;
            }
        } catch (const std::exception&) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    stop();
    throw std::runtime_error("the NMOS Node API on port " + std::to_string(impl_->config.nmos_port) + " does not answer as this node (port taken?)");
}

bool NmosNode::registered() const
{
    return impl_->registered.load();
}

uint64_t NmosNode::activations() const
{
    return impl_->activations.load();
}

void NmosNode::stop()
{
    impl_->running.store(false);
    if (impl_->thread.joinable()) {
        impl_->thread.join();
    }
}
#endif

} // namespace avsync
