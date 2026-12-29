#include "domain.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

// Watches the head of one MXL flow with an own reader, every half millisecond, and prints one JSON line:
// first_ms (TAI of the first head seen), heads, skipped (video: grains that were never the head) and
// min_lead_ms (the smallest distance of the head before the present; below 0 a reader got it too late).
int main(int argc, char** argv)
{
    if (argc != 5) {
        std::cerr << "usage: avsync-flow-watch <domain-dir> <flow-id> video|audio <seconds>\n";
        return 78;
    }
    const bool video = std::string(argv[3]) == "video";
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int64_t>(1000 * std::atof(argv[4])));
    avsync::Domain domain;
    avsync::Rate rate{48000, 1};
    bool open = false;
    uint64_t last = 0, heads = 0, skipped = 0;
    double first_ms = 0, min_lead = 1e9;
    while (std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::microseconds(500));
        avsync::FlowFileId files{};
        if (!open) {
            open = avsync::flow_file_id(argv[1], argv[2], &files) && domain.open(argv[1], nullptr)
                && (video ? domain.create_video_reader(argv[2], nullptr, &rate, nullptr, nullptr, nullptr) : domain.create_audio_reader(argv[2], nullptr, nullptr, nullptr));
            continue;
        }
        const uint64_t head = video ? domain.video_head() : domain.audio_head();
        const double now = static_cast<double>(avsync::tai_now()) / 1e6;
        if (head == 0) continue;
        if (last == 0) first_ms = now;
        if (head != last) {
            if (video && last != 0 && head > last + 1) skipped += head - last - 1;
            ++heads;
            last = head;
        }
        // Video: the next grain must be there before its own time. Audio: the head is the end of the samples.
        const double due = static_cast<double>(avsync::time_of_index(rate, video ? head + 1 : head)) / 1e6;
        min_lead = std::min(min_lead, due - now);
    }
    std::cout.precision(15);
    std::cout << "{\"first_ms\":" << first_ms << ",\"heads\":" << heads << ",\"skipped\":" << skipped << ",\"min_lead_ms\":" << (heads ? min_lead : 0) << "}\n";
    return heads ? 0 : 1;
}
