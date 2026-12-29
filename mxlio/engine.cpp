#include "avsync/picture_reader.hpp"
#include "avsync/calibrator.hpp"
#include "avsync/optical_code.hpp"
#include "engine.hpp"

#include "domain.hpp"
#include "picture.hpp"
#include "preview.hpp"
#include "uuid.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

namespace avsync {
namespace {

PlanConfig plan_from(const Config& config, const VideoFormat& format)
{
    PlanConfig plan;
    plan.video = format;
    plan.event_rate = config.event_rate;
    plan.sample_rate = 48000;
    plan.offset_ms = config.offset_ms;
    plan.live = true;
    plan.timecode_baud = config.audio_timecode == "legacy" ? 0 : std::stoi(config.audio_timecode);
    plan.source_id = timecode_source_id(config.effective_test_id().c_str());
    plan.chirp_ms = config.chirp_ms;
    plan.chirp_low_hz = config.chirp_low_hz;
    plan.chirp_high_hz = config.chirp_high_hz;
    plan.chirp_level_dbfs = config.chirp_level_dbfs;
    return plan;
}

ChirpSpec chirp_from(const Config& config)
{
    ChirpSpec spec;
    spec.sample_rate = 48000;
    spec.duration_ms = config.chirp_ms;
    spec.low_hz = config.chirp_low_hz;
    spec.high_hz = config.chirp_high_hz;
    spec.level_dbfs = config.chirp_level_dbfs;
    return spec;
}

// AVSYNC_PATTERN=calibration (docs/calibrator.md, display mode): the calibrator board lies on a
// screen showing this picture. Left half white or black, the right half the opposite, and a grey
// tick on the pattern line at the top and bottom edges. Two v210 grains, made once per size.
const std::vector<uint8_t>& calibration_picture(int width, int rows, bool left_white)
{
    static thread_local std::vector<uint8_t> packed[2];
    static thread_local int made_width = 0, made_rows = 0;
    if (made_width != width || made_rows != rows) {
        made_width = width, made_rows = rows;
        std::vector<uint16_t> luma(static_cast<size_t>(width) * static_cast<size_t>(rows));
        const int tick = std::max(2, width / 480), edge = std::max(1, rows / 16);
        for (int i = 0; i < 2; ++i) {
            for (int row = 0; row < rows; ++row) {
                for (int x = 0; x < width; ++x) {
                    uint16_t v = ((x < width / 2) == (i == 0)) ? kYWhite : kYBlack;
                    if (std::abs(2 * x + 1 - width) < 2 * tick && (row < edge || row >= rows - edge)) v = 512;
                    luma[static_cast<size_t>(row) * width + x] = v;
                }
            }
            packed[i].assign(v210_line_bytes(width) * static_cast<size_t>(rows), 0);
            pack_v210(luma.data(), nullptr, nullptr, width, rows, width, packed[i].data());
        }
    }
    return packed[left_white ? 0 : 1];
}

// The calibration beep, D = 100 ms after each swap of the picture above (same grain grid), added
// to the samples [first, first + count) at the chirp level.
void calibration_audio(Rate pace, uint64_t first, float* mono, size_t count, double level_dbfs)
{
    static const std::vector<float> beep = calibration_beep(48000);
    const Rate audio{48000, 1};
    const float gain = static_cast<float>(2 * std::pow(10.0, level_dbfs / 20)); // the beep peaks at 0.5
    const uint64_t start = time_of_index(audio, first), back = 200000000ULL;
    for (uint64_t k = calibration_period(index_at(pace, start > back ? start - back : 0), pace.num, pace.den);; ++k) {
        const uint64_t at = index_at(audio, time_of_index(pace, calibration_swap_frame(k, pace.num, pace.den)) + 100000000ULL);
        if (at >= first + count) break;
        for (size_t i = 0; i < beep.size(); ++i) {
            if (at + i >= first && at + i < first + count) mono[at + i - first] += gain * beep[i];
        }
    }
}

// create makes the flow writer. An ending process with the same settings may delete the domain just now, hence the lock.
template <typename Create>
bool make_output_flows(Domain& domain, const Config& config, std::string* error, Create create)
{
    const auto ensure = [&] {
        return ensure_output_domain(config.mxl_output_domain_dir, config.mxl_output_domain_id, config.mxl_history_ns, error);
    };
    if (!ensure()) {
        return false;
    }
    DomainLock lock;
    if (!lock.take(config.mxl_output_domain_dir, true)) {
        *error = "MXL domain " + config.mxl_output_domain_dir + " was deleted meanwhile";
        return false;
    }
    if (!ensure() || !domain.open(config.mxl_output_domain_dir, error)) {
        return false;
    }
    domain.garbage_collect();
    return create();
}

// False when the process ends.
bool wait_a_second(const std::atomic<bool>& stop)
{
    for (int i = 0; i < 10 && !stop.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return !stop.load();
}

// The flow of one sender, in an MXL instance of its own. The writer thread holds mu for one commit. Making
// and removing a large flow takes several frames, so another thread does that, and holds mu only for the swap.
class OutputFlow {
public:
    using Create = std::function<bool(Domain&, std::string* error)>;
    OutputFlow(OutputSender sender, Create create) : sender_(sender), create_(std::move(create)) {}

    // Runs commit on the open flow. Nothing when the flow is off, or on but not made yet.
    template <typename Commit>
    std::optional<bool> write(Commit commit)
    {
        std::lock_guard lock(mu_);
        if (!domain_) {
            return std::nullopt;
        }
        return commit(*domain_);
    }

    // Makes or removes the flow to match the sender. One thread at a time. False when it could not be made.
    bool follow(const Config& config, const LiveCallbacks& callbacks, std::string* error)
    {
        const bool enabled = !callbacks.sender_enabled || callbacks.sender_enabled(sender_);
        if (enabled == (domain_ != nullptr)) {
            return true;
        }
        std::unique_ptr<Domain> next;
        if (enabled) {
            next = std::make_unique<Domain>();
            if (!make_output_flows(*next, config, error, [&] { return create_(*next, error); })) {
                callbacks.set_output(sender_, false, *error);
                return false;
            }
        }
        {
            std::lock_guard lock(mu_);
            domain_.swap(next);
        }
        next.reset(); // removes the old flow from the disk
        callbacks.set_output(sender_, enabled, "");
        return true;
    }

    void close()
    {
        std::lock_guard lock(mu_);
        domain_.reset();
    }

private:
    const OutputSender sender_;
    const Create create_;
    std::mutex mu_;
    std::unique_ptr<Domain> domain_;
};

// At the start: removes flows that a killed process left (also those of a sender that is off now) and makes the others.
bool start_flows(const Config& config, const LiveCallbacks& callbacks, std::initializer_list<OutputFlow*> flows, std::string* error)
{
    Domain domain;
    bool ok = make_output_flows(domain, config, error, [] { return true; });
    for (auto* flow : flows) {
        ok = ok && flow->follow(config, callbacks, error);
    }
    if (!ok) {
        for (auto* flow : flows) {
            flow->close();
        }
    }
    return ok;
}

// Until stop: a flow that cannot be made is tried again once per second.
void follow_senders(const std::atomic<bool>& stop, const Config& config, const LiveCallbacks& callbacks, std::vector<OutputFlow*> flows)
{
    std::vector<uint64_t> next_try(flows.size(), 0);
    while (!stop.load()) {
        for (size_t i = 0; i < flows.size(); ++i) {
            std::string error;
            if (tai_now() >= next_try[i] && !flows[i]->follow(config, callbacks, &error)) {
                next_try[i] = tai_now() + 1000000000ULL;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void run_generator(std::atomic<bool>& stop, LiveCallbacks& callbacks)
{
    Config config = callbacks.copy_config();
    const auto format = parse_video_format(config.video_format);
    if (!format) {
        MediaStatus status;
        status.state = "format_mismatch";
        status.detail = "video format";
        callbacks.set_status(status);
        return;
    }
    const std::string video_id = uuid_v5("mxl-avsync/" + config.seed() + "/flow/video/" + format->token);
    const std::string audio_id = uuid_v5("mxl-avsync/" + config.seed() + "/flow/audio/" + std::to_string(config.audio_channels));
    const std::string description = "TEST SIGNAL — AV sync, " + std::to_string(config.event_rate) + "/s";
    const Rate pace = format->grain_rate();
    const int grain_rows = format->grain_height();
    size_t max_write = 0;
    std::string error;
    OutputFlow video_out(OutputSender::video, [&, definition = video_flow_json(video_id, "AVSync Test Video", description, *format)](Domain& domain, std::string* why) {
        return domain.create_video_writer(video_id, definition, nullptr, nullptr, why);
    });
    OutputFlow audio_out(OutputSender::audio, [&, definition = audio_flow_json(audio_id, "AVSync Test Audio", config.audio_channels)](Domain& domain, std::string* why) {
        return domain.create_audio_writer(audio_id, definition, &max_write, why);
    });
    const Config start_config = config;
    while (!start_flows(start_config, callbacks, {&video_out, &audio_out}, &error)) { // tried again after every failure
        MediaStatus status;
        status.state = "waiting";
        status.detail = error;
        status.live = error.find("already has id") == std::string::npos;
        callbacks.set_status(status);
        if (!wait_a_second(stop)) {
            return;
        }
        while (!status.live && !stop.load()) { // the domain of somebody else: /livez stays 503 until a restart
            wait_a_second(stop);
        }
    }
    std::thread sender_thread([&] { follow_senders(stop, start_config, callbacks, {&video_out, &audio_out}); });
    MediaStatus status;
    status.ready = true;
    status.state = "running";
    status.video_flow = video_id;
    status.audio_flow = audio_id;
    status.domain = config.mxl_output_domain_dir;
    status.width = format->width;
    status.height = format->height;
    status.grain_rows = grain_rows;
    status.interlaced = format->interlaced;
    status.rate_fps = static_cast<double>(format->frame.num) / static_cast<double>(format->frame.den);
    callbacks.set_status(status);

    // Audio has its own writer thread (SPECIFICATION §2.2), so a slow video render never delays it.
    // It wakes every 10 ms block and fills the flow up to one block past AVSYNC_AUDIO_LEAD_MS:
    // every sample is committed between the lead and the lead plus one block before its timestamp.
    std::atomic<bool> audio_stop{false};
    // The planned events around an audio sample index (two before, three after).
    auto events_near = [&](const Config& cfg, uint64_t sample) {
        const Rate rate{48000, 1};
        PlanConfig plan = plan_from(cfg, *format);
        const Period period = plan_period(*format, cfg.event_rate);
        const uint64_t centre_grain = index_at(pace, time_of_index(rate, sample));
        uint64_t seq = centre_grain / static_cast<uint64_t>(std::max(1, period.grains));
        seq = seq > 2 ? seq - 2 : 0;
        std::vector<PlannedEvent> events;
        for (int extra = 0; extra < 6; ++extra) {
            events.push_back(live_event(plan, seq + static_cast<uint64_t>(extra)));
        }
        return events;
    };
    std::thread audio_thread([&, status] () mutable {
        const Rate audio_rate{48000, 1};
        const uint64_t block_ns = static_cast<uint64_t>(kAudioBlockMs) * 1000000ULL;
        uint64_t audio_written = 0;
        bool audio_started = false;
        std::vector<float> samples;
        AudioTimecodeWriter timecode_writer;
        uint64_t packets_skipped = 0;
        Config audio_config = callbacks.copy_config();
        int writer_rate = audio_config.event_rate;
        std::string writer_profile = audio_config.audio_timecode;
        while (!stop.load() && !audio_stop.load()) {
            callbacks.beat(MediaThread::audio);
            audio_config = callbacks.copy_config();
            audio_config.audio_channels = config.audio_channels; // fixed: the flow has this many
            if (writer_rate != audio_config.event_rate || writer_profile != audio_config.audio_timecode) {
                timecode_writer = AudioTimecodeWriter{};
                writer_rate = audio_config.event_rate; writer_profile = audio_config.audio_timecode;
            }
            const bool halted = callbacks.stopped();
            const uint64_t lead_ns = static_cast<uint64_t>(std::max(0, audio_config.audio_lead_ms)) * 1000000ULL;
            const uint64_t now = tai_now();
            // Half a block off the video grid, so this thread and the video commit do not wake together.
            uint64_t next_wake = (now / block_ns) * block_ns + block_ns / 2;
            if (next_wake <= now) {
                next_wake += block_ns;
            }
            uint64_t target = index_at(audio_rate, next_wake + lead_ns);
            if (!audio_started) {
                audio_written = index_at(audio_rate, now + lead_ns);
                audio_started = true;
            }
            // The next event onset (AVS2 packet start, or the legacy chirp centre) is committed at exactly
            // onset - (lead + half a block): the published audio emit offset. The write before it stops at
            // the onset, and the thread wakes for the onset's own commit.
            std::optional<uint64_t> onset;
            if (!halted && audio_config.audio_enable && audio_config.pattern != "calibration") {
                for (const auto& event : events_near(audio_config, audio_written)) {
                    if (event.audio_sample >= 0 && static_cast<uint64_t>(event.audio_sample) >= audio_written
                        && (!onset || static_cast<uint64_t>(event.audio_sample) < *onset)) {
                        onset = static_cast<uint64_t>(event.audio_sample);
                    }
                }
            }
            bool commit_onset = false;
            uint64_t onset_ns = 0;
            uint64_t commit_at = 0;
            // Synthesis of the onset block (an AVS2 packet waveform) takes a millisecond or two: wake this
            // much before the onset's commit time, render, then commit on time.
            constexpr uint64_t prepare_ns = 3000000ULL;
            if (onset) {
                onset_ns = time_of_index(audio_rate, *onset);
                const uint64_t due = onset_ns - std::min(onset_ns, lead_ns + block_ns / 2);
                if (now + prepare_ns + 200000 < due) {
                    if (target > *onset) target = *onset;
                    if (due - prepare_ns < next_wake) next_wake = due - prepare_ns;
                } else if (onset_ns <= time_of_index(audio_rate, target) + block_ns) {
                    target = std::max(target, *onset + static_cast<uint64_t>(48 * kAudioBlockMs / 2));
                    commit_onset = true;
                    commit_at = due;
                }
            }
            if (target > audio_written) {
                const int frames = static_cast<int>(std::min<uint64_t>(target - audio_written, 48000));
                samples.assign(static_cast<size_t>(frames * audio_config.audio_channels), 0.f);
                if (!halted && audio_config.audio_enable && audio_config.pattern == "calibration") {
                    std::vector<float> mono(static_cast<size_t>(frames), 0.f);
                    calibration_audio(pace, audio_written, mono.data(), mono.size(), audio_config.chirp_level_dbfs);
                    for (int frame = 0; frame < frames; ++frame) {
                        for (int channel = 0; channel < audio_config.audio_channels; ++channel) {
                            samples[static_cast<size_t>(frame * audio_config.audio_channels + channel)] = mono[static_cast<size_t>(frame)];
                        }
                    }
                } else if (!halted && audio_config.audio_enable) {
                    PlanConfig plan = plan_from(audio_config, *format);
                    const auto events = events_near(audio_config, audio_written);
                    std::vector<float> mono(static_cast<size_t>(frames));
                    if (plan.timecode_baud) {
                        const auto previous = timecode_writer.skipped();
                        timecode_writer.write(events, audio_written, mono.data(), mono.size(), plan.timecode_baud, audio_config.chirp_level_dbfs);
                        if (timecode_writer.skipped() != previous) {
                            packets_skipped += timecode_writer.skipped() - previous;
                            status.timecode_skipped = packets_skipped;
                            callbacks.set_status(status);
                        }
                    } else synthesise_block(chirp_from(audio_config), events, audio_written, mono.data(), mono.size());
                    for (int frame = 0; frame < frames; ++frame) {
                        for (int channel = 0; channel < audio_config.audio_channels; ++channel) {
                            samples[static_cast<size_t>(frame * audio_config.audio_channels + channel)] = mono[static_cast<size_t>(frame)];
                        }
                    }
                }
                if (commit_onset && tai_now() < commit_at) {
                    sleep_until_tai(commit_at);
                }
                const auto wrote = audio_out.write([&](Domain& domain) {
                    return domain.write_samples(audio_written + static_cast<uint64_t>(frames), samples.data(), frames, audio_config.audio_channels, max_write);
                });
                if (!wrote) {
                    audio_written += static_cast<uint64_t>(frames); // the sender is off
                } else if (*wrote) {
                    if (commit_onset && onset && *onset >= audio_written && *onset < audio_written + static_cast<uint64_t>(frames) && callbacks.audio_onset_commit) {
                        callbacks.audio_onset_commit((static_cast<double>(tai_now()) - static_cast<double>(onset_ns)) / 1e6);
                    }
                    audio_written += static_cast<uint64_t>(frames);
                    if (callbacks.count_audio_grain) {
                        callbacks.count_audio_grain();
                    }
                } else {
                    callbacks.count_late(false);
                }
            }
            sleep_until_tai(next_wake);
        }
    });

    LivePicture live_picture; // redraws only what changed since the last grain
    const std::vector<uint8_t>* packed = nullptr;
    uint64_t qr_seq = ~0ULL;
    std::string qr_cached;
    int writer_rate = config.event_rate;
    std::string writer_profile = config.audio_timecode;
    uint64_t last_video_index = 0; // 0: nothing written yet
    // AVSYNC_VIDEO_LEAD_MS is a restart key: grain k is committed at T_k - lead.
    const uint64_t video_lead_ns = static_cast<uint64_t>(std::max(0, config.video_lead_ms)) * 1000000ULL;

    // Grain k is rendered right after grain k-1 is committed (a whole grain period ahead) and committed
    // at T_k - lead, or at once when the render ends later. A scheduling delay therefore costs no grain
    // until the next render would start more than four grains after its own timestamp; only then the
    // writer skips ahead to the first grain whose commit time is still ahead, and counts the skipped ones.
    while (!stop.load()) {
        callbacks.beat(MediaThread::video);
        config = callbacks.copy_config();
        if (writer_rate != config.event_rate || writer_profile != config.audio_timecode) {
            writer_rate = config.event_rate; writer_profile = config.audio_timecode;
            qr_seq = ~0ULL;
        }
        const bool halted = callbacks.stopped();
        const VideoSlot slot = next_video_slot(pace, last_video_index, tai_now(), video_lead_ns);
        const uint64_t index = slot.index;
        if (slot.skipped > 0 && callbacks.count_missed) {
            callbacks.count_missed(true, slot.skipped); // grains never written
        }
        if (!halted && config.pattern == "calibration") {
            packed = &calibration_picture(format->width, grain_rows, calibration_left_white(index, pace.num, pace.den));
            qr_seq = ~0ULL; // the test picture starts fresh afterwards
        } else if (!halted) {
            const auto render_start = std::chrono::steady_clock::now();
            const Period period = plan_period(*format, config.event_rate);
            const uint64_t seq = index / static_cast<uint64_t>(std::max(1, period.grains));
            const int frame_in_period = static_cast<int>(index % static_cast<uint64_t>(std::max(1, period.grains)));
            const int64_t tai_ns = static_cast<int64_t>(time_of_index(pace, index));
            const double ms = static_cast<double>(tai_ns) / 1e6;
            PictureInfo info;
            info.title = config.title.empty() ? "TEST SIGNAL" : config.title;
            info.source = config.source;
            info.subtitle = config.subtitle;
            info.notes = config.notes;
            info.format_line = format->token;
            info.av_offset_ms = config.offset_ms;
            info.media_ms = ms;
            info.period_ms = period.period_ms;
            info.offset_line = "offset " + std::to_string(static_cast<int>(std::lround(config.offset_ms))) + " ms";
            char counter[80];
            std::snprintf(counter, sizeof(counter), "frame as written by the generator %07llu", static_cast<unsigned long long>(index));
            info.counter = counter;
            char timetext[64];
            std::snprintf(timetext, sizeof(timetext), "t %8.1f ms", ms);
            info.time_line = timetext;
            const int grains = std::max(1, period.grains);
            const uint64_t event_index = (index / static_cast<uint64_t>(grains)) * static_cast<uint64_t>(grains);
            const bool legacy = config.audio_timecode == "legacy";
            const uint64_t named_seq = legacy ? (index != event_index ? event_index + static_cast<uint64_t>(grains) : event_index) / static_cast<uint64_t>(grains)
                                              : optical_named_seq(index, grains);
            const uint64_t named = named_seq * static_cast<uint64_t>(grains);
            if (named_seq != qr_seq) {
                QrPayload payload;
                payload.timecode = config.audio_timecode != "legacy";
                payload.qr_flash = payload.optical_code = payload.timecode;
                payload.test_id = config.effective_test_id();
                payload.source_id = timecode_source_id(payload.test_id.c_str());
                payload.name = config.source; // the Signal form Title; cosmetic. Output offset not calibrated yet
                payload.mode = "LIVE";
                payload.k = named_seq;
                payload.tk = static_cast<int64_t>(time_of_index(pace, named));
                payload.offset_ms = config.offset_ms;
                payload.rate = config.event_rate;
                payload.format = format->token;
                qr_cached = qr_payload_text(payload);
                qr_seq = named_seq;
            }
            info.qr_json = qr_cached;
            const auto source_clip = callbacks.source_image ? callbacks.source_image() : nullptr;
            info.source_image = source_clip ? source_clip->at(ms) : nullptr;
            packed = &live_picture.render(format->width, grain_rows, info, seq, frame_in_period, period.grains,
                legacy ? (seq % 2) != 0 : optical_a_white(frame_in_period, optical_chip_grains(1000.0 * grains / period.period_ms, config.event_rate), seq));
            if (callbacks.video_render) {
                callbacks.video_render(std::chrono::duration<double>(std::chrono::steady_clock::now() - render_start).count());
            }
        }
        const uint64_t stamp = time_of_index(pace, index);
        const uint64_t due = stamp - video_lead_ns;
        if (tai_now() < due) {
            sleep_until_tai(due);
        }
        if (stop.load()) {
            break;
        }
        const auto wrote = video_out.write([&](Domain& domain) {
            return halted ? domain.write_silence_grain(index) : domain.write_grain(index, packed->size(), [&](uint8_t* dst, size_t size) {
                std::memcpy(dst, packed->data(), std::min(size, packed->size()));
            });
        });
        if (!halted) {
            if (wrote.value_or(true)) { // the preview goes on while the sender is off
                note_preview_v210("generated", packed->data(), format->width, grain_rows);
            }
            if (wrote.value_or(false)) {
                callbacks.count_video_grain();
                const Period period = plan_period(*format, config.event_rate);
                if (index % static_cast<uint64_t>(std::max(1, period.grains)) == 0) {
                    callbacks.count_generator_event();
                }
            }
        }
        last_video_index = index;
        if (!wrote) {
            continue;
        }
        const uint64_t committed = tai_now();
        if (committed > stamp) {
            callbacks.count_late(true); // committed after its own timestamp
        }
        if (callbacks.video_commit) {
            callbacks.video_commit((static_cast<double>(committed) - static_cast<double>(stamp)) / 1e6);
        }
    }
    audio_stop.store(true);
    if (audio_thread.joinable()) {
        audio_thread.join();
    }
    sender_thread.join();
}

struct ResultCaption {
    std::mutex mu;
    std::string number;
    std::string sentence;
    std::string grade = "invalid";
    std::string state = "WAITING";
    std::string age;
    std::vector<double> trend;
    double event_ms = 0;
    std::string latency = "reference: unknown";
    std::string senders;
    std::string stamp;
    std::string count;
};

bool result_format_of(const Config& config, VideoFormat* format)
{
    if (format == nullptr) {
        return false;
    }
    if (auto known = parse_video_format(config.result_format)) {
        *format = *known;
        format->interlaced = false;
        format->frame = Rate{std::max(1, config.result_rate), 1};
        format->token = config.result_format;
        return format->width >= 16 && format->height >= 16;
    }
    int width = 0;
    int height = 0;
    if (std::sscanf(config.result_format.c_str(), "%dx%d", &width, &height) == 2 && width >= 16 && height >= 16 && (width % 2) == 0) {
        *format = VideoFormat{config.result_format, width, height, {std::max(1, config.result_rate), 1}, false};
        return true;
    }
    return false;
}

void run_result_writer(std::atomic<bool>& stop, LiveCallbacks& callbacks, ResultCaption& caption)
{
    const Config config = callbacks.copy_config();
    if (!config.result_enable) {
        return;
    }
    VideoFormat format;
    if (!result_format_of(config, &format)) {
        return;
    }
    const std::string flow_id = uuid_v5("mxl-avsync/" + config.seed() + "/flow/result/" + config.result_format);
    const Rate pace = format.frame;
    std::string error;
    OutputFlow out(OutputSender::result, [&](Domain& domain, std::string* why) {
        return domain.create_result_writer(flow_id, video_flow_json(flow_id, "AVSync Result Video", "AV sync result", format, "AVSync Result:Video"), nullptr, why);
    });
    while (!start_flows(config, callbacks, {&out}, &error)) { // tried again as in run_generator
        if (!wait_a_second(stop)) {
            return;
        }
    }
    if (callbacks.set_result) {
        callbacks.set_result(flow_id, config.mxl_output_domain_dir);
    }
    std::thread sender_thread([&] { follow_senders(stop, config, callbacks, {&out}); });
    Yuv422p10 picture;
    picture.resize(format.width, format.height);
    std::vector<uint8_t> packed(v210_line_bytes(format.width) * static_cast<size_t>(format.height));
    auto last_draw = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    while (!stop.load()) {
        callbacks.beat(MediaThread::result);
        if (callbacks.stopped && callbacks.stopped()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        const uint64_t index = index_now(pace);
        const uint64_t when = time_of_index(pace, index);
        if (tai_now() + 1000000 < when) {
            sleep_until_tai(when);
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_draw >= std::chrono::milliseconds(200)) {
            ResultPicture shown;
            {
                std::lock_guard lock(caption.mu);
                shown.number = caption.number;
                shown.sentence = caption.sentence;
                shown.grade = caption.grade;
                shown.state = caption.state;
                shown.trend_ms = caption.trend;
                shown.latency = caption.latency;
                shown.senders = caption.senders;
                shown.stamp = caption.stamp;
                shown.count = caption.count;
                const Config live = callbacks.copy_config();
                if (caption.event_ms > 0) {
                    const double age_s = std::max(0.0, (static_cast<double>(tai_now()) / 1e6 - caption.event_ms) / 1000.0);
                    if (age_s > live.stale_s) {
                        shown.grade = "invalid";
                        shown.state = "NO SIGNAL";
                        shown.number.clear();
                        std::ostringstream aged;
                        aged.setf(std::ios::fixed);
                        aged.precision(0);
                        aged << std::lround(age_s) << " s ago";
                        shown.sentence = aged.str();
                    } else if (!caption.number.empty()) {
                        std::ostringstream aged;
                        aged << std::lround(age_s) << " s";
                        shown.age = aged.str();
                    }
                }
            }
            paint_result_picture(picture, shown);
            pack_v210(picture.y.data(), picture.cb.data(), picture.cr.data(), format.width, format.height, format.width, packed.data());
            last_draw = now;
        }
        const auto wrote = out.write([&](Domain& domain) {
            return domain.write_result_grain(index, packed.size(), [&](uint8_t* dst, size_t size) {
                std::memcpy(dst, packed.data(), std::min(size, packed.size()));
            });
        });
        if (wrote.value_or(false) && callbacks.count_video_grain) {
            callbacks.count_video_grain();
        }
        if (wrote.value_or(true)) { // the preview goes on while the sender is off
            note_preview_v210("generated", packed.data(), format.width, format.height);
        }
        sleep_until_tai(time_of_index(pace, index + 1));
    }
    sender_thread.join();
}

bool acceptable_video(const FlowDesc& flow)
{
    return flow.media_type == "video/v210" && flow.width >= 2 && flow.height >= 2 && !flow.bottom_field_first;
}

bool acceptable_audio(const FlowDesc& flow)
{
    return flow.media_type == "audio/float32" && flow.channels > 0;
}

// The newest grain or sample is less than half a second old. The files of a dead flow stay on disk.
bool flow_live(const FlowDesc& flow)
{
    Domain domain;
    Rate rate = flow.rate;
    if (!domain.open(flow.domain_path, nullptr)) return false;
    const bool video = acceptable_video(flow);
    if (video ? !domain.create_video_reader(flow.flow_id, nullptr, &rate, nullptr, nullptr, nullptr)
              : !domain.create_audio_reader(flow.flow_id, nullptr, nullptr, nullptr)) return false;
    return rate.num > 0 && time_of_index(rate, video ? domain.video_head() : domain.audio_head()) + 500000000ULL > tai_now();
}

// A mirror carries the domain id of its origin, so the routed flow can be there twice. Returns the domain
// directory of a live copy when `current` is dead, else "".
std::string find_live_copy(const std::string& root, const InputRoute& route, const FlowDesc& current)
{
    for (const auto& flow : scan_flows(root)) {
        if (flow.domain_id == route.domain_id && flow.flow_id == route.flow_id && flow.domain_path != current.domain_path && flow_live(flow)) {
            return flow_live(current) ? "" : flow.domain_path;
        }
    }
    return {};
}

// Analyzer: when grains (video) or samples (audio) became readable. A thread with its own MXL reader
// polls the flow head every half millisecond and keeps (head, time) marks, so an arrival is the commit as
// seen by a reader, not the main loop's read time, which depends on where the loop was when the writer
// committed (audio is read only after video grains; a busy or catching-up loop reads video late).
class CommitWatch {
public:
    explicit CommitWatch(bool video) : video_(video) {}
    void follow(const std::string& domain_path, const std::string& flow_id)
    {
        std::lock_guard lock(mu_);
        want_domain_ = domain_path;
        want_flow_ = flow_id;
        ++want_epoch_; // the same flow again means: it was replaced, open the new files
    }
    // TAI ms when the head first covered `index` (video: head >= grain; audio: head > sample, the head is
    // the end of the written range); nothing when not observed (e.g. before the watch opened).
    std::optional<double> arrival_ms(uint64_t index) const
    {
        std::lock_guard lock(mu_);
        if (!have_first_ || (video_ ? index <= first_head_ : index < first_head_)) return std::nullopt;
        for (const auto& mark : marks_) {
            if (video_ ? mark.first >= index : mark.first > index) return static_cast<double>(mark.second) / 1e6;
        }
        return std::nullopt;
    }
    void run(const std::atomic<bool>& stop)
    {
        Domain domain;
        std::string open_flow;
        uint64_t last = 0, open_epoch = 0;
        while (!stop.load()) {
            std::string domain_path, flow_id;
            uint64_t epoch = 0;
            {
                std::lock_guard lock(mu_);
                domain_path = want_domain_;
                flow_id = want_flow_;
                epoch = want_epoch_;
            }
            if (epoch != open_epoch || flow_id != open_flow) {
                domain.close();
                open_epoch = epoch;
                open_flow.clear();
                {
                    std::lock_guard lock(mu_);
                    marks_.clear();
                    have_first_ = false;
                }
                std::string error;
                const bool reader = !flow_id.empty() && domain.open(domain_path, &error)
                    && (video_ ? domain.create_video_reader(flow_id, nullptr, nullptr, nullptr, nullptr, &error)
                               : domain.create_audio_reader(flow_id, nullptr, nullptr, &error));
                if (reader) {
                    open_flow = flow_id;
                    last = video_ ? domain.video_head() : domain.audio_head();
                    std::lock_guard lock(mu_);
                    first_head_ = last;
                    have_first_ = true;
                } else {
                    domain.close();
                }
            }
            if (!open_flow.empty()) {
                const uint64_t head = video_ ? domain.video_head() : domain.audio_head();
                if (head != last) {
                    last = head;
                    const uint64_t now = tai_now();
                    std::lock_guard lock(mu_);
                    marks_.emplace_back(head, now);
                    while (marks_.size() > 1000) marks_.pop_front(); // > 2 s of 10 ms commits
                }
            }
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        domain.close();
    }

private:
    const bool video_;
    mutable std::mutex mu_;
    std::string want_domain_, want_flow_;
    uint64_t want_epoch_ = 0;
    std::deque<std::pair<uint64_t, uint64_t>> marks_;
    uint64_t first_head_ = 0;
    bool have_first_ = false;
};

void run_analyzer(std::atomic<bool>& stop, LiveCallbacks& callbacks)
{
    Domain video_domain;
    Domain audio_domain;
    FlowDesc video;
    FlowDesc audio;
    FlowFileId video_file{};
    FlowFileId audio_file{};
    Rate pace{};
    int grain_rows = 0;
    uint32_t grain_count = 0;
    int audio_channels = 0;
    size_t max_read = 0;
    bool have_cursor = false;
    uint64_t cursor = 0;
    uint64_t audio_cursor = 0;
    bool audio_follows = false; // read without a break since the readers were opened
    uint64_t stall_head = 0;
    uint64_t stall_since = 0;
    bool quiet_stall = false;
    FlowFileId quiet_video{};
    FlowFileId quiet_audio{};
    uint64_t quiet_head = 0;
    uint64_t audio_stall_head = 0;
    uint64_t audio_stall_since = 0;
    // Files that MXL called invalid although they are still the same (copied by another tool): wait before the next try.
    FlowFileId invalid_video{};
    FlowFileId invalid_audio{};
    uint64_t invalid_until = 0;
    // The domain directories where the routed flows were found alive (see find_live_copy).
    std::string live_video;
    std::string live_audio;
    uint64_t next_look = 0;
    InputRoute bound_video{};
    InputRoute bound_audio{};
    std::vector<uint8_t> packed;
    std::vector<uint16_t> luma;
    std::vector<float> mono;
    std::vector<float> audio_window;
    uint64_t window_origin = 0;
    std::set<int64_t> heard;
    std::set<std::pair<uint32_t,int64_t>> heard_timecodes;
    std::optional<MarkerTracker> tracker;
    PictureReader picture_reader;
    QrFlashTracker qr_flash;
    double qr_flash_scan_ms=-1e30;
    int tracker_width = 0, tracker_height = 0;
    bool tracker_optical = false;
    AudioTimecodeStream timecode_stream;
    std::optional<QrPayload> signal_qr;
    // Report the QR source (ID, name, sender calibration) to the status API when it changes.
    std::optional<QrPayload> reported_signal;
    auto report_signal = [&] {
        auto same = [](const QrPayload& a, const QrPayload& b) {
            return a.source_id == b.source_id && a.test_id == b.test_id && a.name == b.name && a.mode == b.mode && a.rate == b.rate &&
                a.format == b.format && a.estimated_source == b.estimated_source && a.calibration.method == b.calibration.method &&
                a.calibration.offset_ms == b.calibration.offset_ms && a.calibration.uncertainty_ms == b.calibration.uncertainty_ms &&
                a.calibration.day == b.calibration.day;
        };
        if (bool(signal_qr) == bool(reported_signal) && (!signal_qr || same(*signal_qr, *reported_signal))) return;
        reported_signal = signal_qr;
        if (callbacks.set_signal) callbacks.set_signal(signal_qr);
    };
    double qr_read_ms = -1e30;
    std::optional<Pairer> pairer;
    std::string tracker_flow;
    MediaStatus status;
    status.state = "waiting";
    status.detail = "no flow";
    callbacks.set_status(status);
    ResultCaption caption;
    std::thread result_thread(run_result_writer, std::ref(stop), std::ref(callbacks), std::ref(caption));

    CommitWatch audio_watch(false);
    CommitWatch video_watch(true);
    std::thread audio_watch_thread([&] { audio_watch.run(stop); });
    std::thread video_watch_thread([&] { video_watch.run(stop); });
    auto close_readers = [&] {
        audio_watch.follow("", "");
        video_watch.follow("", "");
        video_domain.close();
        audio_domain.close();
        have_cursor = false;
        audio_follows = false;
        stall_since = 0;
        audio_stall_since = 0;
    };
    // Without new data: once per second, look for a live copy of the routed flows. True when there is one.
    auto look_for_copy = [&](const Config& config) {
        const uint64_t now = tai_now();
        if (now < next_look || !config.nmos_enable || !callbacks.input_route) return false;
        next_look = now + 1000000000ULL;
        const std::string video_copy = find_live_copy(config.mxl_domain_scan, bound_video, video);
        const std::string audio_copy = find_live_copy(config.mxl_domain_scan, bound_audio, audio);
        if (!video_copy.empty()) live_video = video_copy;
        if (!audio_copy.empty()) live_audio = audio_copy;
        return !video_copy.empty() || !audio_copy.empty();
    };
    auto flow_was_invalid = [&] {
        callbacks.count_resync();
        close_readers();
        invalid_video = video_file;
        invalid_audio = audio_file;
        invalid_until = tai_now() + 2000000000ULL;
    };
    auto current_reference = [&](const std::string& domain) {
        ReferenceInfo reference;
        reference.type = "tai-ptp";
        reference.domain = domain;
        reference.sync_state = "unknown";
        reference.accuracy = "unknown";
        if (callbacks.clock_reading) {
            const ClockReading clock = callbacks.clock_reading();
            if (clock.sync_state == "locked" || clock.sync_state == "unlocked" || clock.sync_state == "unknown") {
                reference.sync_state = clock.sync_state;
            }
            if (!clock.accuracy_ns.empty()) {
                reference.accuracy = clock.accuracy_ns;
            }
        }
        return reference;
    };

    while (!stop.load()) {
        callbacks.beat(MediaThread::analyzer);
        const Config config = callbacks.copy_config();
        if (callbacks.input_route) {
            const auto video_route = callbacks.input_route(true);
            const auto audio_route = callbacks.input_route(false);
            std::lock_guard lock(caption.mu);
            caption.senders.clear();
            if (!video_route.sender_id.empty()) {
                caption.senders += video_route.sender_id;
            }
            if (!audio_route.sender_id.empty()) {
                if (!caption.senders.empty()) {
                    caption.senders += " / ";
                }
                caption.senders += audio_route.sender_id;
            }
            if (status.state == "no_signal") {
                caption.state = "NO SIGNAL";
            } else if (status.state == "not_routed") {
                caption.state = "NOT ROUTED";
            } else if (status.state == "waiting" || status.state.empty()) {
                caption.state = "WAITING";
            } else if (status.state == "running") {
                caption.state = caption.number.empty() ? "NO EVENTS" : "RUNNING";
            }
            if (caption.state != "RUNNING") {
                caption.number.clear();
            }
        } else {
            std::lock_guard lock(caption.mu);
            if (status.state == "no_signal") {
                caption.state = "NO SIGNAL";
            } else if (status.state == "not_routed") {
                caption.state = "NOT ROUTED";
            } else if (status.state == "waiting" || status.state.empty()) {
                caption.state = "WAITING";
            } else if (status.state == "running") {
                caption.state = caption.number.empty() ? "NO EVENTS" : "RUNNING";
            }
            if (caption.state != "RUNNING") {
                caption.number.clear();
            }
        }
        if (!video_domain.is_open() || !audio_domain.is_open()) {
            video = {};
            audio = {};
            if (config.nmos_enable && callbacks.input_route) {
                const auto video_route = callbacks.input_route ? callbacks.input_route(true) : InputRoute{};
                const auto audio_route = callbacks.input_route ? callbacks.input_route(false) : InputRoute{};
                if (!video_route.enable || video_route.flow_id.empty() || !audio_route.enable || audio_route.flow_id.empty()) {
                    status.ready = false;
                    status.state = "not_routed";
                    status.detail = "waiting for IS-05";
                    callbacks.set_status(status);
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                // Several directories can have the routed domain id: the one found alive wins, then an origin before a mirror.
                auto take = [](FlowDesc& chosen, const FlowDesc& flow, const InputRoute& route, const std::string& live) {
                    auto rank = [&](const FlowDesc& f) { return (f.domain_path == live ? 2 : 0) + (is_mirror_domain(f.domain_path) ? 0 : 1); };
                    if (flow.domain_id != route.domain_id || flow.flow_id != route.flow_id) return;
                    if (chosen.flow_id.empty() || rank(flow) > rank(chosen) || (rank(flow) == rank(chosen) && flow.domain_path < chosen.domain_path)) {
                        chosen = flow;
                    }
                };
                for (const auto& flow : scan_flows(config.mxl_domain_scan)) {
                    take(video, flow, video_route, live_video);
                    take(audio, flow, audio_route, live_audio);
                }
                if (video.flow_id.empty() || audio.flow_id.empty()) {
                    status.ready = false;
                    status.state = "waiting";
                    status.detail = "routed flow is not in the scan path";
                    callbacks.set_status(status);
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    continue;
                }
                bound_video = video_route;
                bound_audio = audio_route;
            } else {
                const auto own_domain = std::filesystem::absolute(config.mxl_output_domain_dir);
                for (const auto& flow : scan_flows(config.mxl_domain_scan)) {
                    if (std::filesystem::absolute(flow.domain_path) == own_domain) {
                        continue;
                    }
                    if (video.flow_id.empty() && acceptable_video(flow)) {
                        video = flow;
                    } else if (flow.media_type == "video/v210" && flow.bottom_field_first) {
                        status.ready = false;
                        status.state = "format_mismatch";
                        status.detail = "bottom field first";
                        callbacks.set_status(status);
                    }
                    if (audio.flow_id.empty() && acceptable_audio(flow)) {
                        audio = flow;
                    }
                }
            }
            std::string error;
            if (!video.flow_id.empty() && !audio.flow_id.empty() && flow_file_id(video.domain_path, video.flow_id, &video_file)
                && flow_file_id(audio.domain_path, audio.flow_id, &audio_file) && video_domain.open(video.domain_path, &error)
                && video_domain.create_video_reader(video.flow_id, &video, &pace, &grain_rows, &grain_count, &error)
                && audio_domain.open(audio.domain_path, &error)
                && audio_domain.create_audio_reader(audio.flow_id, &audio_channels, &max_read, &error)) {
                audio_watch.follow(audio.domain_path, audio.flow_id);
                video_watch.follow(video.domain_path, video.flow_id);
                if (video.interlaced && video.height % 2 != 0) {
                    status.state = "format_mismatch";
                    status.detail = "odd interlaced height";
                    status.ready = false;
                    callbacks.set_status(status);
                    close_readers();
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    continue;
                }
                grain_rows = video.interlaced ? video.height / 2 : video.height;
                const uint64_t opened_head = video_domain.video_head();
                const bool still_quiet = quiet_stall && video_file == quiet_video && audio_file == quiet_audio && opened_head == quiet_head;
                const bool still_invalid = tai_now() < invalid_until && video_file == invalid_video && audio_file == invalid_audio;
                if (still_quiet || still_invalid) {
                    close_readers();
                    look_for_copy(config);
                    status.ready = false;
                    status.state = "no_signal";
                    status.detail = still_quiet ? "head stood still" : "flow is not valid";
                    callbacks.set_status(status);
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    continue;
                }
                quiet_stall = false;
                status.ready = true;
                status.state = "running";
                status.detail.clear();
                status.video_flow = video.flow_id;
                status.audio_flow = audio.flow_id;
                status.domain = video.domain_path;
                status.width = video.width;
                status.height = video.height;
                status.grain_rows = grain_rows;
                status.interlaced = video.interlaced;
                status.rate_fps = video.rate.den > 0 ? static_cast<double>(video.rate.num) / static_cast<double>(video.rate.den) : 0;
                callbacks.set_status(status);
                luma.assign(static_cast<size_t>(video.width) * static_cast<size_t>(grain_rows), kYBlack);
            } else {
                close_readers();
                status.ready = false;
                if (status.state != "format_mismatch") {
                    status.state = "waiting";
                    status.detail = error.empty() ? "no flow" : error;
                    callbacks.set_status(status);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
        }

        if (config.nmos_enable && callbacks.input_route) {
            const auto video_route = callbacks.input_route(true);
            const auto audio_route = callbacks.input_route(false);
            const bool routed = video_route.enable && !video_route.flow_id.empty() && audio_route.enable && !audio_route.flow_id.empty();
            const bool same = video_route.domain_id == bound_video.domain_id && video_route.flow_id == bound_video.flow_id
                && audio_route.domain_id == bound_audio.domain_id && audio_route.flow_id == bound_audio.flow_id;
            if (!routed || !same) {
                close_readers();
                quiet_stall = false;
                status.ready = false;
                status.state = routed ? "waiting" : "not_routed";
                status.detail = routed ? "route changed" : "waiting for IS-05";
                status.video_flow.clear();
                status.audio_flow.clear();
                callbacks.set_status(status);
                continue;
            }
        }

        FlowFileId now_video{};
        FlowFileId now_audio{};
        const bool missing = !flow_file_id(video.domain_path, video.flow_id, &now_video) || !(now_video == video_file)
            || !flow_file_id(audio.domain_path, audio.flow_id, &now_audio) || !(now_audio == audio_file);
        const uint64_t head = video_domain.video_head();
        const uint64_t now_ns = tai_now();
        if (head == stall_head) {
            if (stall_since == 0) {
                stall_since = now_ns;
            } else if (now_ns > stall_since && now_ns - stall_since >= static_cast<uint64_t>(std::max(config.hold_ms, 0)) * 1000000ULL) {
                if (!quiet_stall) {
                    callbacks.count_resync();
                    quiet_stall = true;
                    quiet_video = video_file;
                    quiet_audio = audio_file;
                    quiet_head = head;
                }
                close_readers();
                status.state = "no_signal";
                status.detail = "head stood still";
                status.ready = false;
                callbacks.set_status(status);
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
        } else {
            stall_head = head;
            stall_since = now_ns;
            quiet_stall = false;
        }
        if (missing) {
            callbacks.count_resync();
            close_readers();
            continue;
        }
        if (const uint64_t now_audio_head = audio_domain.audio_head(); now_audio_head != audio_stall_head || audio_stall_since == 0) {
            audio_stall_head = now_audio_head;
            audio_stall_since = now_ns;
        }
        if ((now_ns > stall_since + 1000000000ULL || now_ns > audio_stall_since + 1000000000ULL) && look_for_copy(config)) {
            callbacks.count_resync();
            close_readers();
            continue;
        }

        // Read every grain in order. A short stall (CPU contention) is caught up, because skipping the
        // grain with an event's first flash frame would report that event one frame off. Jump to the
        // head only when more than half the flow history behind, and count the grains passed over.
        const uint64_t max_lag = grain_count > 4 ? grain_count / 2 : 1;
        const bool jump = !have_cursor || head > cursor + max_lag;
        const uint64_t want = jump ? head : cursor + 1;
        if (jump && have_cursor && head > cursor + 1 && callbacks.count_input_skipped) {
            callbacks.count_input_skipped(head - cursor - 1);
        }
        bool flow_invalid = false;
        uint64_t grain_index = 0;
        if (!video_domain.copy_grain(want, 40000000, grain_rows, video.width, grain_count, &packed, &flow_invalid, &grain_index) || flow_invalid) {
            if (flow_invalid) {
                flow_was_invalid();
            } else if (have_cursor && video_domain.video_head() >= want) {
                // Written as invalid (the writer skipped it) or already overwritten: pass over it.
                cursor = want;
                if (callbacks.count_input_skipped) callbacks.count_input_skipped(1);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            continue;
        }
        cursor = want;
        have_cursor = true;
        // The commit as seen by the video watch; when the loop was already waiting for this grain the watch
        // may not have its mark yet, and the loop's own time is then the arrival.
        uint64_t video_arrived_ns = tai_now();
        if (const auto seen = video_watch.arrival_ms(want)) {
            video_arrived_ns = std::min(video_arrived_ns, static_cast<uint64_t>(std::llround(*seen * 1e6)));
        }
        note_preview_v210("input", packed.data(), video.width, grain_rows);
        unpack_v210_luma(packed.data(), video.width, grain_rows, luma.data(), video.width);
        VideoFormat tracked;
        tracked.token = video.interlaced ? "field" : "progressive";
        tracked.width = video.width;
        tracked.height = video.height;
        tracked.interlaced = video.interlaced;
        tracked.frame = video.interlaced ? Rate{std::max<int64_t>(1, pace.num), pace.den * 2} : pace;
        // A flow can come back with another raster or rate under the same id.
        const std::string flow_key = video.flow_id + " " + std::to_string(video.width) + "x" + std::to_string(video.height) + "@"
            + std::to_string(tracked.frame.num) + "/" + std::to_string(tracked.frame.den);
        if (tracker_flow != flow_key || !tracker || !pairer) {
            picture_reader.reset();qr_flash.reset();qr_flash_scan_ms=-1e30;
            tracker_width = tracker_height = 0;
            tracker.emplace(tracked, config.event_rate);
            const ReferenceInfo reference = current_reference(video.domain_id);
            const double period_ms = plan_period(tracked, config.event_rate).period_ms;
            pairer.emplace(period_ms, GradeWindows{config.pass_min_ms, config.pass_max_ms, config.warn_min_ms, config.warn_max_ms}, reference, "LIVE",
                config.test_id.empty() ? config.seed() : config.test_id);
            tracker_flow = flow_key;
            heard.clear(); heard_timecodes.clear();
            audio_window.clear();
            window_origin = 0;
            timecode_stream.reset(); signal_qr.reset(); qr_read_ms = -1e30;
        }
        const int64_t tai_ns = static_cast<int64_t>(time_of_index(pace, want));
        std::optional<QrDetection> qr_detection;
        if(tai_ns/1e6-qr_flash_scan_ms >= (signal_qr&&!signal_qr->qr_flash?500:100)) {
            qr_flash_scan_ms=tai_ns/1e6;
            qr_detection=decode_qr_signal(luma.data(),video.width,grain_rows,video.width);
            if(qr_detection&&qr_detection->payload.qr_flash) {
                const auto& next=qr_detection->payload;
                const bool changed=!signal_qr||!signal_qr->qr_flash||next.source_id!=signal_qr->source_id||
                    next.mode!=signal_qr->mode||next.rate!=signal_qr->rate||next.format!=signal_qr->format||
                    next.estimated_source!=signal_qr->estimated_source;
                if(changed) {
                    qr_flash.reset();timecode_stream.reset();audio_window.clear();heard.clear();heard_timecodes.clear();
                    const auto source=parse_video_format(next.format);
                    pairer.emplace(plan_period(*source,next.rate).period_ms,
                        GradeWindows{config.pass_min_ms,config.pass_max_ms,config.warn_min_ms,config.warn_max_ms},
                        current_reference(video.domain_id),"LIVE",config.test_id.empty()?config.seed():config.test_id);
                }
                signal_qr=next;qr_flash.observe(*qr_detection,tai_ns/1e6);
            } else if(qr_detection&&signal_qr&&signal_qr->qr_flash) {
                signal_qr.reset();qr_flash.reset();tracker.reset();report_signal();continue;
            }
        }
        report_signal();
        if(signal_qr&&signal_qr->qr_flash) {
            VideoObservation frame;frame.grain_index=int64_t(want);frame.time_ms=tai_ns/1e6;frame.tai_ns=tai_ns;
            frame.have_arrival=true;frame.arrival_ms=video_arrived_ns/1e6;
            frame.have_grain_time=true;frame.grain_tai_ns=int64_t(time_of_index(pace,grain_index));
            qr_flash.push(luma.data(),video.width,grain_rows,video.width,frame);
            for(auto& event:qr_flash.take_events())pairer->observe_video(event,signal_qr->offset_ms);
        } else {
        const auto picture = picture_reader.read(luma.data(), video.width, grain_rows, video.width, tai_ns / 1e6);
        const bool optical = !picture.canonical.empty();
        if (picture.located) {
            if (optical) { tracked.width = picture.width; tracked.height = picture.height; tracked.interlaced = false; tracked.frame = pace; }
        }
        auto qr_text = [&]() {
            auto text = decode_qr_text(luma.data(), video.width, grain_rows, video.width);
            if (!text && optical) text = decode_qr_text(picture.canonical.data(), picture.width, picture.height, picture.width);
            return text;
        };
        if (tai_ns / 1e6 - qr_read_ms >= 500) {
            qr_read_ms = tai_ns / 1e6;
            if (auto text = qr_text()) {
                if (auto next = parse_qr_payload(*text)) {
                    const bool changed = !signal_qr || next->test_id != signal_qr->test_id ||
                        next->source_id != signal_qr->source_id || next->mode != signal_qr->mode ||
                        next->timecode != signal_qr->timecode || next->rate != signal_qr->rate ||
                        next->format != signal_qr->format || next->estimated_source != signal_qr->estimated_source;
                    if (changed) {
                        timecode_stream.reset(); audio_window.clear(); heard.clear(); heard_timecodes.clear();
                        if (optical || next->estimated_source) if (auto source = parse_video_format(next->format)) {
                            tracked.frame = source->grain_rate(); tracked.interlaced = false;
                            if (!optical) tracked.height = grain_rows;
                        }
                        tracker.emplace(tracked, next->rate);
                        pairer.emplace(plan_period(tracked, next->rate).period_ms,
                            GradeWindows{config.pass_min_ms,config.pass_max_ms,config.warn_min_ms,config.warn_max_ms},
                            current_reference(video.domain_id), "LIVE", config.test_id.empty() ? config.seed() : config.test_id);
                    }
                    signal_qr = std::move(next);
                }
            }
            report_signal();
        }
        // The picture's strip counts source frames, not the camera/encoder's
        // frame rate. Keep received MXL timestamps for the measurement itself.
        if (signal_qr && (optical || signal_qr->estimated_source)) {
            if (auto source = parse_video_format(signal_qr->format)) {
                tracked.frame = source->grain_rate(); tracked.interlaced = false;
                if (!optical) tracked.height = grain_rows;
            }
        }
        if (picture.located && (tracker_width != tracked.width || tracker_height != tracked.height || tracker_optical != optical)) {
            tracker.emplace(tracked, signal_qr ? signal_qr->rate : config.event_rate);
            tracker_width = tracked.width; tracker_height = tracked.height; tracker_optical = optical;
        }
        if (signal_qr) tracker->configure(signal_qr->rate, signal_qr->timecode);
        VideoObservation observation;
        if (picture.located) {
            observation = tracker->push(optical ? picture.canonical.data() : luma.data(),
                optical ? picture.width : video.width, static_cast<int64_t>(want), static_cast<double>(tai_ns) / 1e6, tai_ns);
            if ((optical || (signal_qr && signal_qr->estimated_source)) && observation.event) observation.flags.push_back("optical_capture");
        }
        if (observation.event) {
            if (signal_qr) identify_video(observation, *signal_qr);
            observation.have_arrival = true;
            observation.arrival_ms = static_cast<double>(video_arrived_ns) / 1e6;
            observation.have_grain_time = true;
            observation.grain_tai_ns = static_cast<int64_t>(time_of_index(pace, grain_index));
            if (auto text = qr_text()) {
                if (auto qr = parse_qr_payload(*text)) {
                    if (qr->k == observation.seq) {
                        observation.have_set_time = true;
                        observation.set_tai_ns = qr->tk;
                    }
                }
            }
            pairer->observe_video(observation, config.offset_ms);
        }

        } // Legacy strip/fiducial path.
        const uint64_t audio_head = audio_domain.audio_head();
        // Stay inside the flow history (200 ms is 9600 samples). Older samples are already gone.
        const uint64_t keep_back = 8000;
        if (audio_cursor == 0 || audio_head > audio_cursor + keep_back || audio_cursor > audio_head + keep_back) {
            const uint64_t next = audio_head > keep_back ? audio_head - keep_back : 0;
            if (audio_follows && next > audio_cursor && callbacks.count_input_missing) callbacks.count_input_missing(next - audio_cursor);
            audio_cursor = next;
            audio_window.clear();
            window_origin = audio_cursor;
        }
        if (audio_head > audio_cursor) {
            const int frames = static_cast<int>(std::min<uint64_t>(audio_head - audio_cursor, 2000));
            std::vector<float> interleaved;
            if (audio_domain.copy_samples(audio_cursor + static_cast<uint64_t>(frames), frames, audio_channels, 20000000, max_read, &interleaved, &flow_invalid)
                && !flow_invalid) {
                const double audio_arrived_ms = static_cast<double>(tai_now()) / 1e6;
                if (audio_window.empty()) {
                    window_origin = audio_cursor;
                }
                mono.resize(static_cast<size_t>(frames));
                for (int frame = 0; frame < frames; ++frame) {
                    mono[static_cast<size_t>(frame)] = interleaved[static_cast<size_t>(frame * audio_channels + std::min(config.audio_channel, audio_channels - 1))];
                }
                const double block_start_ms = double(time_of_index(Rate{48000, 1}, audio_cursor)) / 1e6;
                timecode_stream.push(mono.data(), mono.size(), 48000, block_start_ms, audio_arrived_ms - frames / 48.0);
                const auto& packets = timecode_stream.scan();
                for (const auto& packet : packets) {
                    const auto key = std::make_pair(packet.source_id, packet.video_send_ns);
                    if (heard_timecodes.insert(key).second) {
                        auto observation = audio_observation(packet);
                        // The decoder reports chirp onset on the input sample timeline.
                        // Preserve that sample's MXL index time, not packet completion.
                        const auto relative_sample = static_cast<int64_t>(std::llround((packet.time_ms - block_start_ms) * 48.0));
                        const auto sample_index = static_cast<uint64_t>(std::max<int64_t>(0,
                            static_cast<int64_t>(audio_cursor) + relative_sample));
                        observation.have_grain_time = true;
                        observation.grain_tai_ns = static_cast<int64_t>(time_of_index(Rate{48000, 1}, sample_index));
                        if (const auto seen = audio_watch.arrival_ms(sample_index)) observation.arrival_ms = *seen;
                        pairer->observe_audio(observation);
                    }
                }
                audio_window.insert(audio_window.end(), mono.begin(), mono.end());
                const size_t keep = 48000;
                if (audio_window.size() > keep) {
                    const size_t drop = audio_window.size() - keep;
                    audio_window.erase(audio_window.begin(), audio_window.begin() + static_cast<std::ptrdiff_t>(drop));
                    window_origin += drop;
                }
                AudioDetectConfig detect;
                detect.chirp = chirp_from(config);
                detect.threshold = config.audio_threshold;
                detect.period_ms = plan_period(tracked, config.event_rate).period_ms;
                const Rate audio_rate{48000, 1};
                detect.timeline_origin_ms = static_cast<double>(time_of_index(audio_rate, window_origin)) / 1e6;
                AudioDetector detector(detect);
                const auto hits = ((signal_qr && signal_qr->timecode) || !packets.empty())
                    ? std::vector<AudioHit>{} : detector.detect(audio_window.data(), audio_window.size(), window_origin);
                for (const auto& hit : hits) {
                    if ((signal_qr && signal_qr->timecode) || !packets.empty()) break;
                    const int64_t key = static_cast<int64_t>(std::llround(hit.sample_pos));
                    if (!heard.insert(key).second) {
                        continue;
                    }
                    AudioObservation heard_hit;
                    heard_hit.chirp_id = hit.chirp_id;
                    heard_hit.time_ms = hit.time_ms;
                    heard_hit.tai_ns = static_cast<int64_t>(std::llround(hit.time_ms * 1e6));
                    heard_hit.correlation = hit.correlation;
                    heard_hit.level_dbfs = hit.level_dbfs;
                    heard_hit.clipped = hit.clipped;
                    heard_hit.quality = hit.quality;
                    heard_hit.duplicate = hit.duplicate;
                    heard_hit.ambiguous = hit.ambiguous;
                    heard_hit.have_arrival = true;
                    heard_hit.arrival_ms = audio_arrived_ms;
                    const auto sample_index = static_cast<uint64_t>(std::llround(std::max(0.0, hit.sample_pos)));
                    heard_hit.have_grain_time = true;
                    heard_hit.grain_tai_ns = static_cast<int64_t>(time_of_index(Rate{48000, 1}, sample_index));
                    if (const auto seen = audio_watch.arrival_ms(sample_index)) heard_hit.arrival_ms = *seen;
                    pairer->observe_audio(heard_hit);
                }
                audio_cursor += static_cast<uint64_t>(frames);
                audio_follows = true;
                while (heard_timecodes.size() > 128) heard_timecodes.erase(heard_timecodes.begin());
                if (heard.size() > 128) {
                    heard.erase(heard.begin());
                }
            } else if (flow_invalid) {
                flow_was_invalid();
                tracker.reset();
                pairer.reset();
                tracker_flow.clear();
                continue;
            }
        }
        if (pairer) {
            pairer->set_reference(current_reference(video.domain_id));
            pairer->set_live_stream(true);
            pairer->set_sender_calibration(signal_qr ? signal_qr->calibration : SenderCalibration{});
            for (const auto& event : pairer->poll(static_cast<double>(tai_now()) / 1e6)) {
                {
                    std::lock_guard lock(caption.mu);
                    caption.grade = event.grade;
                    caption.state = event.grade == "invalid" || !event.av_offset_ms ? "NO EVENTS" : "RUNNING";
                    if (event.av_offset_ms && event.grade != "invalid") {
                        const OffsetWords words = describe_offset(*event.av_offset_ms);
                        caption.number = words.number;
                        caption.sentence = words.sentence;
                        caption.event_ms = event.video_time_ms;
                        caption.trend.push_back(*event.av_offset_ms);
                        if (caption.trend.size() > 120) {
                            caption.trend.erase(caption.trend.begin());
                        }
                    } else {
                        caption.number.clear();
                        caption.sentence = event.reason;
                        caption.event_ms = event.video_time_ms;
                    }
                    if (event.video_latency_ms || event.audio_latency_ms) {
                        caption.latency = (event.latency_estimated ? "estimated video " : "video ") + (event.video_latency_ms ? std::to_string(*event.video_latency_ms) : std::string("–"))
                            + " audio " + (event.audio_latency_ms ? std::to_string(*event.audio_latency_ms) : std::string("–"));
                    } else {
                        caption.latency = "reference: unknown";
                    }
                    caption.stamp = std::to_string(static_cast<long long>(event.video_time_ms));
                    caption.count = std::to_string(event.seq);
                }
                callbacks.add_event(event);
            }
        }
    }
    close_readers();
    if (audio_watch_thread.joinable()) {
        audio_watch_thread.join();
    }
    if (video_watch_thread.joinable()) {
        video_watch_thread.join();
    }
    if (result_thread.joinable()) {
        result_thread.join();
    }
}

} // namespace

void run_live_media(std::atomic<bool>& stop, LiveCallbacks callbacks)
{
    struct PreviewLife {
        PreviewLife() { start_preview_worker(); }
        ~PreviewLife() { stop_preview_worker(); }
    } preview_life;
    const Config config = callbacks.copy_config();
    if (config.role == "generator") {
        run_generator(stop, callbacks);
    } else if (config.role == "analyzer") {
        run_analyzer(stop, callbacks);
    }
    (void)preview_life;
}

} // namespace avsync
