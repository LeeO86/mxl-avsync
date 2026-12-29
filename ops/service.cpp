#include "service.hpp"

#include "http.hpp"
#include "json.hpp"
#include "files.hpp"
#include "ptp.hpp"
#include <iostream>
#include "paths.hpp"
#include "picture.hpp"
#include "report.hpp"
#include "uuid.hpp"

#ifdef AVSYNC_WITH_MXL
#include "domain.hpp"
#include "engine.hpp"
#include "preview.hpp"
#endif
#include "route.hpp"
#ifdef AVSYNC_WITH_NMOS
#include "node.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <optional>
#include <array>
#include <map>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace avsync {
namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) { g_stop = true; }

double measurement_now_ms()
{
#ifdef AVSYNC_WITH_MXL
    return static_cast<double>(tai_now()) / 1e6;
#else
    return 0;
#endif
}

// av_offset_seconds: the grade edges (±5, 15, 40, 60 ms and ±0.1, 0.2, 0.5 s) plus finer steps near 0, so
// histogram_quantile resolves a sub-ms AV sync (2.0.7; 2.0.6 had only the grade edges).
constexpr std::array<double, 33> kAvOffsetBuckets{-0.5, -0.3, -0.2, -0.1, -0.06, -0.04, -0.03, -0.02, -0.015, -0.01, -0.007, -0.005, -0.003,
    -0.002, -0.001, -0.0005, 0, 0.0005, 0.001, 0.002, 0.003, 0.005, 0.007, 0.01, 0.015, 0.02, 0.03, 0.04, 0.06, 0.1, 0.2, 0.3, 0.5};
// latency_abs_seconds buckets (2.0.7): 1 ms steps to 10 ms and 5 ms steps to 60 ms (direct, fabrics and
// mixer paths), 25 ms from 300 ms and 10 ms steps from 400 to 600 ms (SRT loops), coarse elsewhere.
constexpr std::array<double, 59> kAbsBuckets{0.0005, 0.001, 0.002, 0.003, 0.004, 0.005, 0.006, 0.007, 0.008, 0.009, 0.01,
    0.015, 0.02, 0.025, 0.03, 0.035, 0.04, 0.045, 0.05, 0.055, 0.06, 0.08, 0.1, 0.15, 0.2, 0.25, 0.3, 0.325, 0.35, 0.375,
    0.4, 0.41, 0.42, 0.43, 0.44, 0.45, 0.46, 0.47, 0.48, 0.49, 0.5, 0.51, 0.52, 0.53, 0.54, 0.55, 0.56, 0.57, 0.58, 0.59, 0.6,
    0.7, 0.8, 1, 1.5, 2, 3, 5, 10};

// The media threads that must run (MediaThread in engine.hpp).
constexpr std::array<const char*, 4> kMediaThreads{"video writer", "audio writer", "analyzer", "result writer"};
constexpr auto kMediaThreadLimit = std::chrono::seconds(10);

struct Output {
    bool open = false; // the flow of the sender exists
    std::string error; // why it could not be made
};

struct Runtime {
    // Last round of each media thread; empty until its first one.
    std::array<std::optional<std::chrono::steady_clock::time_point>, kMediaThreads.size()> beats;
    std::string stalled; // the media threads that hang, for the log
    std::array<Output, kSenderPorts.size()> outputs; // per SenderPort
    Config config;
    std::mutex mu;
    bool stopped = false;
    bool media_ready = false;
    bool media_live = true;
    bool nmos_registered = false;
    bool nmos_was_registered = false; // at least once since the start; never false again
    uint64_t nmos_activations = 0;
    std::string input_state = "not_routed";
    std::vector<Measurement> events;
    int events_epoch = 0;
    double generator_events = 0;
    uint64_t timecode_skipped = 0;
    double output_video = 0;
    double output_audio = 0;
    double late_video = 0;
    double missed_video = 0;
    double late_audio = 0;
    double resyncs = 0;
    double input_skipped = 0;
    double input_missing_samples = 0;
    std::map<std::string, double> event_results; // events_total{result}: counted when an event closes
    // Absolute latency per essence (0 video, 1 audio): cumulative histogram and mismatch counter.
    std::array<std::array<double, kAbsBuckets.size()>, 2> abs_bucket{};
    std::array<double, 2> abs_count{};
    std::array<double, 2> abs_sum_s{};
    std::array<double, 2> mismatch_total{};
    // av_offset_seconds: every paired event since start (cumulative, not the retained list).
    std::array<double, kAvOffsetBuckets.size()> av_bucket{};
    double av_count = 0;
    double av_sum_s = 0;
    std::string media_detail;
    std::string video_flow;
    std::string audio_flow;
    bool result_wanted = false;
    std::string result_flow;
    std::string result_domain;
    int grain_rows = 0;
    int frame_width = 0;
    int frame_height = 0;
    bool interlaced_flow = false;
    double frame_rate_fps = 0;
    std::optional<QrPayload> signal; // analyzer: the source named by the picture QR
    std::string source_image_path;
    int source_image_frames = 0;
    std::shared_ptr<const SourceClip> source_clip; // decoded once per upload, drawn by the live generator
    std::mutex source_upload_mu; // serializes uploads; rt.mu is held only to swap source_clip
    PtpReading clock_status;
    bool clock_synchronized = false;
    double clock_esterror_s = 0;
    long clock_tai_offset_s = 0;
    std::chrono::steady_clock::time_point heartbeat = std::chrono::steady_clock::now();
    // generator: per-grain picture render + pack time (histogram, cumulative buckets)
    std::array<double, 8> render_bucket_count{};
    double render_count = 0;
    double render_sum_s = 0;
    std::vector<double> video_commit_ms; // generator: last grains, commit time - grain timestamp
    size_t video_commit_next = 0;
    std::vector<double> audio_onset_commit_ms; // generator: last event onsets, commit time - content time
    size_t audio_onset_next = 0;
    SourceEmitOffsets tag_emit; // analyzer: from the NMOS Query API tags of the flows it reads (2.0.2)
    std::string tag_emit_video_flow;
    std::string tag_emit_audio_flow;
};

// The senders of this role.
std::vector<size_t> sender_ports(const Runtime& rt)
{
    if (rt.config.role == "generator") return {0, 1};
    return rt.result_wanted ? std::vector<size_t>{2} : std::vector<size_t>{};
}

// A media thread that must run and has not moved for 10 s, or "". Never while the process ends.
std::string stalled_threads(const Runtime& rt)
{
    std::string names;
    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < kMediaThreads.size() && !g_stop; ++i) {
        if (rt.beats[i] && now - *rt.beats[i] > kMediaThreadLimit) {
            names += (names.empty() ? "" : ", ") + std::string(kMediaThreads[i]);
        }
    }
    return names;
}

nlohmann::json senders_json(const Runtime& rt)
{
    nlohmann::json body = nlohmann::json::object();
    for (const size_t port : sender_ports(rt)) {
        const bool enabled = sender_enabled(static_cast<SenderPort>(port));
        body[kSenderPorts[port]] = {{"enabled", enabled}, {"writing", rt.outputs[port].open}, {"detail", enabled ? rt.outputs[port].error : "off by NMOS"}};
    }
    return body;
}

// Every closed event is counted once under one result. "quality": paired but a part was invalid.
constexpr const char* kEventResults[] = {"paired", "missing_audio", "missing_video", "duplicate", "ambiguous", "out_of_range", "quality", "other"};

std::string event_result(const Measurement& event)
{
    if (event.av_offset_ms && event.grade != "invalid") return "paired";
    for (const char* result : kEventResults) {
        if (event.reason == result) return result;
    }
    return "other";
}



constexpr std::array<double, 8> kRenderBuckets{0.001, 0.002, 0.005, 0.01, 0.02, 0.04, 0.08, 0.16};

constexpr const char* kAvSyncLabel = "AV sync (what MXL consumers see)";
constexpr const char* kArrivalLabel = "arrival vs timestamp";
constexpr const char* kArrivalNote = "Diagnostics: arrival time minus the content timestamp. Directly behind the generator this is its own write timing: it writes audio early by the audio lead and video at its write time (by default 20 ms early).";
constexpr const char* kChainLabel = "chain latency";
constexpr const char* kAbsLabel = "latency (emission to arrival)";
constexpr const char* kRelativeLabel = "relative to the source timestamp: enter the source's emit offsets (AVSYNC_SOURCE_EMIT_VIDEO_MS / _AUDIO_MS, from the generator's /api/v1/status emit_offsets), or route the generator's flows directly with a Query API configured, for an absolute latency";

double percentile(std::vector<double> values, double p)
{
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return values[static_cast<size_t>(p * static_cast<double>(values.size() - 1) + 0.5)];
}

// Generator: its own emit offsets (commit time - content timestamp), for the operator to enter on analyzers.
nlohmann::json emit_offsets_json(const Runtime& rt)
{
    // Audio: the measured commit time of the event onsets once there are ten, else the nominal value.
    const double audio_nominal = audio_emit_offset_ms(rt.config.audio_lead_ms);
    const double audio_ms = rt.audio_onset_commit_ms.size() >= 10 ? std::round(percentile(rt.audio_onset_commit_ms, 0.5) * 100.0) / 100.0 : audio_nominal;
    nlohmann::json body = {{"video_ms", video_emit_offset_ms(rt.config.video_lead_ms)}, {"audio_ms", audio_ms}, {"audio_nominal_ms", audio_nominal},
        {"video_lead_ms", rt.config.video_lead_ms}, {"audio_lead_ms", rt.config.audio_lead_ms}, {"audio_block_ms", kAudioBlockMs},
        {"nmos_tag", kEmitOffsetTag}};
    if (!rt.video_commit_ms.empty()) {
        body["video_commit_vs_timestamp_ms"] = {{"grains", rt.video_commit_ms.size()}, {"p50", percentile(rt.video_commit_ms, 0.5)},
            {"p99", percentile(rt.video_commit_ms, 0.99)}, {"max", percentile(rt.video_commit_ms, 1.0)}};
    }
    if (!rt.audio_onset_commit_ms.empty()) {
        body["audio_commit_vs_onset_ms"] = {{"events", rt.audio_onset_commit_ms.size()}, {"p50", percentile(rt.audio_onset_commit_ms, 0.5)},
            {"min", percentile(rt.audio_onset_commit_ms, 0.0)}, {"max", percentile(rt.audio_onset_commit_ms, 1.0)}};
    }
    return body;
}

// Analyzer: the source emit offsets the operator entered (AVSYNC_SOURCE_EMIT_VIDEO_MS / _AUDIO_MS).
SourceEmitOffsets entered_emit(const Config& config)
{
    return {parse_emit_offset(config.source_emit_video_ms), parse_emit_offset(config.source_emit_audio_ms)};
}

// Per essence: the entered value wins; otherwise the emit-offset tag of the directly connected flow.
SourceEmitOffsets effective_emit(const Runtime& rt)
{
    const auto entered = entered_emit(rt.config);
    return {entered.video_ms ? entered.video_ms : rt.tag_emit.video_ms, entered.audio_ms ? entered.audio_ms : rt.tag_emit.audio_ms};
}

const char* emit_source(const std::optional<double>& entered, const std::optional<double>& tag)
{
    return entered ? "entered" : (tag ? "nmos-tag" : "none");
}

// Clock accuracy in ms when the clock reports one (accuracy_ns >= 0), else nothing.
std::optional<double> clock_accuracy_ms(const PtpReading& clock)
{
    try {
        size_t used = 0;
        const double ns = std::stod(clock.accuracy_ns, &used);
        if (used == clock.accuracy_ns.size() && std::isfinite(ns) && ns >= 0) return ns / 1e6;
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

nlohmann::json source_emit_json(const Runtime& rt)
{
    const auto entered = entered_emit(rt.config);
    const auto emit = effective_emit(rt);
    const char* video_source = emit_source(entered.video_ms, rt.tag_emit.video_ms);
    const char* audio_source = emit_source(entered.audio_ms, rt.tag_emit.audio_ms);
    const bool any_entered = entered.video_ms || entered.audio_ms;
    nlohmann::json body = {{"source", any_entered ? "entered" : (emit.video_ms || emit.audio_ms ? "nmos-tag" : "none")},
        {"video_source", video_source}, {"audio_source", audio_source}};
    body["video_ms"] = emit.video_ms ? nlohmann::json(*emit.video_ms) : nlohmann::json(nullptr);
    body["audio_ms"] = emit.audio_ms ? nlohmann::json(*emit.audio_ms) : nlohmann::json(nullptr);
    return body;
}

// The emit offset tag of one IS-04 flow, or nothing.
std::optional<double> emit_tag_of(const std::string& flow_json)
{
    const auto doc = parse_json(flow_json, false);
    if (!doc.is_object() || !doc.contains("tags") || !doc["tags"].is_object() || !doc["tags"].contains(kEmitOffsetTag)) return std::nullopt;
    const auto& values = doc["tags"][kEmitOffsetTag];
    if (!values.is_array() || values.empty() || !values[0].is_string()) return std::nullopt;
    try {
        size_t used = 0;
        const std::string text = values[0].get<std::string>();
        const double value = std::stod(text, &used);
        if (used != text.size() || !std::isfinite(value)) return std::nullopt;
        return value;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Clock source, state and accuracy, named next to every absolute value (C8).
nlohmann::json clock_brief_json(const Runtime& rt)
{
    const auto accuracy = clock_accuracy_ms(rt.clock_status);
    return {{"source", rt.clock_status.sync_source}, {"state", rt.clock_status.sync_state},
        {"accuracy_ms", accuracy ? nlohmann::json(*accuracy) : nlohmann::json(nullptr)}};
}

// Analyzer: the source the picture QR names (AVS4 carries the real test ID, a name and the
// sender's own output calibration); null without a QR.
nlohmann::json signal_json(const Runtime& rt)
{
    if (!rt.signal) return nullptr;
    const auto& s = *rt.signal;
    nlohmann::json calibration = {{"method", s.calibration.method}};
    if (s.calibration.calibrated()) {
        calibration["offset_ms"] = s.calibration.offset_ms;
        calibration["uncertainty_ms"] = s.calibration.uncertainty_ms;
        if (s.calibration.day > 0) calibration["date"] = calibration_date(s.calibration.day);
    }
    return {{"source_id", s.source_id}, {"test_id", s.test_id}, {"name", s.name}, {"live", s.mode == "LIVE"}, {"rate", s.rate},
        {"format", s.format}, {"estimated_source", s.estimated_source}, {"sender_calibration", calibration}};
}

nlohmann::json clock_status_json(const Runtime& rt)
{
    const auto& clock = rt.clock_status;
    nlohmann::json body = {{"sync_state", clock.sync_state}, {"accuracy_ns", clock.accuracy_ns},
        {"sync_source", clock.sync_source}, {"reason", clock.reason},
        {"gm_present", clock.gm_present}, {"gm_identity", clock.gm_identity},
        {"master_offset_ns", clock.master_offset_ns}, {"port_state", clock.port_state},
        {"clock_synchronized", rt.clock_synchronized}, {"tai_offset_s", rt.clock_tai_offset_s}};
    if (clock.ptp4l_offset_ns) body["ptp4l_offset_ns"] = *clock.ptp4l_offset_ns;
    if (clock.phc2sys_offset_ns) body["phc2sys_offset_ns"] = *clock.phc2sys_offset_ns;
    if (clock.path_delay_ns) body["path_delay_ns"] = *clock.path_delay_ns;
    return body;
}

HttpResponse http_status_alias(Runtime& rt);
std::map<std::string, std::string> widget_headers(const Config& config);
std::string widget_html(Runtime& rt, const std::string& id, bool latency, bool trend);

std::string web_root()
{
    if (const char* env = std::getenv("AVSYNC_WEB_ROOT")) {
        return env;
    }
#ifdef AVSYNC_WEB_DIR
    return AVSYNC_WEB_DIR;
#else
    return "web";
#endif
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string read_binary(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

HttpResponse json_response(const nlohmann::json& body, int status = 200)
{
    return HttpResponse{status, "application/json", body.dump(), {}};
}

HttpResponse icon_png(const char* name)
{
    const auto path = std::filesystem::path(web_root()) / name;
    if (!std::filesystem::exists(path)) return json_response({{"error", "icon missing"}}, 404);
    return HttpResponse{200, "image/png", read_binary(path), {}};
}

std::string metrics_text(Runtime& rt)
{
    std::lock_guard lock(rt.mu);
    const bool gen = rt.config.role == "generator";
    const bool ana = rt.config.role == "analyzer";
    std::ostringstream os;
    os.precision(15); // the default of 6 rounds counters above a million
    os << "# HELP mxl_avsync_info Build information.\n# TYPE mxl_avsync_info gauge\n";
    os << "mxl_avsync_info{version=\"" << kAppVersion << "\",core_version=\"" << kCoreVersion << "\",mxl_revision=\"" << kMxlRevision
       << "\",role=\"" << rt.config.role << "\"} 1\n";
    os << "# TYPE mxl_avsync_generator_active gauge\nmxl_avsync_generator_active " << (gen && !rt.stopped && rt.media_ready ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_generator_audio_muted gauge\nmxl_avsync_generator_audio_muted " << (gen && !rt.config.audio_enable ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_timecode_packets_skipped_total counter\nmxl_avsync_timecode_packets_skipped_total " << rt.timecode_skipped << "\n";
    os << "# TYPE mxl_avsync_generator_events_total counter\nmxl_avsync_generator_events_total " << rt.generator_events << "\n";
    os << "# TYPE mxl_avsync_output_frames_total counter\n";
    os << "mxl_avsync_output_frames_total{essence=\"video\"} " << rt.output_video << "\n";
    os << "mxl_avsync_output_frames_total{essence=\"audio\"} " << rt.output_audio << "\n";
    os << "# TYPE mxl_avsync_output_frames_late_total counter\n";
    os << "mxl_avsync_output_frames_late_total{essence=\"video\"} " << rt.late_video << "\n";
    os << "mxl_avsync_output_frames_late_total{essence=\"audio\"} " << rt.late_audio << "\n";
    os << "# TYPE mxl_avsync_output_frames_missed_total counter\n";
    os << "mxl_avsync_output_frames_missed_total{essence=\"video\"} " << rt.missed_video << "\n";
    os << "mxl_avsync_output_frames_missed_total{essence=\"audio\"} 0\n";
    os << "# HELP mxl_avsync_generator_render_seconds Generator picture render and v210 pack time per video grain\n";
    os << "# TYPE mxl_avsync_generator_render_seconds histogram\n";
    for (size_t i = 0; i < kRenderBuckets.size(); ++i) {
        os << "mxl_avsync_generator_render_seconds_bucket{le=\"" << kRenderBuckets[i] << "\"} " << rt.render_bucket_count[i] << "\n";
    }
    os << "mxl_avsync_generator_render_seconds_bucket{le=\"+Inf\"} " << rt.render_count << "\n";
    os << "mxl_avsync_generator_render_seconds_sum " << rt.render_sum_s << "\n";
    os << "mxl_avsync_generator_render_seconds_count " << rt.render_count << "\n";
    {
        // A grain's render starts at the previous grain's commit (T_{k-1} - lead) and is late after T_k:
        // its budget is one grain period plus the video lead (0 on an analyzer).
        double budget = 0;
        if (rt.config.role == "generator") {
            if (const auto format = parse_video_format(rt.config.video_format)) {
                const Rate pace = format->grain_rate();
                budget = static_cast<double>(pace.den) / static_cast<double>(pace.num) + std::max(0, rt.config.video_lead_ms) / 1000.0;
            }
        }
        os << "# HELP mxl_avsync_generator_render_budget_seconds Render time per video grain before the grain is late: grain period + AVSYNC_VIDEO_LEAD_MS\n";
        os << "# TYPE mxl_avsync_generator_render_budget_seconds gauge\n";
        os << "mxl_avsync_generator_render_budget_seconds " << budget << "\n";
    }
    os << "# HELP mxl_avsync_sender_enabled IS-05 master_enable of a sender: 0 when a controller switched it off\n";
    os << "# TYPE mxl_avsync_sender_enabled gauge\n";
    for (const size_t port : sender_ports(rt)) {
        os << "mxl_avsync_sender_enabled{sender=\"" << kSenderPorts[port] << "\"} " << (sender_enabled(static_cast<SenderPort>(port)) ? 1 : 0) << "\n";
    }
    os << "# TYPE mxl_avsync_input_state gauge\n";
    for (const char* state : {"waiting", "no_signal", "not_routed", "running", "format_mismatch"}) {
        const int on = ana && rt.input_state == state ? 1 : 0;
        os << "mxl_avsync_input_state{essence=\"video\",state=\"" << state << "\"} " << on << "\n";
        os << "mxl_avsync_input_state{essence=\"audio\",state=\"" << state << "\"} " << on << "\n";
    }
    os << "# HELP mxl_avsync_input_grains_skipped_total Input video grains the analyzer did not analyse (written invalid, overwritten, or jumped over after a long stall)\n";
    os << "# TYPE mxl_avsync_input_grains_skipped_total counter\n";
    os << "mxl_avsync_input_grains_skipped_total{essence=\"video\"} " << rt.input_skipped << "\n";
    os << "# HELP mxl_avsync_input_missing_samples_total Input audio samples (per channel) the analyzer jumped over, because they could not be read in time\n";
    os << "# TYPE mxl_avsync_input_missing_samples_total counter\n";
    os << "mxl_avsync_input_missing_samples_total{input=\"audio\"} " << rt.input_missing_samples << "\n";
    os << "# TYPE mxl_avsync_input_resyncs_total counter\n";
    os << "mxl_avsync_input_resyncs_total{essence=\"video\"} " << rt.resyncs << "\nmxl_avsync_input_resyncs_total{essence=\"audio\"} " << rt.resyncs << "\n";
    os << "# TYPE mxl_avsync_events_total counter\n";
    for (const char* result : kEventResults) {
        const auto it = rt.event_results.find(result);
        os << "mxl_avsync_events_total{result=\"" << result << "\"} " << (ana && it != rt.event_results.end() ? it->second : 0.0) << "\n";
    }
    std::string grade = "invalid";
    if (ana) {
        grade = current_grade(rt.events, rt.config.grade_events,
            GradeWindows{rt.config.pass_min_ms, rt.config.pass_max_ms, rt.config.warn_min_ms, rt.config.warn_max_ms},
            measurement_now_ms(), rt.config.stale_s);
    }
    os << "# TYPE mxl_avsync_grade gauge\n";
    for (const char* name : {"pass", "warn", "fail", "invalid"}) {
        os << "mxl_avsync_grade{grade=\"" << name << "\"} " << (ana && grade == name ? 1 : 0) << "\n";
    }
    // AV offset and deviation: median over the grade window (the last AVSYNC_GRADE_EVENTS valid events),
    // the same events the grade uses; 0 before the first one.
    std::vector<double> offsets, deviations;
    if (ana) {
        for (auto it = rt.events.rbegin(); it != rt.events.rend() && static_cast<int>(offsets.size()) < std::max(1, rt.config.grade_events); ++it) {
            if (!it->av_offset_ms || it->grade == "invalid") continue;
            offsets.push_back(*it->av_offset_ms);
            deviations.push_back(it->deviation_ms.value_or(*it->av_offset_ms));
        }
    }
    os << "# TYPE mxl_avsync_av_offset_ms gauge\n";
    os << "mxl_avsync_av_offset_ms " << (offsets.empty() ? 0.0 : percentile(offsets, 0.5)) << "\n";
    os << "# TYPE mxl_avsync_av_offset_deviation_ms gauge\n";
    os << "mxl_avsync_av_offset_deviation_ms " << (deviations.empty() ? 0.0 : percentile(deviations, 0.5)) << "\n";
    os << "# TYPE mxl_avsync_av_offset_seconds histogram\n";
    {
        for (size_t i = 0; i < kAvOffsetBuckets.size(); ++i) {
            os << "mxl_avsync_av_offset_seconds_bucket{le=\"" << kAvOffsetBuckets[i] << "\"} " << rt.av_bucket[i] << "\n";
        }
        os << "mxl_avsync_av_offset_seconds_bucket{le=\"+Inf\"} " << rt.av_count << "\n";
        os << "mxl_avsync_av_offset_seconds_sum " << rt.av_sum_s << "\nmxl_avsync_av_offset_seconds_count " << rt.av_count << "\n";
    }
    {
        const char* essences[2] = {"video", "audio"};
        // Gauges: the median over the grade window (the last AVSYNC_GRADE_EVENTS events with a value),
        // NaN until there is one, so a missing latency never reads as 0.
        std::array<std::vector<double>, 2> recent, recent_u;
        if (ana) {
            for (auto it = rt.events.rbegin(); it != rt.events.rend(); ++it) {
                const std::optional<double>* v[2] = {&it->video_latency_abs_ms, &it->audio_latency_abs_ms};
                const std::optional<double>* u[2] = {&it->video_latency_abs_uncertainty_ms, &it->audio_latency_abs_uncertainty_ms};
                for (size_t e = 0; e < 2; ++e) {
                    if (v[e]->has_value() && static_cast<int>(recent[e].size()) < std::max(1, rt.config.grade_events)) {
                        recent[e].push_back(**v[e]);
                        recent_u[e].push_back(u[e]->value_or(0.0));
                    }
                }
                if (static_cast<int>(recent[0].size()) >= rt.config.grade_events && static_cast<int>(recent[1].size()) >= rt.config.grade_events) break;
            }
        }
        os << "# HELP mxl_avsync_latency_abs_ms Absolute latency (emission to arrival), median over the grade window; NaN without a source emit offset\n";
        os << "# TYPE mxl_avsync_latency_abs_ms gauge\n";
        for (size_t e = 0; e < 2; ++e) {
            os << "mxl_avsync_latency_abs_ms{essence=\"" << essences[e] << "\"} ";
            if (recent[e].empty()) os << "NaN\n"; else os << percentile(recent[e], 0.5) << "\n";
        }
        os << "# HELP mxl_avsync_latency_abs_uncertainty_ms Half-width of the absolute latency (median over the grade window); NaN without a value\n";
        os << "# TYPE mxl_avsync_latency_abs_uncertainty_ms gauge\n";
        for (size_t e = 0; e < 2; ++e) {
            os << "mxl_avsync_latency_abs_uncertainty_ms{essence=\"" << essences[e] << "\"} ";
            if (recent_u[e].empty()) os << "NaN\n"; else os << percentile(recent_u[e], 0.5) << "\n";
        }
        os << "# HELP mxl_avsync_latency_abs_seconds Absolute latency of every event with a value since start\n";
        os << "# TYPE mxl_avsync_latency_abs_seconds histogram\n";
        for (size_t e = 0; e < 2; ++e) {
            for (size_t i = 0; i < kAbsBuckets.size(); ++i) {
                os << "mxl_avsync_latency_abs_seconds_bucket{essence=\"" << essences[e] << "\",le=\"" << kAbsBuckets[i] << "\"} " << rt.abs_bucket[e][i] << "\n";
            }
            os << "mxl_avsync_latency_abs_seconds_bucket{essence=\"" << essences[e] << "\",le=\"+Inf\"} " << rt.abs_count[e] << "\n";
            os << "mxl_avsync_latency_abs_seconds_sum{essence=\"" << essences[e] << "\"} " << rt.abs_sum_s[e] << "\n";
            os << "mxl_avsync_latency_abs_seconds_count{essence=\"" << essences[e] << "\"} " << rt.abs_count[e] << "\n";
        }
        os << "# HELP mxl_avsync_emit_offset_mismatch_total Events whose chain latency was below 0 beyond its uncertainty (wrong source emit offset or clock)\n";
        os << "# TYPE mxl_avsync_emit_offset_mismatch_total counter\n";
        for (size_t e = 0; e < 2; ++e) {
            os << "mxl_avsync_emit_offset_mismatch_total{essence=\"" << essences[e] << "\"} " << rt.mismatch_total[e] << "\n";
        }
    }
    os << "# TYPE mxl_avsync_video_drops_total counter\n";
    os << "# TYPE mxl_avsync_video_duplicates_total counter\n";
    os << "mxl_avsync_video_drops_total 0\nmxl_avsync_video_duplicates_total 0\n";
    double correlation = 0;
    double level_dbfs = 0;
    if (ana) {
        for (auto it = rt.events.rbegin(); it != rt.events.rend(); ++it) {
            if (it->correlation) {
                correlation = *it->correlation;
            }
            if (it->audio_level_dbfs) {
                level_dbfs = *it->audio_level_dbfs;
            }
            if (it->correlation && it->audio_level_dbfs) {
                break;
            }
        }
    }
    os << "# TYPE mxl_avsync_audio_correlation gauge\n";
    os << "# TYPE mxl_avsync_audio_level_dbfs gauge\n";
    os << "mxl_avsync_audio_correlation " << correlation << "\nmxl_avsync_audio_level_dbfs " << level_dbfs << "\n";
    os << "# TYPE mxl_avsync_reference_sync gauge\n";
    for (const char* state : {"locked", "unlocked", "unknown"}) {
        const int on = ana && rt.clock_status.sync_state == state ? 1 : 0;
        os << "mxl_avsync_reference_sync{type=\"tai-ptp\",state=\"" << state << "\"} " << on << "\n";
    }
    os << "# TYPE mxl_avsync_clock_synchronized gauge\nmxl_avsync_clock_synchronized " << (rt.clock_synchronized ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_clock_esterror_seconds gauge\nmxl_avsync_clock_esterror_seconds " << rt.clock_esterror_s << "\n";
    os << "# TYPE mxl_avsync_clock_tai_offset_seconds gauge\nmxl_avsync_clock_tai_offset_seconds " << rt.clock_tai_offset_s << "\n";
    os << "# TYPE mxl_avsync_clock_source gauge\n";
    for (const char* source : {"kernel", "ptp4l", "url"}) {
        os << "mxl_avsync_clock_source{sync_source=\"" << source << "\"} "
           << (rt.clock_status.sync_source == source ? 1 : 0) << "\n";
    }
    os << "# TYPE mxl_avsync_ptp_gm_present gauge\nmxl_avsync_ptp_gm_present "
       << (rt.clock_status.gm_present ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_ptp_master_offset_seconds gauge\nmxl_avsync_ptp_master_offset_seconds "
       << static_cast<double>(rt.clock_status.master_offset_ns) / 1e9 << "\n";
    // Identity is locally formatted hex, never an arbitrary metric-label string.
    os << "# TYPE mxl_avsync_ptp_gm_info gauge\nmxl_avsync_ptp_gm_info{identity=\""
       << rt.clock_status.gm_identity << "\"} " << (rt.clock_status.gm_present ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_nmos_registry_up gauge\n";
    os << "mxl_avsync_nmos_registry_up " << (rt.nmos_registered ? 1 : 0) << "\n";
    os << "# TYPE mxl_avsync_nmos_activations_total counter\n";
    os << "mxl_avsync_nmos_activations_total " << rt.nmos_activations << "\n";
    return os.str();
}

#ifndef AVSYNC_WITH_NMOS
nlohmann::json nmos_node(const Config& config)
{
    const std::string node = uuid_v5("mxl-avsync/" + config.seed() + "/node");
    const std::string device = uuid_v5("mxl-avsync/" + config.seed() + "/device");
    const std::string host = config.nmos_host_address.empty() ? "127.0.0.1" : config.nmos_host_address;
    return {{"id", node}, {"version", "0:0"}, {"label", config.label()}, {"description", "mxl-avsync"},
        {"href", "http://" + host + ":" + std::to_string(config.nmos_port) + "/"},
        {"hostname", config.host_id}, {"api", {{"versions", {"v1.3"}}, {"endpoints", {{{"host", host}, {"port", config.nmos_port}, {"protocol", "http"}}}}}},
        {"caps", nlohmann::json::object()}, {"services", nlohmann::json::array()},
        {"clocks", {{{"name", "clk0"}, {"ref_type", "internal"}}}},
        {"interfaces", {{{"name", "eth0"}, {"chassis_id", nullptr}, {"port_id", nullptr}}}}};
    (void)device;
}
#endif

void install_web(HttpServer& http, Runtime& rt)
{
    http.add("GET", "/livez", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        const auto age = std::chrono::steady_clock::now() - rt.heartbeat;
        const bool media_live = rt.media_live;
        const bool heartbeat_ok = g_stop || age < std::chrono::seconds(5);
        const std::string stalled = stalled_threads(rt);
        const bool ok = heartbeat_ok && media_live && stalled.empty();
        nlohmann::json body = {{"status", ok ? "ok" : (media_live ? "stale" : "domain")}};
        if (!stalled.empty()) body["reason"] = "media thread has not moved for 10 s: " + stalled;
        return json_response(body, ok ? 200 : 503);
    });
    http.add("GET", "/readyz", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        const bool want_registry = rt.config.nmos_enable && !rt.config.nmos_registry_address.empty();
        // Controllers may wait for deployment readiness before connecting receivers.
        // Route and signal health belong in status/metrics, outside this gate.
        const bool process_up = !g_stop && rt.media_live
            && std::chrono::steady_clock::now() - rt.heartbeat < std::chrono::seconds(5) && stalled_threads(rt).empty();
        bool outputs_created = !rt.video_flow.empty() && !rt.audio_flow.empty();
        if (rt.config.role == "analyzer") {
#ifdef AVSYNC_WITH_MXL
            outputs_created = !rt.result_wanted || !rt.result_flow.empty();
#else
            outputs_created = true;
#endif
        }
#ifdef AVSYNC_WITH_MXL
        for (const size_t port : sender_ports(rt)) { // a sender that is off has no flow
            outputs_created = outputs_created && (rt.outputs[port].open || !sender_enabled(static_cast<SenderPort>(port)));
        }
#endif
        const char* reason = !process_up ? "stopping, or the media engine does not run"
            : !outputs_created ? "output flows not created"
            : want_registry && !rt.nmos_was_registered ? "not registered in the NMOS registry yet"
                                                       : "";
        const bool ok = *reason == '\0';
        nlohmann::json body = {{"ready", ok}, {"role", rt.config.role}, {"nmos_registered", rt.nmos_registered}};
        if (!ok) body["reason"] = reason;
        return json_response(body, ok ? 200 : 503);
    });
    http.add("GET", "/metrics", [&](const HttpRequest&) {
        return HttpResponse{200, "text/plain; version=0.0.4", metrics_text(rt), {}};
    });
    http.add("GET", "/api/v1/info", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response({{"version", kAppVersion}, {"core_version", kCoreVersion}, {"mxl_revision", kMxlRevision},
            {"role", rt.config.role}, {"label", rt.config.label()}});
    });
    http.add("GET", "/api/v1/status", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response({{"role", rt.config.role}, {"stopped", rt.stopped}, {"media_ready", rt.media_ready},
            {"timecode_packets_skipped", rt.timecode_skipped}, {"input_state", rt.input_state}, {"detail", rt.media_detail},
            {"nmos_enable", rt.config.nmos_enable}, {"nmos_port", rt.config.nmos_port}, {"nmos_registered", rt.nmos_registered},
            {"audio_enable", rt.config.audio_enable}, {"video_flow", rt.video_flow}, {"audio_flow", rt.audio_flow},
            {"result_flow", rt.result_flow}, {"result_domain", rt.result_domain}, {"senders", senders_json(rt)},
            {"width", rt.frame_width}, {"height", rt.frame_height}, {"grain_rows", rt.grain_rows},
            {"interlaced", rt.interlaced_flow}, {"video_rate_fps", rt.frame_rate_fps}, {"signal", signal_json(rt)},
            {"ptp", clock_status_json(rt)}, {rt.config.role == "generator" ? "emit_offsets" : "source_emit_offsets",
                rt.config.role == "generator" ? emit_offsets_json(rt) : source_emit_json(rt)}});
    });
    auto preview_response = [](const std::string& slot) {
#ifdef AVSYNC_WITH_MXL
        std::vector<uint8_t> jpeg;
        if (preview_jpeg(slot, &jpeg)) {
            return HttpResponse{200, "image/jpeg", std::string(jpeg.begin(), jpeg.end()), {{"Cache-Control", "no-store"}}};
        }
#else
        (void)slot;
#endif
        return json_response({{"error", "no frame yet"}}, 404);
    };
    http.add("GET", "/api/v1/preview/input.jpg", [&](const HttpRequest&) { return preview_response("input"); });
    http.add("GET", "/api/v1/preview/generated.jpg", [&](const HttpRequest&) { return preview_response("generated"); });
    http.add("GET", "/statusz", [&](const HttpRequest& request) {
        return http_status_alias(rt);
        (void)request;
    });
    http.add("GET", "/api/v1/generator", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        if (rt.config.role != "generator") return json_response({{"error", "not a generator"}}, 404);
        return json_response({{"offset_ms", rt.config.offset_ms}, {"level_dbfs", rt.config.chirp_level_dbfs}, {"muted", !rt.config.audio_enable},
            {"stopped", rt.stopped}, {"title", rt.config.title}, {"source", rt.config.source}, {"subtitle", rt.config.subtitle},
            {"notes", rt.config.notes}, {"test_id", rt.config.effective_test_id()},
            {"timing_reference", rt.config.audio_timecode == "legacy" ? "centre" : "start"}, {"marker", rt.config.audio_timecode == "legacy" ? "toggle" : "flash"}, {"audio_timecode", rt.config.audio_timecode}, {"event_rate", rt.config.event_rate}, {"format", rt.config.video_format},
            {"pattern", rt.config.pattern}, {"source_image", !rt.source_image_path.empty()}, {"source_image_frames", rt.source_image_frames}});
    });
    http.add("PATCH", "/api/v1/generator", [&](const HttpRequest& request) {
        std::lock_guard lock(rt.mu);
        if (rt.config.role != "generator") return json_response({{"error", "not a generator"}}, 404);
        auto body = parse_json(request.body.empty() ? "{}" : request.body);
        nlohmann::json flat = nlohmann::json::object();
        if (body.contains("offset_ms")) flat["AVSYNC_AV_OFFSET_MS"] = std::to_string(body["offset_ms"].get<double>());
        if (body.contains("level_dbfs")) flat["AVSYNC_CHIRP_LEVEL_DBFS"] = std::to_string(body["level_dbfs"].get<double>());
        if (body.contains("title")) flat["AVSYNC_TITLE"] = body["title"];
        if (body.contains("source")) {
            if (!body["source"].is_string() || body["source"].get<std::string>().size() > 80) {
                return json_response({{"error", "source must be at most 80 characters"}}, 400);
            }
            flat["AVSYNC_SOURCE"] = body["source"];
        }
        if (body.contains("subtitle")) {
            if (!body["subtitle"].is_string() || body["subtitle"].get<std::string>().size() > 80) {
                return json_response({{"error", "subtitle must be at most 80 characters"}}, 400);
            }
            flat["AVSYNC_SUBTITLE"] = body["subtitle"];
        }
        if (body.contains("muted")) flat["AVSYNC_AUDIO_ENABLE"] = body["muted"].get<bool>() ? "false" : "true";
        if (body.contains("audio_timecode")) flat["AVSYNC_AUDIO_TIMECODE"] = body["audio_timecode"].get<std::string>();
        if (body.contains("event_rate")) flat["AVSYNC_EVENT_RATE"] = std::to_string(body["event_rate"].get<int>());
        if (body.contains("pattern")) flat["AVSYNC_PATTERN"] = body["pattern"].get<std::string>();
        try {
            apply_settings(rt.config, flat, nullptr);
        } catch (const std::exception& ex) {
            return json_response({{"error", ex.what()}}, 400);
        }
        return json_response({{"ok", true}, {"offset_ms", rt.config.offset_ms}, {"muted", !rt.config.audio_enable},
            {"source", rt.config.source}, {"subtitle", rt.config.subtitle}});
    });
    http.add("POST", "/api/v1/generator/source-image", [&](const HttpRequest& request) {
        // Decode outside rt.mu (the generator takes it every frame); lock only to swap the result.
        std::string role;
        std::filesystem::path dir;
        {
            std::lock_guard lock(rt.mu);
            role = rt.config.role;
            dir = rt.config.state_dir;
        }
        if (role != "generator") return json_response({{"error", "not a generator"}}, 404);
        const std::string& body = request.body;
        if (body.size() > kSourceImageMaxFileBytes) {
            return json_response({{"error", "source image file is larger than " + std::to_string(kSourceImageMaxFileBytes >> 20) + " MiB"}}, 413);
        }
        std::string ext;
        std::string type;
        if (body.size() >= 8 && static_cast<unsigned char>(body[0]) == 0x89 && body.compare(1, 3, "PNG") == 0) {
            ext = ".png";
            type = "image/png";
        } else if (body.size() >= 6 && (body.compare(0, 6, "GIF87a") == 0 || body.compare(0, 6, "GIF89a") == 0)) {
            ext = ".gif";
            type = "image/gif";
        } else {
            return json_response({{"error", "source image must be a PNG or a GIF"}}, 415);
        }
        std::lock_guard upload(rt.source_upload_mu); // one upload at a time; never blocks the generator
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / ("source-ident" + ext);
        const auto temp = dir / ("source-ident.upload" + ext);
        {
            if (!write_synced(temp.string(), body)) {
                std::filesystem::remove(temp, ec);
                return json_response({{"error", "could not store source image"}}, 500);
            }
        }
        auto clip = std::make_shared<SourceClip>();
        std::string error;
        if (!clip->load(temp.string(), error)) {
            std::filesystem::remove(temp, ec);
            return json_response({{"error", error}}, clip->over_limit ? 413 : 400);
        }
        std::filesystem::rename(temp, path, ec);
        if (ec) {
            std::filesystem::remove(temp, ec);
            return json_response({{"error", "could not store source image"}}, 500);
        }
        std::filesystem::remove(dir / (ext == ".png" ? "source-ident.gif" : "source-ident.png"), ec);
        const int frames = static_cast<int>(clip->frames.size());
        {
            std::lock_guard lock(rt.mu);
            rt.source_image_path = path.string();
            rt.source_image_frames = frames;
            rt.source_clip = std::move(clip);
        }
        return json_response({{"ok", true}, {"frames", frames}, {"content_type", type}});
    });
    http.add("GET", "/api/v1/generator/source-image", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        if (rt.config.role != "generator") return json_response({{"error", "not a generator"}}, 404);
        if (rt.source_image_path.empty() || !std::filesystem::exists(rt.source_image_path)) {
            return json_response({{"error", "no source image"}}, 404);
        }
        const bool gif = rt.source_image_path.size() >= 4 && rt.source_image_path.compare(rt.source_image_path.size() - 4, 4, ".gif") == 0;
        return HttpResponse{200, gif ? "image/gif" : "image/png", read_binary(rt.source_image_path), {}};
    });
    http.add("POST", "/api/v1/generator/stop", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        rt.stopped = true;
        return json_response({{"stopped", true}});
    });
    http.add("POST", "/api/v1/generator/start", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        rt.stopped = false;
        return json_response({{"stopped", false}});
    });
    http.add("GET", "/api/v1/measurement", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        GradeWindows windows{rt.config.pass_min_ms, rt.config.pass_max_ms, rt.config.warn_min_ms, rt.config.warn_max_ms};
        const double now_ms = measurement_now_ms();
        const std::string grade = current_grade(rt.events, rt.config.grade_events, windows, now_ms, rt.config.stale_s);
        const Measurement* last = nullptr;
        for (auto it = rt.events.rbegin(); it != rt.events.rend(); ++it) {
            if (it->av_offset_ms && it->grade != "invalid") {
                last = &(*it);
                break;
            }
        }
        nlohmann::json body = {{"grade", grade}, {"sentence", "no measurement"}, {"input_state", rt.input_state}, {"events", rt.events.size()}};
        if (last != nullptr) {
            const double age_ms = now_ms - last->video_time_ms;
            body["age_ms"] = age_ms;
            body["offset_ms"] = *last->av_offset_ms;
            if (last->sender_calibration_ms) {
                // AVS4: offset_ms has the sender's own output offset subtracted; raw is as measured.
                body["raw_offset_ms"] = *last->raw_av_offset_ms;
                body["sender_calibration_ms"] = *last->sender_calibration_ms;
            }
            if (grade == "invalid") {
                std::ostringstream sentence;
                sentence.setf(std::ios::fixed);
                sentence.precision(1);
                sentence << "last event " << (age_ms / 1000.0) << " s ago";
                body["sentence"] = sentence.str();
            } else {
                body["sentence"] = describe_offset(*last->av_offset_ms).sentence;
            }
            if (!last->reason.empty()) {
                body["reason"] = last->reason;
            }
            body["latency_estimated"] = last->latency_estimated;
            if (last->latency_estimated) body["source_reference"] = "phone-utc-scheduled-output";
            if (last->video_latency_ms) {
                body["video_latency_ms"] = *last->video_latency_ms;
            }
            if (last->audio_latency_ms) {
                body["audio_latency_ms"] = *last->audio_latency_ms;
            }
            body["av_sync_ms"] = *last->av_offset_ms;
            if (last->video_latency_ms) body["video_arrival_vs_timestamp_ms"] = *last->video_latency_ms;
            if (last->audio_latency_ms) body["audio_arrival_vs_timestamp_ms"] = *last->audio_latency_ms;
            if (last->video_chain_latency_ms) body["video_chain_latency_ms"] = *last->video_chain_latency_ms;
            if (last->audio_chain_latency_ms) body["audio_chain_latency_ms"] = *last->audio_chain_latency_ms;
            if (last->video_latency_abs_ms) {
                body["video_latency_abs_ms"] = *last->video_latency_abs_ms;
                body["video_latency_abs_uncertainty_ms"] = *last->video_latency_abs_uncertainty_ms;
            }
            if (last->audio_latency_abs_ms) {
                body["audio_latency_abs_ms"] = *last->audio_latency_abs_ms;
                body["audio_latency_abs_uncertainty_ms"] = *last->audio_latency_abs_uncertainty_ms;
            }
            if (last->video_latency_abs_ms || last->audio_latency_abs_ms) {
                body["latency_abs_clock_accuracy_known"] = last->latency_abs_clock_accuracy_known;
            }
            body["emit_offset_mismatch"] = std::find(last->flags.begin(), last->flags.end(), "emit_offset_mismatch") != last->flags.end();
        }
        body["source_emit_offsets"] = source_emit_json(rt);
        body["clock"] = clock_brief_json(rt);
        const auto effective = effective_emit(rt);
        body["latency_basis"] = effective.video_ms || effective.audio_ms ? "absolute" : "relative to the source timestamp";
        body["labels"] = {{"av_sync_ms", kAvSyncLabel}, {"arrival_vs_timestamp", kArrivalLabel}, {"arrival_vs_timestamp_note", kArrivalNote},
            {"chain_latency", kChainLabel}, {"latency_abs", kAbsLabel}, {"latency_relative", kRelativeLabel}};
        return json_response(body);
    });
    http.add("GET", "/api/v1/events", [&](const HttpRequest& request) {
        std::lock_guard lock(rt.mu);
        const auto query = query_map(request.query);
        uint64_t since = query.count("since") ? std::strtoull(query.at("since").c_str(), nullptr, 10) : 0;
        int limit = query.count("limit") ? std::atoi(query.at("limit").c_str()) : 100;
        if (limit < 1) {
            limit = 1;
        }
        nlohmann::json list = nlohmann::json::array();
        for (auto it = rt.events.rbegin(); it != rt.events.rend() && static_cast<int>(list.size()) < limit; ++it) {
            if (it->seq < since) {
                continue;
            }
            list.push_back(measurement_to_json(*it));
        }
        return json_response({{"events", list}, {"total", rt.events.size()}});
    });
    http.add("GET", "/api/v1/statistics", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        const auto bundle = compute_stats(rt.events);
        return json_response({{"window", statistics_to_json(bundle.offset)}, {"since_start", statistics_to_json(bundle.offset)}});
    });
    http.add("POST", "/api/v1/statistics/reset", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        rt.events.clear();
        ++rt.events_epoch;
        return json_response({{"epoch", rt.events_epoch}});
    });
    http.add("GET", "/api/v1/grading", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response({{"pass_min_ms", rt.config.pass_min_ms}, {"pass_max_ms", rt.config.pass_max_ms},
            {"warn_min_ms", rt.config.warn_min_ms}, {"warn_max_ms", rt.config.warn_max_ms}, {"grade_events", rt.config.grade_events}});
    });
    http.add("PATCH", "/api/v1/grading", [&](const HttpRequest& request) {
        auto body = parse_json(request.body.empty() ? "{}" : request.body);
        nlohmann::json flat = nlohmann::json::object();
        auto put = [&](const char* json_key, const char* env_key) {
            if (body.contains(json_key)) flat[env_key] = std::to_string(body[json_key].get<double>());
        };
        put("pass_min_ms", "AVSYNC_PASS_MIN_MS");
        put("pass_max_ms", "AVSYNC_PASS_MAX_MS");
        put("warn_min_ms", "AVSYNC_WARN_MIN_MS");
        put("warn_max_ms", "AVSYNC_WARN_MAX_MS");
        if (body.contains("grade_events")) flat["AVSYNC_GRADE_EVENTS"] = std::to_string(body["grade_events"].get<int>());
        std::lock_guard lock(rt.mu);
        try {
            apply_settings(rt.config, flat, nullptr);
        } catch (const std::exception& ex) {
            return json_response({{"error", ex.what()}}, 400);
        }
        return json_response({{"ok", true}});
    });
    http.add("GET", "/api/v1/config", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        std::string env_set;
        for (const auto& entry : rt.config.from_env) {
            if (!env_set.empty()) {
                env_set += ",";
            }
            env_set += entry.first;
        }
        const auto settings = config_settings(rt.config);
        std::string live_keys;
        for (auto it = settings.begin(); it != settings.end(); ++it) {
            if (!is_live_key(it.key())) continue;
            if (!live_keys.empty()) live_keys += ",";
            live_keys += it.key();
        }
        auto response = json_response(settings);
        response.headers["X-Env-Set"] = env_set;
        response.headers["X-Live-Keys"] = live_keys;
        return response;
    });
    http.add("PUT", "/api/v1/config", [&](const HttpRequest& request) {
        auto body = parse_json(request.body.empty() ? "{}" : request.body);
        std::vector<std::string> restart;
        std::lock_guard lock(rt.mu);
        for (auto it = body.begin(); it != body.end(); ++it) {
            if (is_restart_key(it.key())) restart.push_back(it.key());
        }
        try {
            apply_settings(rt.config, body, nullptr);
        } catch (const std::exception& ex) {
            return json_response({{"error", ex.what()}}, 400);
        }
        return json_response({{"ok", true}, {"restart_required", restart}});
    });
    http.add("GET", "/api/v1/config/export", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response({{"version", 1}, {"secrets", false}, {"settings", config_settings(rt.config)}, {"routes", nlohmann::json::object()}});
    });
    http.add("POST", "/api/v1/config/import", [&](const HttpRequest& request) {
        auto body = parse_json(request.body.empty() ? "{}" : request.body);
        std::vector<std::string> skipped;
        std::lock_guard lock(rt.mu);
        try {
            apply_settings(rt.config, body.contains("settings") ? body["settings"] : body, &skipped);
        } catch (const std::exception& ex) {
            return json_response({{"error", ex.what()}}, 400);
        }
        return json_response({{"ok", true}, {"skipped", skipped}});
    });
    http.add("GET", "/api/v1/config/env", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        std::ostringstream os;
        const auto settings = config_settings(rt.config);
        for (auto it = settings.begin(); it != settings.end(); ++it) {
            os << it.key() << "=" << it.value().get<std::string>() << "\n";
        }
        return HttpResponse{200, "text/plain", os.str(), {}};
    });
    http.add("POST", "/api/v1/merge", [&](const HttpRequest& request) {
        try {
            const auto body = parse_json(request.body.empty() ? "{}" : request.body);
            if (!body.contains("source") || !body.contains("destination")) {
                return json_response({{"error", "source and destination results are required"}}, 400);
            }
            return json_response(merge_result_documents(body["source"], body["destination"]));
        } catch (const std::exception& ex) {
            return json_response({{"error", ex.what()}}, 400);
        }
    });
    http.add("GET", "/api/v1/paths", [&](const HttpRequest&) {
        nlohmann::json list = nlohmann::json::array();
        for (const auto& path : stage_paths()) {
            list.push_back({{"id", path.id}, {"stage", path.stage}, {"runnable_here", path.runnable_here}, {"detail", path.detail}});
        }
        return json_response(list);
    });
    http.add("GET", "/api/v1/events/ws", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        nlohmann::json hello = {{"type", "state"}, {"role", rt.config.role}, {"grade", "invalid"}};
        return HttpResponse{101, "application/json", hello.dump(), {}};
    });
    http.add("GET", "/widgets", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        nlohmann::json list = nlohmann::json::array();
        if (rt.config.role == "analyzer") {
            list.push_back({{"id", "avsync"}, {"title", "AV sync"}, {"version", kAppVersion}, {"min_size", {{"w", 240}, {"h", 120}}},
                {"min_width", 240}, {"min_height", 120},
                {"params", {{"type", "object"}, {"properties", {{"latency", {{"type", "boolean"}, {"default", true}}}, {"trend", {{"type", "boolean"}, {"default", true}}}}}}}});
        } else {
            list.push_back({{"id", "generator"}, {"title", "Test signal"}, {"version", kAppVersion}, {"min_size", {{"w", 240}, {"h", 80}}},
                {"min_width", 240}, {"min_height", 80}, {"params", {{"type", "object"}, {"properties", nlohmann::json::object()}}}});
        }
        return json_response(list);
    });
    http.add("GET", "/widget/avsync", [&](const HttpRequest& request) {
        const auto query = query_map(request.query);
        for (const auto& [key, value] : query) {
            if (key != "latency" && key != "trend") return json_response({{"error", "bad parameter"}}, 400);
            if (value != "true" && value != "false" && value != "1" && value != "0" && !value.empty()) {
                return json_response({{"error", "bad parameter"}}, 400);
            }
        }
        std::lock_guard lock(rt.mu);
        const auto off = [](const std::map<std::string, std::string>& query, const char* key) {
            return query.count(key) && (query.at(key) == "false" || query.at(key) == "0");
        };
        const std::string html = widget_html(rt, "avsync", !off(query, "latency"), !off(query, "trend"));
        return HttpResponse{200, "text/html; charset=utf-8", html, widget_headers(rt.config)};
    });
    http.add("GET", "/widget/generator", [&](const HttpRequest& request) {
        if (!request.query.empty()) return json_response({{"error", "bad parameter"}}, 400);
        std::lock_guard lock(rt.mu);
        return HttpResponse{200, "text/html; charset=utf-8", widget_html(rt, "generator", false, false), widget_headers(rt.config)};
    });
    http.add("GET", "/widget/*", [&](const HttpRequest&) { return json_response({{"error", "unknown widget"}}, 404); });
    http.add("GET", "/", [&](const HttpRequest&) {
        const auto path = std::filesystem::path(web_root()) / "index.html";
        if (!std::filesystem::exists(path)) return json_response({{"error", "ui missing"}}, 404);
        return HttpResponse{200, "text/html; charset=utf-8", read_file(path), {}};
    });
    http.add("GET", "/icon.png", [](const HttpRequest&) { return icon_png("icon.png"); });
    http.add("GET", "/favicon-32.png", [](const HttpRequest&) { return icon_png("favicon-32.png"); });
    http.add("GET", "/apple-touch-icon.png", [](const HttpRequest&) { return icon_png("apple-touch-icon.png"); });
    http.add("GET", "/vendor/vue.global.prod.js", [&](const HttpRequest&) {
        const auto path = std::filesystem::path(web_root()) / "vendor" / "vue.global.prod.js";
        return HttpResponse{200, "text/javascript", read_file(path), {}};
    });
}

HttpResponse http_status_alias(Runtime& rt)
{
    std::lock_guard lock(rt.mu);
    return json_response({{"role", rt.config.role}, {"stopped", rt.stopped}, {"media_ready", rt.media_ready},
        {"timecode_packets_skipped", rt.timecode_skipped}, {"input_state", rt.input_state}, {"detail", rt.media_detail}, {"ptp", clock_status_json(rt)}});
}

std::map<std::string, std::string> widget_headers(const Config& config)
{
    return {{"Content-Security-Policy", "frame-ancestors " + config.widget_frame_ancestors},
        {"Access-Control-Allow-Origin", "*"}};
}

std::string widget_html(Runtime& rt, const std::string& id, bool latency, bool trend)
{
    const bool avsync = id == "avsync";
    std::ostringstream html;
    html << "<!DOCTYPE html><html><head><meta charset=\"utf-8\"/>"
            "<style>html,body{margin:0;height:100%;font:14px/1.3 ui-sans-serif,sans-serif}"
            "body{background:#6b7280;color:#fff}.band{min-height:100%;padding:8px 10px;box-sizing:border-box}"
            ".offset{font-size:28px;font-weight:700}canvas{width:100%;height:36px;display:block}"
            "button{margin-right:6px}</style></head><body><div class=\"band\" id=\"root\">"
            "<div id=\"view\"></div><canvas id=\"trend\"></canvas></div><script>"
            "const kind=" << (avsync ? "\"avsync\"" : "\"generator\"") << ";"
            "const latency=" << (latency ? "true" : "false") << ";"
            "const trend=" << (trend ? "true" : "false") << ";"
            "function post(message){parent.postMessage(message,'*');}"
            "post({type:'widget-ready',id:kind});"
            "const height=kind==='avsync'?120:80;post({type:'widget-size',w:240,h:height,width:240,height:height});"
            "const colours={pass:'#1f8a4c',warn:'#d9822b',fail:'#c4392a',invalid:'#6b7280'};"
            "async function tick(){"
            "if(kind==='generator'){"
            "const g=await (await fetch('/api/v1/generator')).json();"
            "const banner=(!g.muted&&!g.stopped)?'<b>TEST SIGNAL ACTIVE</b>':'';"
            "document.getElementById('view').innerHTML=banner+'<div class=\"offset\">offset '+g.offset_ms+' ms</div>'"
            "+'<button id=\"mute\">'+(g.muted?'Unmute':'Mute')+'</button><button id=\"stop\">'+(g.stopped?'Start':'Stop')+'</button>';"
            "document.getElementById('trend').style.display='none';"
            "document.getElementById('mute').onclick=async()=>{await fetch('/api/v1/generator',{method:'PATCH',headers:{'Content-Type':'application/json'},body:JSON.stringify({muted:!g.muted})});tick();};"
            "document.getElementById('stop').onclick=async()=>{await fetch(g.stopped?'/api/v1/generator/start':'/api/v1/generator/stop',{method:'POST'});tick();};"
            "return;}"
            "const m=await (await fetch('/api/v1/measurement')).json();"
            "const grade=m.grade||'invalid';"
            "document.body.style.background=colours[grade]||colours.invalid;"
            "let line=grade==='invalid'?'<div>'+(m.sentence||m.reason||'no measurement')+'</div>':'<div class=\"offset\">'+(m.sentence||'')+'</div>';"
            "if(latency&&grade!=='invalid'&&(m.video_latency_ms!=null||m.audio_latency_ms!=null)){"
            "const f=v=>v==null?'–':Number(v).toFixed(1);const abs=m.video_latency_abs_ms!=null||m.audio_latency_abs_ms!=null;"
            "const pm=(v,u)=>v==null?'–':f(v)+'±'+f(u);const clk=m.clock?(m.clock.source+(m.clock.accuracy_ms==null?', accuracy unknown':'')):'';"
            "line+='<div>'+(m.latency_estimated?'estimated video '+f(m.video_latency_ms)+' ms · audio '+f(m.audio_latency_ms)+' ms'"
            ":abs?'latency video '+pm(m.video_latency_abs_ms,m.video_latency_abs_uncertainty_ms)+' ms · audio '+pm(m.audio_latency_abs_ms,m.audio_latency_abs_uncertainty_ms)+' ms ('+clk+')'"
            ":'latency relative to the source timestamp')+'</div>';}"
            "document.getElementById('view').innerHTML=line;"
            "const canvas=document.getElementById('trend');"
            "if(!trend||grade==='invalid'){canvas.style.display='none';return;}"
            "canvas.style.display='block';"
            "const stats=await (await fetch('/api/v1/statistics')).json();"
            "const series=((stats.window&&stats.window.series)||[]).slice(-120);"
            "const ctx=canvas.getContext('2d');"
            "const w=canvas.width=canvas.clientWidth||240;const h=canvas.height=36;"
            "ctx.clearRect(0,0,w,h);ctx.strokeStyle='#fff';ctx.beginPath();"
            "series.forEach((value,index)=>{const x=series.length<2?0:index*(w-1)/(series.length-1);"
            "const y=h/2-Math.max(-40,Math.min(40,value))/40*(h/2-2);if(index===0)ctx.moveTo(x,y);else ctx.lineTo(x,y);});"
            "ctx.stroke();}"
            "tick();setInterval(tick,1000);"
            "</script></body></html>";
    (void)rt;
    return html.str();
}

#ifndef AVSYNC_WITH_NMOS
void install_nmos(HttpServer& http, Runtime& rt)
{
    http.add("GET", "/", [&](const HttpRequest&) {
        return json_response({{"api", {{"versions", {"v1.3"}}}}, {"connection", {{"versions", {"v1.1"}}}}});
    });
    http.add("GET", "/x-nmos/node/v1.3/self", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response(nmos_node(rt.config));
    });
    http.add("GET", "/x-nmos/node/v1.3/", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        const std::string host = rt.config.nmos_host_address.empty() ? "127.0.0.1" : rt.config.nmos_host_address;
        const std::string base = "http://" + host + ":" + std::to_string(rt.config.nmos_port) + "/x-nmos/node/v1.3/";
        return json_response(nlohmann::json::array({base + "self/", base + "devices/", base + "sources/", base + "flows/", base + "senders/", base + "receivers/"}));
    });
    auto resources = [&](const std::string& kind) {
        return [&, kind](const HttpRequest&) {
            std::lock_guard lock(rt.mu);
            const bool gen = rt.config.role == "generator";
            const std::string device = uuid_v5("mxl-avsync/" + rt.config.seed() + "/device");
            const std::string video_flow = uuid_v5("mxl-avsync/" + rt.config.seed() + "/flow/video/" + rt.config.video_format);
            const std::string audio_flow = uuid_v5("mxl-avsync/" + rt.config.seed() + "/flow/audio");
            nlohmann::json tags = {{"urn:x-nmos:tag:grouphint/v1.0", {gen ? "AVSync Test:Video" : "AVSync In:Video"}},
                {"urn:x-mxl:tag:test-signal/v1.0", {"mxl-avsync"}}};
            if (kind == "devices") {
                return json_response(nlohmann::json::array(
                    {{{"id", device}, {"label", rt.config.label() + (gen ? " avsync generator" : " avsync analyzer")}, {"node_id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/node")},
                        {"tags", tags}}}));
            }
            if (kind == "senders" && gen) {
                return json_response(nlohmann::json::array({{{"id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/sender/video")},
                                                                {"label", "AVSync Test Video"}, {"flow_id", video_flow},
                                                                {"transport", "urn:x-nmos:transport:mxl"}, {"device_id", device}, {"tags", tags}},
                    {{"id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/sender/audio")}, {"label", "AVSync Test Audio"}, {"flow_id", audio_flow},
                        {"transport", "urn:x-nmos:transport:mxl"}, {"device_id", device}, {"tags", tags}}}));
            }
            if (kind == "flows" && gen) {
                return json_response(nlohmann::json::array(
                    {{{"id", video_flow}, {"label", "AVSync Test Video"}, {"format", "urn:x-nmos:format:video"}, {"media_type", "video/v210"},
                         {"description", "TEST SIGNAL — AV sync"}, {"tags", tags}},
                        {{"id", audio_flow}, {"label", "AVSync Test Audio"}, {"format", "urn:x-nmos:format:audio"}, {"media_type", "audio/float32"},
                            {"tags", tags}}}));
            }
            if (kind == "receivers" && !gen) {
                return json_response(nlohmann::json::array({{{"id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/receiver/video")},
                                                                {"label", "AVSync In Video"}, {"transport", "urn:x-nmos:transport:mxl"},
                                                                {"format", "urn:x-nmos:format:video"}},
                    {{"id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/receiver/audio")}, {"label", "AVSync In Audio"},
                        {"transport", "urn:x-nmos:transport:mxl"}, {"format", "urn:x-nmos:format:audio"}}}));
            }
            return json_response(nlohmann::json::array());
        };
    };
    http.add("GET", "/x-nmos/node/v1.3/devices/", resources("devices"));
    http.add("GET", "/x-nmos/node/v1.3/sources/", resources("sources"));
    http.add("GET", "/x-nmos/node/v1.3/flows/", resources("flows"));
    http.add("GET", "/x-nmos/node/v1.3/senders/", resources("senders"));
    http.add("GET", "/x-nmos/node/v1.3/receivers/", resources("receivers"));
    http.add("GET", "/x-nmos/connection/v1.1/single/senders/*", [&](const HttpRequest& request) {
        std::lock_guard lock(rt.mu);
        const bool active = request.path.find("/active") != std::string::npos;
        return json_response({{"master_enable", !rt.stopped}, {"activation", {{"mode", active ? "activate_immediate" : nullptr}}},
            {"transport_params", {{{"mxl_domain_id", rt.config.mxl_output_domain_id}, {"mxl_flow_id", uuid_v5("mxl-avsync/" + rt.config.seed() + "/flow/video/" + rt.config.video_format)}}}}});
    });
    http.add("PATCH", "/x-nmos/connection/v1.1/single/receivers/*", [&](const HttpRequest& request) {
        auto body = parse_json(request.body.empty() ? "{}" : request.body);
        std::lock_guard lock(rt.mu);
        if (body.contains("master_enable") && body["master_enable"].is_boolean() && !body["master_enable"].get<bool>()) {
            rt.input_state = "not_routed";
        } else if (body.contains("transport_params")) {
            rt.input_state = "waiting";
        }
        return json_response({{"master_enable", rt.input_state != "not_routed"}, {"transport_params", body.value("transport_params", nlohmann::json::array())}});
    });
    http.add("GET", "/x-nmos/connection/v1.1/single/receivers/*", [&](const HttpRequest&) {
        std::lock_guard lock(rt.mu);
        return json_response({{"master_enable", rt.input_state != "not_routed"},
            {"transport_params", {{{"mxl_domain_id", nullptr}, {"mxl_flow_id", nullptr}}}}});
    });
}
#endif

} // namespace

int run_service(Config config)
{
    Runtime rt;
    rt.config = std::move(config);
    rt.result_wanted = rt.config.result_enable;
    rt.input_state = rt.config.role == "analyzer" ? "not_routed" : "running";
    if (rt.config.role == "generator") {
        // A picture uploaded before a restart stays in the state directory; draw it again.
        for (const char* name : {"source-ident.png", "source-ident.gif"}) {
            const auto path = std::filesystem::path(rt.config.state_dir) / name;
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) continue;
            auto clip = std::make_shared<SourceClip>();
            std::string error;
            if (clip->load(path.string(), error)) {
                rt.source_image_path = path.string();
                rt.source_image_frames = static_cast<int>(clip->frames.size());
                rt.source_clip = std::move(clip);
                break;
            }
            // Skip a broken or oversized stored picture instead of failing the start.
            std::cerr << nlohmann::json{{"level", "warn"}, {"event", "source_image_skipped"},
                {"path", path.string()}, {"reason", error}}.dump() << std::endl;
        }
    }
#ifdef AVSYNC_WITH_MXL
    if (rt.config.mxl_output_domain_id_given && !sender_ports(rt).empty()) {
        const std::string have = output_domain_id(rt.config.mxl_output_domain_dir);
        if (!have.empty() && have != rt.config.mxl_output_domain_id) {
            throw ConfigError("MXL_OUTPUT_DOMAIN_ID is " + rt.config.mxl_output_domain_id + ", but the domain in " + rt.config.mxl_output_domain_dir
                + " (MXL_OUTPUT_DOMAIN_DIR) has the id " + have + "; nothing was written there");
        }
    }
#endif
    // Without NMOS nobody could switch a sender on again, so all are on.
    if (rt.config.nmos_enable && !load_senders(rt.config.state_dir)) {
        std::cerr << nlohmann::json{{"level", "warn"}, {"event", "sender_state_ignored"}, {"path", rt.config.state_dir + "/senders.json"},
            {"reason", "not readable as JSON"}}.dump() << std::endl;
    }
    if (rt.config.nmos_enable && rt.config.role == "analyzer" && !load_routes(rt.config.state_dir)) {
        std::cerr << nlohmann::json{{"level", "warn"}, {"event", "route_state_ignored"}, {"path", rt.config.state_dir + "/routes.json"},
            {"reason", "not a list of connections"}}.dump() << std::endl;
    }
    if (rt.config.nmos_enable && rt.config.nmos_host_address.empty()) {
        auto found = host_addresses();
        const bool none = found.empty();
        if (none) found.push_back({"127.0.0.1", "lo"});
        nlohmann::json interfaces = nlohmann::json::array();
        for (const auto& item : found) {
            rt.config.nmos_host_addresses.push_back(item.address);
            interfaces.push_back(item.interface);
        }
        rt.config.nmos_host_address = found.front().address;
        std::cerr << nlohmann::json{{"level", none ? "warn" : "info"}, {"event", "nmos_host_address"}, {"addresses", rt.config.nmos_host_addresses}, {"interfaces", interfaces},
            {"reason", none ? "NMOS_HOST_ADDRESS is not set and the host has no address of its own" : "NMOS_HOST_ADDRESS is not set: all addresses of the host"}}.dump() << std::endl;
    } else {
        rt.config.nmos_host_addresses = {rt.config.nmos_host_address};
    }
    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);
    HttpServer web;
    HttpServer nmos;
    install_web(web, rt);
#ifdef AVSYNC_WITH_NMOS
    std::unique_ptr<NmosNode> nmos_node;
    if (rt.config.nmos_enable) {
        nmos_node = std::make_unique<NmosNode>(rt.config);
        nmos_node->start();
    }
#else
    if (rt.config.nmos_enable) {
        install_nmos(nmos, rt);
    }
#endif
    std::exception_ptr error;
    std::thread web_thread([&] {
        try {
            if (rt.config.web_enable) web.serve(rt.config.web_port);
        } catch (...) {
            error = std::current_exception();
            g_stop = true;
        }
    });
    std::thread nmos_thread([&] {
#ifndef AVSYNC_WITH_NMOS
        try {
            if (rt.config.nmos_enable) nmos.serve(rt.config.nmos_port);
        } catch (...) {
            error = std::current_exception();
            g_stop = true;
        }
#else
        (void)nmos;
#endif
    });
    std::thread beat([&] {
        while (!g_stop) {
            {
                std::lock_guard lock(rt.mu);
                rt.heartbeat = std::chrono::steady_clock::now();
                const std::string stalled = stalled_threads(rt);
                if (stalled != rt.stalled) {
                    std::cerr << nlohmann::json{{"level", stalled.empty() ? "info" : "error"}, {"event", stalled.empty() ? "media_thread_moves_again" : "media_thread_stalled"},
                        {"threads", stalled.empty() ? rt.stalled : stalled}}.dump() << std::endl;
                    rt.stalled = stalled;
                }
            }
#ifdef AVSYNC_WITH_NMOS
            if (nmos_node) {
                const bool registered = nmos_node->registered();
                const auto activations = nmos_node->activations();
                std::lock_guard lock(rt.mu);
                rt.nmos_registered = registered;
                rt.nmos_was_registered |= registered;
                rt.nmos_activations = activations;
            }
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    });
    // Analyzer: the emit offsets of the flows it reads, from their NMOS tags in the Query API (a direct
    // generator publishes them; behind a gateway the tag is absent and chain latency stays absent).
    std::thread emit([&] {
        int ticks = 0;
        while (!g_stop) {
            std::string host, video_flow, audio_flow, known_video, known_audio;
            int port = 0;
            {
                std::lock_guard lock(rt.mu);
                if (rt.config.role == "analyzer") {
                    host = rt.config.nmos_query_address;
                    port = rt.config.nmos_query_port;
                }
                video_flow = rt.video_flow;
                audio_flow = rt.audio_flow;
                known_video = rt.tag_emit_video_flow;
                known_audio = rt.tag_emit_audio_flow;
            }
            if (!host.empty() && port > 0 && (video_flow != known_video || audio_flow != known_audio || ++ticks >= 30)) {
                ticks = 0;
                auto lookup = [&](const std::string& flow) -> std::optional<double> {
                    std::string body;
                    if (flow.empty() || !http_get(host, std::to_string(port), "/x-nmos/query/v1.3/flows/" + flow, &body, 500)) return std::nullopt;
                    return emit_tag_of(body);
                };
                SourceEmitOffsets found;
                found.video_ms = lookup(video_flow);
                found.audio_ms = lookup(audio_flow);
                std::lock_guard lock(rt.mu);
                rt.tag_emit = found;
                rt.tag_emit_video_flow = video_flow;
                rt.tag_emit_audio_flow = audio_flow;
            }
            for (int i = 0; i < 10 && !g_stop; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    });
    std::thread ptp([&] {
        bool socket_error_logged = false;
        while (!g_stop) {
            std::string url;
            std::string socket_path;
            long max_error_us = 100;
            {
                std::lock_guard lock(rt.mu);
                url = rt.config.ptp_status_url;
                socket_path = rt.config.ptp_socket;
                max_error_us = rt.config.clock_max_error_us;
            }
            const KernelClock kernel = read_kernel_clock();
            const auto reading = read_clock_status(url, socket_path, max_error_us, kernel, 300);
            if (!reading.socket_error.empty() && !socket_error_logged) {
                std::cerr << nlohmann::json{{"level", "warn"}, {"event", "ptp_socket_fallback"},
                    {"reason", reading.socket_error}}.dump() << '\n';
                socket_error_logged = true;
            }
            {
                std::lock_guard lock(rt.mu);
                rt.clock_status = reading;
                rt.clock_synchronized = kernel.read_ok && !kernel.unsynced;
                rt.clock_esterror_s = kernel.read_ok ? static_cast<double>(kernel.esterror_us) / 1e6 : 0;
                rt.clock_tai_offset_s = kernel.read_ok ? kernel.tai_offset_s : 0;
            }
            for (int i = 0; i < 10 && !g_stop; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    });
#ifdef AVSYNC_WITH_MXL
    std::atomic<bool> media_ended{false};
    std::thread media([&] {
        LiveCallbacks callbacks;
        callbacks.copy_config = [&] {
            std::lock_guard lock(rt.mu);
            return rt.config;
        };
        callbacks.stopped = [&] {
            std::lock_guard lock(rt.mu);
            return rt.stopped;
        };
        callbacks.source_image = [&] {
            std::lock_guard lock(rt.mu);
            return rt.source_clip;
        };
        callbacks.set_result = [&](const std::string& flow, const std::string& domain) {
            std::lock_guard lock(rt.mu);
            rt.result_flow = flow;
            rt.result_domain = domain;
        };
        callbacks.sender_enabled = [](OutputSender sender) { return sender_enabled(static_cast<SenderPort>(sender)); };
        callbacks.set_output = [&](OutputSender sender, bool open, const std::string& why) {
            std::lock_guard lock(rt.mu);
            rt.outputs[static_cast<size_t>(sender)] = Output{open, why};
        };
        callbacks.beat = [&](MediaThread thread) {
            std::lock_guard lock(rt.mu);
            rt.beats[static_cast<size_t>(thread)] = std::chrono::steady_clock::now();
        };
        callbacks.count_input_missing = [&](uint64_t samples) {
            std::lock_guard lock(rt.mu);
            rt.input_missing_samples += static_cast<double>(samples);
        };
        callbacks.set_signal = [&](const std::optional<QrPayload>& signal) {
            std::lock_guard lock(rt.mu);
            rt.signal = signal;
        };
        callbacks.set_status = [&](const MediaStatus& status) {
            std::lock_guard lock(rt.mu);
            rt.media_ready = status.ready && !rt.stopped;
            if (!status.live) {
                rt.media_live = false;
            }
            if (!status.state.empty()) {
                rt.input_state = status.state;
            }
            rt.timecode_skipped = status.timecode_skipped;
            rt.media_detail = status.detail;
            rt.video_flow = status.video_flow;
            rt.audio_flow = status.audio_flow;
            if (!status.result_flow.empty()) {
                rt.result_flow = status.result_flow;
                rt.result_domain = status.result_domain;
            }
            rt.grain_rows = status.grain_rows;
            rt.frame_width = status.width;
            rt.frame_height = status.height;
            rt.interlaced_flow = status.interlaced;
            rt.frame_rate_fps = status.rate_fps;
        };
        callbacks.add_event = [&](const Measurement& event) {
            std::lock_guard lock(rt.mu);
            rt.events.push_back(event);
            apply_source_emit(rt.events.back(), effective_emit(rt), clock_accuracy_ms(rt.clock_status));
            rt.event_results[event_result(event)] += 1;
            const Measurement& stored = rt.events.back();
            if (stored.av_offset_ms && stored.grade != "invalid") {
                const double seconds = *stored.av_offset_ms / 1000.0;
                for (size_t i = 0; i < kAvOffsetBuckets.size(); ++i) {
                    if (seconds <= kAvOffsetBuckets[i]) rt.av_bucket[i] += 1;
                }
                rt.av_count += 1;
                rt.av_sum_s += seconds;
            }
            const std::optional<double>* chains[2] = {&stored.video_chain_latency_ms, &stored.audio_chain_latency_ms};
            const std::optional<double>* values[2] = {&stored.video_latency_abs_ms, &stored.audio_latency_abs_ms};
            for (size_t e = 0; e < 2; ++e) {
                if (values[e]->has_value()) {
                    const double seconds = **values[e] / 1000.0;
                    for (size_t i = 0; i < kAbsBuckets.size(); ++i) {
                        if (seconds <= kAbsBuckets[i]) rt.abs_bucket[e][i] += 1;
                    }
                    rt.abs_count[e] += 1;
                    rt.abs_sum_s[e] += seconds;
                } else if (chains[e]->has_value()) {
                    rt.mismatch_total[e] += 1; // a chain latency but no absolute value: emit_offset_mismatch
                }
            }
            if (rt.events.size() > 1000) {
                rt.events.erase(rt.events.begin(), rt.events.begin() + static_cast<std::ptrdiff_t>(rt.events.size() - 1000));
            }
        };
        callbacks.count_generator_event = [&] {
            std::lock_guard lock(rt.mu);
            rt.generator_events += 1;
        };
        callbacks.count_video_grain = [&] {
            std::lock_guard lock(rt.mu);
            rt.output_video += 1;
        };
        callbacks.count_audio_grain = [&] {
            std::lock_guard lock(rt.mu);
            rt.output_audio += 1;
        };
        callbacks.count_missed = [&](bool video, uint64_t grains) {
            std::lock_guard lock(rt.mu);
            if (video) rt.missed_video += static_cast<double>(grains);
        };
        callbacks.count_late = [&](bool video) {
            std::lock_guard lock(rt.mu);
            if (video) {
                rt.late_video += 1;
            } else {
                rt.late_audio += 1;
            }
        };
        callbacks.video_render = [&](double seconds) {
            std::lock_guard lock(rt.mu);
            for (size_t i = 0; i < kRenderBuckets.size(); ++i) {
                if (seconds <= kRenderBuckets[i]) rt.render_bucket_count[i] += 1;
            }
            rt.render_count += 1;
            rt.render_sum_s += seconds;
        };
        callbacks.audio_onset_commit = [&](double ms) {
            std::lock_guard lock(rt.mu);
            constexpr size_t keep = 100;
            if (rt.audio_onset_commit_ms.size() < keep) {
                rt.audio_onset_commit_ms.push_back(ms);
            } else {
                rt.audio_onset_commit_ms[rt.audio_onset_next] = ms;
            }
            rt.audio_onset_next = (rt.audio_onset_next + 1) % keep;
        };
        callbacks.video_commit = [&](double ms) {
            std::lock_guard lock(rt.mu);
            constexpr size_t keep = 500;
            if (rt.video_commit_ms.size() < keep) {
                rt.video_commit_ms.push_back(ms);
            } else {
                rt.video_commit_ms[rt.video_commit_next] = ms;
            }
            rt.video_commit_next = (rt.video_commit_next + 1) % keep;
        };
        callbacks.count_input_skipped = [&](uint64_t grains) {
            std::lock_guard lock(rt.mu);
            rt.input_skipped += static_cast<double>(grains);
        };
        callbacks.count_resync = [&] {
            std::lock_guard lock(rt.mu);
            rt.resyncs += 1;
        };
        callbacks.clock_reading = [&] {
            std::lock_guard lock(rt.mu);
            ClockReading clock;
            clock.sync_state = rt.clock_status.sync_state;
            clock.accuracy_ns = rt.clock_status.accuracy_ns;
            return clock;
        };
#ifdef AVSYNC_WITH_NMOS
        callbacks.input_route = [](bool video) {
            const auto route = get_input_route(video);
            InputRoute out;
            if (!route.enable) return out;
            out.enable = route.enable;
            out.domain_id = route.domain_id;
            out.flow_id = route.flow_id;
            out.sender_id = route.sender_id;
            return out;
        };
#endif
        run_live_media(g_stop, std::move(callbacks));
        media_ended = true;
    });
#endif
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    // Order of a clean end: media, NMOS node, own domain.
#ifdef AVSYNC_WITH_MXL
    // A media thread that hangs must not keep the node in the registry: after half the time the end goes on without it.
    for (int i = 0; i < std::max(4, rt.config.shutdown_timeout_s) * 50 && !media_ended; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!media_ended) {
        std::cerr << nlohmann::json{{"level", "error"}, {"event", "shutdown_without_media"}, {"reason", "a media thread hangs"}}.dump() << std::endl;
#ifdef AVSYNC_WITH_NMOS
        if (nmos_node) nmos_node->stop();
#endif
        std::_Exit(143);
    }
    media.join();
#endif
#ifdef AVSYNC_WITH_NMOS
    if (nmos_node) {
        nmos_node->stop();
    }
#endif
    web.stop();
    nmos.stop();
    if (web_thread.joinable()) web_thread.join();
    if (nmos_thread.joinable()) nmos_thread.join();
    if (beat.joinable()) beat.join();
    if (ptp.joinable()) ptp.join();
    if (emit.joinable()) emit.join();
#ifdef AVSYNC_WITH_MXL
    if (rt.config.mxl_cleanup_on_exit && !error) { // a failed start leaves the domain, another process may use it
        remove_own_domain(rt.config.mxl_output_domain_dir, rt.config.mxl_output_domain_id);
    }
#endif
    if (error) std::rethrow_exception(error);
    return 143;
}

} // namespace avsync
