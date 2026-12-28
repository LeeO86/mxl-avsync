# mxl-avsync — Implementation plan

## Tap to focus (mobile, unreleased, 2026-11-07)

Maintainer decision: a quick tap on the Measure camera picture re-runs the
1.5 s automatic exposure/focus/white-balance step metered on the tapped spot,
then locks exactly as at start (§12 and `docs/mobile-native.md` only describe
the full-frame lock). Addition, not a change to the lock: frames and audio
from the tap to the lock are dropped and the analyzer is reset at the lock, so
no reading uses the refocus window. The JS side reuses the restart path but
keeps the held reading (greyed) instead of clearing it. Taps are ignored while
a calibration flow is open (aim, clap, review), because the reset at the lock
would cut a running take. Maintainer decision (same day): the hold applies to
every 1.5 s auto step, so camera start and Restart also drop the auto-step
frames and start the analyzer fresh at the lock, and Restart meters at the
centre again (iOS point of interest 0.5/0.5, Android default regions). Android
Restart now re-runs the auto step and lock like iOS. If the lock fails, the
hold still ends and analysis continues with the focus it has. The native
parts (iOS point conversion, Android region mapping and high-speed AF cancel)
were not compiled or run on a device in this change.

## Diagnostic TestFlight delivery (2026-11-01)

After local validation the maintainer explicitly authorized one EAS Cloud build
and TestFlight submission for gathering 240-fps diagnostics. Mobile 2.0.8 (10)
is built from `d30160fa8e96f364ec22df6c1d713625ffa0338e`, merged through PR #59
as `3affb0ea5188f0afc9880c1a619ccc1e7fdd8e53` with an identical app/core tree.
The signed store artifact includes adaptive QR scheduling, sparse acquisition,
phase profiling and diagnostic sharing and excludes test-only preview access.
Camera mode remains selectable; no phone installation, source-pipeline update
or physical timing validation is performed by this distribution. The earlier
local-only preparation notes below describe that stage before this explicit
release request. Ongoing development still uses local builds by default.

## Event-focused phone capture at 240 fps (local work, 2026-11-01)

Maintainer requests profiling and a fast all-frame path with deeper work only
near real flashes. Existing sparse photometry already reads only finder/panel
samples; the local baseline at 240 fps measured sub-microsecond median black
probes and about 14-microsecond white processing on the development Mac. These
are core-only CPU costs, not phone callback or physical-timing measurements.

Remove unchanged identity-match retries on black frames and stop comparing a
candidate at its first contradictory module, preserving the exact zero-wrong/
80%-known gate. All original frame/arrival timestamps and late-QR matching stay.
Only QR-worker scheduling uses prior edges/declared rate: prefer the pre-pulse
and post-transition window, wait for the eligible 25-ms identity interval, and
refresh geometry within 350 ms. Unknown/lost geometry reacquires at the existing
100-ms retry cap. Every capture frame still receives a cheap flash probe, so
early/late or unexpected flashes cannot be excluded by a predicted window.

The live view opts into throttled full-raster acquisition on unidentified scenes;
once a real legacy pose or QR is acquired, its normal path resumes. Calibration
remains full rate and does not run QR searches. Core/native callers retain the
old default. Capture telemetry mutates duration rings in place to avoid array
COW allocation, and distinguishes buffer lock/probe/unlock, Vision revisions,
QR application and housekeeping. Bounded core counters and normalized flash
photometry traces expose observed edges versus accepted identities without raw
media or predicted events. No source/container version, numeric smoothing,
TestFlight installation, EAS Cloud build or pipeline rollout is implied.

Validation covers adaptive/fixed QR cadence at 60/120/240 fps and 1/2 Hz with
unexpected ±35-ms pulse shifts; original timestamp/identity gates; native
AVFoundation acquisition/latency/calibration; local Release builds. Actual
sustained 240-fps phone delivery still requires the physical same-setup run.

## Clock clarity and capture diagnostics (local preparation, 2026-11-01)

Maintainer reports the clock status increasing 0.1 ms per two seconds and
confirms it is the ± display. This exactly matches the declared 50-ppm holdover
allowance; it is not measured phone drift. Keep the existing UTC mapping,
five-minute expiry and qualification policy; separate fixed sample uncertainty
from the assumed age allowance in UI and acquisition metadata. Independent
repeat checks compare at a common native time with combined sample uncertainty;
network/server effects remain possible. In-flight checks are invalidated when
time settings change, as already done for foreground changes.

Finish the on-device A/B diagnostics: show delivered camera fps, PTS gap window,
capture callback and snapshot/worker timings, latest paired-event bracket and
overlapping drop counters. Share metadata-only current/held snapshots without
calibration media or silently re-correcting old readings. No detector/onset
smoothing, new protocol or container version. Keep the current physical test
setup unchanged while the maintainer compares TestFlight build 9.

Validation uses JS regressions, actual native fake-server SNTP, production JS
export and a local iOS Release build. Visual and physical timing validation stay
separate. Per maintainer instruction there is no EAS Cloud build, publication or
TestFlight upload for this work; mobile version remains 2.0.8 with unreleased
source changes. Android capture/generator and the two-device acquisition wizard
remain separate ports/workflows, not claimed by these diagnostics.

This plan comes before any code. It is updated as the work goes on: every decision and every deviation from `SPECIFICATION.md` is recorded here, as in the sibling repos.

## Status (2026-10-24)

Core, file tools, the serve control plane, the live MXL reader and writer, the PTP status reader, QR decode with zxing-cpp 2.3.0, and the container image are implemented. `avsync-core` does not link libmxl. `mxlio/` is linked only into `mxl-avsync` when `find_package(mxl)` succeeds. `/readyz` is 200 once the video and audio flows are open on a tmpfs domain. This repo reads and writes MXL flows and files only. It does not implement ST 2110, SRT, SIP, fabrics or WebRTC. The ST 2110 hour run goes through `mxl-st2110-gateway` (generator → MXL → gateway → network → gateway → MXL → analyzer). SRT and SIP/G.711 live inputs arrive as MXL flows from the sibling gateways. File-mode H.264 and G.711 are test aids only. Stage 2 is "use the sibling gateways, test the matrix", with no transport code here. The phone app remains later and does not block live MXL. Decisions of §18 still hold, including the rewritten path decision. Deviations and limits are below.

## Pins

| Component | Pin |
| --- | --- |
| MXL | `dmf-mxl/mxl` `release/v1.1` at `218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7`, `-DMXL_ENABLE_FABRICS_OFI=OFF`; one `MXL_REF` in `docker/Dockerfile` and `.github/workflows/ci.yaml` |
| nmos-cpp | `fe303849527394b03bdedc8f161f377fe458bb62` (the siblings' commit) |
| Blend2D, DejaVu Sans | the versions mxl-multiviewer uses |
| FFmpeg | Ubuntu 24.04 system libraries (file mode, transcode tests) |
| zxing-cpp | 2.3.0, readers only, fetched at configure time. Encode stays Nayuki |
| Nayuki QR, pocketfft, doctest | vendored |

## Rules for every milestone

The definition of done of the draft (§15 there): code, tests that ran with their real results, updated documentation (README, SPECIFICATION where it changed, this plan), known limits, and the next concrete step. No accuracy is claimed that a test has not shown. Each milestone ends with a short summary in this file: what was built, changed files, tests and results, limits, next step.

## Milestones

The order follows the draft's phases, merged into the siblings' milestone pattern. The phone app is last (M-P0 to M-P2) and starts only after 1.0.

### M0: event model and audio core (draft phases 0–2)

Goal: the measuring core without any media library, with real numbers.

- Repository scaffold, CMake, CI (core only at first), doctest, `AGENTS.md`.
- `schemas/`: QR payload, manifest, result, event log (JSON Schema 2020-12) and their validation tests.
- `avsync-core`: event plan (grain grid at 25/50/59.94p and 1080i25, offsets, sweep, determinism), sign convention, grading, statistics, uncertainty model.
- Chirp synthesis (four shapes, sub-sample placement, sample-index purity).
- Matched-filter detector (pocketfft, parabolic interpolation, chirp id, quality, missing/duplicate/ambiguous).
- The robustness suite of SPECIFICATION §14.1 for audio (level, noise, AGC, band-pass, resampling, G.711 μ-law/A-law as a table-codec test aid, gaps, cross-confusion) with a results table: timing error p50/p99 and detection rate per condition.
- Decide: chirp shapes, default threshold, the uncertainty table. Record them here.

Exit: the audio detector meets ≤ 0.1 ms p99 timing error on the clean PCM path and ≥ 99 % detection at SNR 10 dB and through the G.711 test aid; or this plan records what it reaches and the spec is adjusted before M1.

### M1: test picture and the file tools (draft phases 3–4: the draft's MVP)

- Picture composition with Blend2D: static layer, timing marker, Gray strip, sweep bar, counters, QR (Nayuki), TEST SIGNAL, fiducials; v210 and 8-bit RGB for files.
- Marker detector on luma (thresholds from the reference blocks, Gray decode, parity, drops and duplicates, quality) and its synthetic-frame tests.
- QR decode with zxing-cpp.
- `mxl-avsync generate`: MOV + ProRes 422 HQ + PCM 24-bit by default, MP4/MKV/AAC/H.264 variants; manifest; the container check (SPECIFICATION §9.3).
- `mxl-avsync analyze`, `validate`, `merge`: decode with FFmpeg keeping PTS, pairing, grading, statistics, human and JSON reports, `--fail-on`.
- `tests/integration/file.sh`: offsets 0, +35, −35, a sweep, inserted delays, and the file-mode test aids of SPECIFICATION §13 (H.264 bitrates, scaling, frame-rate conversion, resampling, level, AGC, G.711). Those codecs are test aids, not live inputs. Results into `docs/test-matrix.md`.
- Decide the container default from the round-trip results; record it here.
- First container image (CLI only) on `main` (`nightly-dev`).

Exit: the MVP criteria 1–9 of the draft (§13 there) hold for files; criterion 10 (no routing) is trivially true here and is proven for live in M2.

### M2: live generator on MXL

- Config (env > file > defaults, exit 78), state directory, exit codes, roles, `serve`.
- MXL: own output domain (G2), video writer (TAI paced, static layer copy + changing parts), audio writer (blocks ahead of TAI, pure sample function), flow tokens on format change.
- NMOS node with the two senders, labels, test-signal tag and description, UUIDv5 ids.
- REST for the generator, mute and stop/start, `TEST SIGNAL ACTIVE`; `/livez`, `/readyz`, `/metrics` (all families at 0 from the start).
- Measure: drawing cost per grain and CPU at 1080p50 and 2160p50.
- `tests/integration/live.sh` part 1: flows exist, events at the right indices (read back with a test reader), mute, stop/start, SIGTERM.

Exit: a routed generator shows the test picture on a multiviewer tile and the chirps on a monitor in the lab; the indices of the marker changes and chirp centres match `T_k` exactly in the test reader.

### M3: live analyzer on MXL

- Video and audio readers: no grain copy, regions only, torn-read check, arrival stamping, batch-commit detection, recreated-flow reopen with a fresh MXL instance, grain size check, interlaced (field) handling, `waiting`/`no_signal`/`format_mismatch`.
- QR worker, pairer (ids, ±2 periods, `out_of_range`), index and arrival times, latencies and index shifts, grading (median of N, stale), statistics windows, event log with rotation.
- NMOS receivers (IS-05 with BCP-007-03), route persistence and restore.
- REST for measurement, events, statistics, grading; WebSocket.
- Test tool `tests/tools/avsync-shift`: an MXL relay that delays audio or video by n ms or drops/duplicates frames, for the controlled-delay rows of the matrix.
- `tests/integration/live.sh` part 2: offsets 0/+40/+80 and their grades, +20 ms through the shift tool, generator restart → reopen, mute → invalid, restored routes.
- Measure: reader wake-up resolution (the arrival-time part of the uncertainty) and CPU per analyzer.

Exit: in the lab the MXL reference path measures 0 ms ± the M0 audio resolution for 1 h at 1080p50 and 1080i25, with latency figures and their uncertainty.

### M4: operator outputs

- Result video flow (960×540 at 25 Hz, redraw 5 Hz, TAI-paced writer, state texts).
- Web UI (Vue 3, family look): generator and analyzer tabs of SPECIFICATION §16.1.
- Widgets `avsync` and `generator` with the B.2 contract (CORS, CSP, messages, themes).
- Config export and import, `KEY=value` export.
- `deploy/grafana/mxl-avsync.json` and the alert proposal (SPECIFICATION §16.6) in `deploy/prometheus/avsync-rules.yaml`.

Exit: an operator sees the grade in the widget on an operator screen and on a multiviewer tile; a forced +80 ms offset turns both red and fires the alert in a local Prometheus.

### M5: hardening and release 1.0.0

- No ST 2110, SRT or SIP code. The hour run is not a task of this repo: it goes through `mxl-st2110-gateway` (generator → MXL → gateway → network → gateway → MXL → analyzer). When that lab is run, the numbers can be copied into `docs/test-matrix.md` with the gateway version. SRT and SIP/G.711 live inputs are MXL flows from the sibling gateways.
- Performance of both roles on both host classes (8-core AVX2 desktop CPU; Skylake-SP server) into `docs/performance.md`; catalog resources from it.
- AMWA IS-04-01, IS-05-01, IS-05-02, BCP-007-03-01 (`tests/nmos/amwa.sh`).
- Container image with OCI and MXL labels, tags, Compose demo (registry stand-in, generator, analyzer, a monitor), `deploy/k8s/` for both roles.
- README (settings, ports, exit codes, API, widgets, CLI, platform notes), CHANGELOG, NOTICE (licences checked).
- Platform hand-off as a note to the platform maintainers (they own that repo): the two catalog types, the chart type, the dashboard rows, the alert rules, the measured resources (SPECIFICATION §17).
- Release 1.0.0 with the platform release notes (Appendix B.3), metric names listed.

Exit: 1.0.0 released; a test production with one generator and two analyzers comes up and down cleanly on the platform.

## After 1.0

| Release | Work |
| --- | --- |
| 1.1 | Use the sibling gateways and test the matrix. No transport code in this repo. The ST 2110 hour run goes through `mxl-st2110-gateway`. SRT (`mxl-srt-gateway`) and SIP/G.711 arrive as MXL flows. Cross-node movement is `mxl-fabrics-agent`; this repo only merges analyzer results it already has. File-mode H.264 and G.711 stay test aids |
| 2.0 | the phone app (M-P0 to M-P2 below) |
| later | per-channel sequences (channel-swap test), lip-sync on programme material, IS-07 events |

### M-P0: phone platform spike (after 1.0; fiducial search is already in the tree)

- Expo dev build with one native module per platform; `avsync-core` compiled in (iOS Objective-C++, Android NDK/JNI).
- Measure on at least two iOS and three Android models: can video frames and audio input be timestamped on one clock (iOS host time; Android `REALTIME` sensor timestamps and AAudio/Oboe), at what frame rate, with what jitter.
- Decide: Expo with native modules stays, or native apps (the draft's rule: precise capture timestamps over code reuse). Record it here.

Exit: a documented answer per device class, and the decision.

### M-P1: calibration rig and method

- The LED + piezo reference device (microcontroller, parts list, firmware in `mobile-app/calibration/`), its own timing checked with an oscilloscope.
- Calibration procedure in the app: measure the rig, store the capture offset per model and OS with date, method, count and spread; expiry rules.
- `docs/calibration.md`.

Exit: repeat calibrations of one phone agree within their stated spread.

### M-P2: the app

- Camera + microphone capture, fiducial search, rolling-shutter row time, marker and chirp detection, pairing, grading with the analyzer's windows, statistics, local storage, comparison, export of the result JSON.
- UI of SPECIFICATION §12.1: offset with sign and sentence, quality, calibration state (uncalibrated in orange, no grade colour).
- Validation on real devices at a monitor fed by a generator with known set offsets (0, ±40 ms), against the live analyzer on the same feed.
- Store builds (TestFlight, internal Play track) — `TODO_` accounts.

Exit: calibrated phones agree with the live analyzer within their stated uncertainty on the validation set.

## Decisions

1. AV offset and latency are separate; latency only with a TAI/PTP reference (SPECIFICATION §3).
2. Offsets on index times, latencies on arrival times (§3.3).
3. Video events exactly on grain origins; no sub-frame video claims in 1.0 (§3.4).
4. Pairing by identity (Gray strip + four chirp shapes), ±2 periods (§4.3).
5. One dependency-free core for CLI, media function and phone (§1, §15).
6. One image, two catalog types, one role per process (§2.1, §17.2).
7. One measuring point per analyzer instance (§7.4).
8. Grading windows −5…+15 pass, −40…+60 warn, else fail; on the median of 10 events (§8.3).
9. No preview stream, no MediaMTX: the picture is in MXL, the result is numbers and a small flow.

## Deviations

1. **Text is Blend2D 0.21.2 with DejaVu Sans 2.37**, the same pin mxl-multiviewer uses. Blend2D and the asmjit in its release tarball are fetched at configure time and linked statically. The font file is `third_party/dejavu/DejaVuSans.ttf`, embedded by `cmake/EmbedBytes.cmake`. `draw_text` still writes white luma into the black boxes. Marker, strip, fiducials and QR are unchanged.
2. **QR decode is zxing-cpp 2.3.0, the decoder named in the spec.** The earlier quirc deviation is closed. Encode is still Nayuki, error correction M. `avsync-core` does not link zxing. Writers are off, so the bundled zint encoder is not built.
3. **The NMOS node is nmos-cpp `fe303849` when `AVSYNC_WITH_NMOS` is on.** Ids stay `mxl-avsync/<seed>/...` from `util/uuid.cpp`. DNS-SD is off unless `NMOS_DNS_SD=true`. MXL connection resources are IS-05 v1.2, which is the version this pin implements for `urn:x-nmos:transport:mxl`. The process does not send IS-05 to another device. A build without nmos-cpp keeps the small in-tree node.
4. **libmxl is linked only into `mxl-avsync`, through `mxlio/`.** `avsync-core` stays free of it. The pin is `MXL_REF=218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7`, built with vcpkg the way mxl-scopes builds it (`-DMXL_ENABLE_FABRICS_OFI=OFF`). A build without that package still runs the file tools and leaves `/readyz` at 503.
5. **Interlaced file pictures are not a separate mux path yet.** The event plan for 1080i25 is tested (events on first fields, even period). The file generator's exercised rasters are progressive.

## What was measured

- Clean PCM p99 timing error ~0 ms; SNR 10 dB and the G.711 table-codec test aid detection 100 %. Threshold stays 0.5. Chirp shapes stay as specified. Audio uncertainty at correlation ≥ 0.95 is 0.10 ms so the band-pass row (p99 0.054 ms) is covered. Details: `docs/test-matrix.md`.
- MOV + ProRes + PCM: offsets 0, +35, −35 and a sweep, deviation within 1 ms, container checks pass (video 1/50, audio 1/48000). An ffmpeg `adelay` of 20 ms reads back as +20.0 ms.
- H.264 + AAC is not exact (about −19 ms on a 3 s 720p50 clip) and is only offered with `--allow-container-shift`.
- `serve`: `/livez` 200, `/readyz` 503 without flows, metrics families present at 0, widget CSP and no `X-Frame-Options`, unknown widget 404, bad parameter 400, invalid config 78, SIGTERM 143.

## Stages 2 and 3 (2026-10-24)

Stage 2 is no longer a transport milestone. It is: use the sibling gateways and test the matrix. Nothing in this repo speaks ST 2110, SRT, SIP or fabrics. What is already in the tree:

- Fiducial search (`locate_picture`, `read_located_marker`) and `analyze --locate`.
- File-mode H.264 at 1/4/10 Mbit/s and G.711 PCMU/PCMA at 8 kHz (`tests/integration/stage2.sh`). These are test aids (FFmpeg), not live inputs.
- Merge of two analyzer results: CLI `merge` and `POST /api/v1/merge`, using arrival time when both sides are `tai-ptp`. The fabrics agent is not in this repo.
- Phone core: rolling-shutter row time, 90-day calibration, `PhoneSession`. Expo UI, display rules, and the LED/piezo firmware are in `mobile-app/`.

6. **No ST 2110, SRT, SIP or fabrics transport in this repo.** The hour run goes through `mxl-st2110-gateway`: generator → MXL → gateway → network → gateway → MXL → analyzer. SRT and live SIP/G.711 arrive as MXL flows from the sibling gateways. File-mode H.264 and G.711 are test aids only.
7. **The phone UI is not executed on a device here.** Capture sources for iOS (host clock) and Android (`REALTIME` sensor timestamps) are in `mobile-app/modules/avsync/`. They are not compiled by CMake.
8. **PTP state is the HTTP document at `AVSYNC_PTP_STATUS_URL`.** The sibling trees do not include a PTP reader, so this repo keeps the URL it already had. Only `http://` is fetched. The body is `{"sync_state":"locked"|"unlocked"|"unknown","accuracy_ns":"..."}`. Anything else, including a missing URL, leaves `sync_state` `unknown` and does not invent a latency.

The on-screen sync scale is a moving square, not the configured offset. Each step is one frame. At 1080p50 and 2/s that is ±240 ms, one tick per frame, crossed once per event: red while early, white at 0, green while late. The analyzer still reads only the marker block and the Gray strip. Under the centre square, a PNG or GIF sits immediately left of the source name, with `AVSYNC_SUBTITLE` on the next line (`--subtitle`, `PATCH /api/v1/generator`). `assets/app-icon.svg` is the app icon. The phone store and adaptive icons, the web favicon, touch icon, and header mark, and the test-signal mark are rasters of that file.

## Limits

- No transport code: not ST 2110, not SRT, not SIP, not fabrics, not WebRTC. Sibling repos move those flows onto MXL. This process only reads and writes MXL flows and files.
- The hour run is a lab through `mxl-st2110-gateway`, not a binary or a CI job here.
- File-mode H.264 and G.711 measure the detectors. They are not a substitute for a live gateway.
- Latency is filled only when `sync_state` is `locked` and the QR on the event grain names that event's `T_k`. An unknown or unlocked clock leaves `video_latency_ms`, `audio_latency_ms`, the index shifts and `av_offset_arrival_ms` absent. On this closed loop the generator writes audio `AVSYNC_AUDIO_LEAD_MS` ahead, so `audio_latency_ms` can be negative.
- `mxl-avsync paths` names `sibling-gateways` for ST 2110, SRT, SIP and fabrics. It does not list `srt-live`, `g711-sip`, `st2110-loop` or `fabrics-cross-node`.
- The phone UI has not been run on a device. Phone work does not block live MXL.

## Live MXL (2026-10-24)

Command, from a build configured with `-DCMAKE_PREFIX_PATH="/opt/mxl;/tmp/mxl/build/vcpkg_installed/x64-linux"`:

```
LD_LIBRARY_PATH=/opt/mxl/lib:/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  BIN=/tmp/avsync-live/mxl-avsync SAMPLE=/tmp/avsync-live/avsync-sample-flow \
  bash tests/integration/live.sh
```

Output:

```
offset 35: 3585748694 35.000244140625 warn
offset 0: 3585748696 0.000244140625 pass
offset -35 after reopen: 3585748698 -35.00048828125 warn
interlaced field grain
{"grain_rows":540,"height":1080,"interlaced":true,"media_ready":true,"width":1920}
index=89643717482 bytes=2764800 grain_rows=540 width=1920 height=1080 interlaced=1 valid=1
live.sh ok
```

The three offsets are the newest paired event after each generator start (1080p50, 2/s) on `/dev/shm`. The analyzer's expected offset was 0, so 35 ms and −35 ms grade warn and 0 ms grades pass. The interlaced grain is one field: 540 rows, 2 764 800 bytes, `interlaced_tff`. No latency is claimed.

## Result picture and JPEG previews (2026-10-24)

The analyzer writes a second flow, `uuid_v5("mxl-avsync/<seed>/flow/result/<format>")`, default 960×540 at 25/s. The picture is redrawn at 5 Hz. JPEG snapshots of the generated flow and the incoming flow are encoded on a worker thread, about once a second. `GET /api/v1/preview/input.jpg` and `GET /api/v1/preview/generated.jpg` return `image/jpeg`, or 404 `{"error":"no frame yet"}`. The web UI reloads both URLs once a second. There is no preview stream.

Same command as the closed loop above. The run that included the new checks printed:

```
offset 35: 3585749982 35.0 warn
jpeg 24287 bytes http://127.0.0.1:18480/api/v1/preview/generated.jpg
jpeg 24115 bytes http://127.0.0.1:18482/api/v1/preview/input.jpg
jpeg 5537 bytes http://127.0.0.1:18482/api/v1/preview/generated.jpg
index=44821874778 bytes=1382400 grain_rows=540 width=960 height=540 interlaced=0 valid=1
offset 0: 3585749984 0.0 pass
offset -35 after reopen: 3585749986 -35.0 warn
live.sh ok
```

The generator's input preview was HTTP 404 `no frame yet`. The analyzer result flow was 960×540, one progressive grain, 1 382 400 bytes. The analyzer's generated JPEG is that result tile; its input JPEG is the test signal it is reading.

## NMOS node (2026-10-24)

No registry and no mDNS. DNS-SD left at its default, off.

```
LD_LIBRARY_PATH=/opt/mxl/lib:/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  BIN=/tmp/avsync-nmos/mxl-avsync bash tests/integration/nmos.sh
```

```
node id 436cc13d-3c14-51cf-8bbb-6864a81d4368
sender flow 6f6cc5dc-a56c-52e0-89aa-db6d881bb860 domain d69b8f98-1ebb-58ae-9d82-2af8234d9f3e
analyzer ready after IS-05
taken port exits 75
nmos.sh ok
```

The node id is UUIDv5 of `mxl-avsync/nmos-gen/node`. Senders use `urn:x-nmos:transport:mxl` with empty `interface_bindings`. Activating the analyzer's video and audio receivers with the generator's domain and flow ids made `/readyz` 200 and `input_state` running. A second process on the same NMOS port exited 75. The AMWA nmos-testing suite was not run: this VM has no Docker, and a registry is not started with mDNS on the host network.

## PTP state (2026-10-24)

`serve` polls `AVSYNC_PTP_STATUS_URL` about once a second. `GET /api/v1/status` returns `ptp.sync_state` and `ptp.accuracy_ns`. Analyzer events copy that pair into `reference`. `mxl_avsync_reference_sync{type="tai-ptp",state="locked|unlocked|unknown"}` is 1 for the current state. `video_latency_ms` and `audio_latency_ms` stay absent: this build does not record arrival time, and index time is not used as a latency.

Command:

```
BIN=/tmp/avsync-live/mxl-avsync \
  VCPKG_LIB_DIR=/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  bash tests/integration/ptp.sh
```

Output:

```
ptp.sh work /dev/shm/avs-ptp-kMAjYi
locked:
{"audio_enable":true,"audio_flow":"0f194ea0-4d93-5fd2-94ab-29a1423af8ae","detail":"","grain_rows":1080,"height":1080,"input_state":"running","interlaced":false,"media_ready":true,"nmos_registered":false,"ptp":{"accuracy_ns":"80","sync_state":"locked"},"result_domain":"/dev/shm/avs-ptp-kMAjYi/ana","result_flow":"9f8fdeea-a396-5da3-b9ba-cbba87431431","role":"analyzer","stopped":false,"video_flow":"f92c7353-5c57-5238-851e-5ed47a25f0fd","width":1920}
event:
3585761511 0.0 pass locked 80
empty url:
{"audio_enable":true,"audio_flow":"","detail":"no flow","grain_rows":0,"height":0,"input_state":"waiting","interlaced":false,"media_ready":false,"nmos_registered":false,"ptp":{"accuracy_ns":"unknown","sync_state":"unknown"},"result_domain":"/dev/shm/avs-ptp-kMAjYi/empty","result_flow":"9f8fdeea-a396-5da3-b9ba-cbba87431431","role":"analyzer","stopped":false,"video_flow":"","width":0}
dead url:
{"audio_enable":true,"audio_flow":"","detail":"no flow","grain_rows":0,"height":0,"input_state":"waiting","interlaced":false,"media_ready":false,"nmos_registered":false,"ptp":{"accuracy_ns":"unknown","sync_state":"unknown"},"result_domain":"/dev/shm/avs-ptp-kMAjYi/dead","result_flow":"9f8fdeea-a396-5da3-b9ba-cbba87431431","role":"analyzer","stopped":false,"video_flow":"","width":0}
https refused:
{"audio_enable":true,"audio_flow":"","detail":"no flow","grain_rows":0,"height":0,"input_state":"waiting","interlaced":false,"media_ready":false,"nmos_registered":false,"ptp":{"accuracy_ns":"unknown","sync_state":"unknown"},"result_domain":"/dev/shm/avs-ptp-kMAjYi/https","result_flow":"9f8fdeea-a396-5da3-b9ba-cbba87431431","role":"analyzer","stopped":false,"video_flow":"","width":0}
unlocked:
{"audio_enable":true,"audio_flow":"","detail":"no flow","grain_rows":0,"height":0,"input_state":"waiting","interlaced":false,"media_ready":false,"nmos_registered":false,"ptp":{"accuracy_ns":"500","sync_state":"unlocked"},"result_domain":"/dev/shm/avs-ptp-kMAjYi/unlocked","result_flow":"9f8fdeea-a396-5da3-b9ba-cbba87431431","role":"analyzer","stopped":false,"video_flow":"","width":0}
ptp.sh ok
```

The event line is seq, offset, grade, `sync_state`, `accuracy_ns`. That event had no `video_latency_ms` and no `audio_latency_ms`.

## QR decode (2026-10-24)

`decode_qr_text` uses zxing-cpp 2.3.0 (readers only). Encode is still Nayuki. The picture test draws a 1080p frame and reads the QR payload back.

Command:

```
cmake -S . -B /tmp/avsync-qr -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/avsync-qr --target avsync-picture-tests -j
/tmp/avsync-qr/avsync-picture-tests
```

Output:

```
[doctest] doctest version is "2.4.11"
[doctest] run with "--help" for options
========================================================================
[doctest] test cases:  2 |  2 passed | 0 failed | 0 skipped
[doctest] assertions: 31 | 31 passed | 0 failed |
[doctest] Status: SUCCESS!
```

The case "large qr stays decodable and the sync square moves" compares the decoded text with the Nayuki payload for test id `TEST-IDENT`, event 4, `tk` 1000, format `1080p50`.

## Packaging and ops (2026-10-24)

Every exported metric family is present from process start, counters at 0. `video_latency_ms` and `audio_latency_ms` are not exported: a published 0 would be a false latency. The names are in the changelog. Samples of each output-frame family are contiguous.

The image is multi-stage. The build stage runs `avsync-core-tests` and `avsync-picture-tests`. The runtime stage is `USER 1000:1000`, labelled `io.dmf.mxl.revision` from the `MXL_REF` build arg. There is no `cap_sys_nice`: the writers sleep on TAI and do not use real-time scheduling. The release workflow pushes `ghcr.io/leeo86/mxl-avsync`. CI jobs are `dockerfile`, `image`, `test`, and `build-and-test`. `MXL_REF` is the workflow env and the Dockerfile `ARG`.

Command:

```
LD_LIBRARY_PATH=/opt/mxl/lib:/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  BIN=/tmp/avsync-qr/mxl-avsync bash tests/integration/metrics.sh
```

Output:

```
# HELP mxl_avsync_info Build information.
# TYPE mxl_avsync_info gauge
mxl_avsync_info{version="1.0.0",core_version="1.0.0",mxl_revision="218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7",role="generator"} 1
# TYPE mxl_avsync_generator_active gauge
mxl_avsync_generator_active 0
# TYPE mxl_avsync_generator_audio_muted gauge
mxl_avsync_generator_audio_muted 0
# TYPE mxl_avsync_generator_events_total counter
mxl_avsync_generator_events_total 0
# TYPE mxl_avsync_output_frames_total counter
mxl_avsync_output_frames_total{essence="video"} 0
mxl_avsync_output_frames_total{essence="audio"} 0
# TYPE mxl_avsync_output_frames_late_total counter
mxl_avsync_output_frames_late_total{essence="video"} 0
mxl_avsync_output_frames_late_total{essence="audio"} 0
# TYPE mxl_avsync_output_frames_missed_total counter
mxl_avsync_output_frames_missed_total{essence="video"} 0
mxl_avsync_output_frames_missed_total{essence="audio"} 0
# TYPE mxl_avsync_input_state gauge
mxl_avsync_input_state{essence="video",state="waiting"} 0
mxl_avsync_input_state{essence="audio",state="waiting"} 0
mxl_avsync_input_state{essence="video",state="no_signal"} 0
mxl_avsync_input_state{essence="audio",state="no_signal"} 0
mxl_avsync_input_state{essence="video",state="not_routed"} 0
mxl_avsync_input_state{essence="audio",state="not_routed"} 0
mxl_avsync_input_state{essence="video",state="running"} 0
mxl_avsync_input_state{essence="audio",state="running"} 0
mxl_avsync_input_state{essence="video",state="format_mismatch"} 0
mxl_avsync_input_state{essence="audio",state="format_mismatch"} 0
# TYPE mxl_avsync_input_resyncs_total counter
mxl_avsync_input_resyncs_total{essence="video"} 0
mxl_avsync_input_resyncs_total{essence="audio"} 0
# TYPE mxl_avsync_events_total counter
mxl_avsync_events_total{result="paired"} 0
mxl_avsync_events_total{result="missing_audio"} 0
mxl_avsync_events_total{result="missing_video"} 0
mxl_avsync_events_total{result="duplicate"} 0
mxl_avsync_events_total{result="ambiguous"} 0
mxl_avsync_events_total{result="out_of_range"} 0
# TYPE mxl_avsync_grade gauge
mxl_avsync_grade{grade="pass"} 0
mxl_avsync_grade{grade="warn"} 0
mxl_avsync_grade{grade="fail"} 0
mxl_avsync_grade{grade="invalid"} 0
# TYPE mxl_avsync_av_offset_ms gauge
# TYPE mxl_avsync_av_offset_deviation_ms gauge
mxl_avsync_av_offset_ms 0
mxl_avsync_av_offset_deviation_ms 0
# TYPE mxl_avsync_av_offset_seconds histogram
mxl_avsync_av_offset_seconds_bucket{le="-0.5"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.2"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.1"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.06"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.04"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.015"} 0
mxl_avsync_av_offset_seconds_bucket{le="-0.005"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.005"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.015"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.04"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.06"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.1"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.2"} 0
mxl_avsync_av_offset_seconds_bucket{le="0.5"} 0
mxl_avsync_av_offset_seconds_bucket{le="+Inf"} 0
mxl_avsync_av_offset_seconds_sum 0
mxl_avsync_av_offset_seconds_count 0
# TYPE mxl_avsync_video_drops_total counter
# TYPE mxl_avsync_video_duplicates_total counter
mxl_avsync_video_drops_total 0
mxl_avsync_video_duplicates_total 0
# TYPE mxl_avsync_audio_correlation gauge
# TYPE mxl_avsync_audio_level_dbfs gauge
mxl_avsync_audio_correlation 0
mxl_avsync_audio_level_dbfs 0
# TYPE mxl_avsync_reference_sync gauge
mxl_avsync_reference_sync{type="tai-ptp",state="locked"} 0
mxl_avsync_reference_sync{type="tai-ptp",state="unlocked"} 0
mxl_avsync_reference_sync{type="tai-ptp",state="unknown"} 0
# TYPE mxl_avsync_nmos_registry_up gauge
mxl_avsync_nmos_registry_up 0
# TYPE mxl_avsync_nmos_activations_total counter
mxl_avsync_nmos_activations_total 0
metrics.sh ok
```

This VM has no Docker, so the image was not built here. `docker buildx build --check` is the `dockerfile` CI job.

## Arrival time when PTP is locked (2026-10-25)

The live QR is refreshed on each event and carries that event's `k` and `tk`. The analyzer reads it on the event grain. With `sync_state` `locked`, the event gains `video_latency_ms` (`t_arr − T_k`), `audio_latency_ms` (`t_arr − (T_k + offset)`), `video_index_shift_ms`, `audio_index_shift_ms` (both against the set time, 0 when the index time matches), and `av_offset_arrival_ms`. An unknown clock does not get those fields. A unit case checks the gate.

Command:

```
/tmp/avsync-qr/avsync-core-tests -tc='*drawing cost*'
/tmp/avsync-qr/avsync-core-tests -tc='*locked ptp*'
LD_LIBRARY_PATH=/opt/mxl/lib:/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  BIN=/tmp/avsync-qr/mxl-avsync VCPKG_LIB_DIR=/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  bash tests/integration/ptp.sh
/tmp/avsync-qr/mxl-avsync paths
```

The drawing case was run on its own and printed `draw_1080p_ms=0.206943`. The locked-ptp case passed 17 assertions. The live event line was:

```
3585774266 0.0 pass locked 80 7.03955078125 -12.231689453125 0.0 0.0 -19.271240234375
```

That is seq, offset, grade, sync, accuracy, `video_latency_ms`, `audio_latency_ms`, `video_index_shift_ms`, `audio_index_shift_ms`, `av_offset_arrival_ms`. Index shift is 0. Video arrival is 7.0 ms after `T_k`. Audio arrival is 12.2 ms before its set time, which matches the generator writing audio ahead. `paths` prints `sibling-gateways` and does not print the four old names.

Host for that run: 4 CPUs, `Intel(R) Xeon(R) Processor`, analyzer user time 0.110 s for the short closed loop. Catalog CPU requests stay the spec placeholders. This is not a Skylake-SP or 8-core desktop figure.

`docker/docker-compose.demo.yaml` and `deploy/k8s/avsync.yaml` start both roles on a shared memory volume with NMOS and DNS-SD off. They were not started: this machine has no Docker and no cluster.

## Content time against the grain timestamp (2026-10-25)

`mxlGrainInfo` at this pin carries the grain time as `index`. `mxlIndexToTimestamp` turns that field into the grain's TAI timestamp. The audio value is the same call on the chirp's sample index. No other clock is used.

Live results name:

- `video_content_vs_grain_ms` — QR `T_k` minus the video grain timestamp
- `audio_content_vs_grain_ms` — the audio content time minus that sample's MXL timestamp: the AVS2 packet's send time, or for legacy chirps the video set time plus the expected offset (2.0.7; before, the detected time, which is on the grain timeline, so it was always about 0)
- `content_vs_grain_av_ms` — the video difference minus the audio difference

These three are reported when `sync_state` is unknown. Arrival latency stays absent then. (2.0.7: `*_content_vs_grain_vs_index_shift_ms` is the sum of content vs grain and the index shift, 0 when they agree; before it was the difference.) When the clock is locked, the result also names `video_content_vs_grain_vs_latency_ms`, `audio_content_vs_grain_vs_latency_ms`, `video_content_vs_grain_vs_index_shift_ms`, `audio_content_vs_grain_vs_index_shift_ms`, and `content_vs_grain_av_vs_arrival_ms`.

Command:

```
/tmp/avsync-qr/avsync-core-tests -tc='*content versus grain*'
LD_LIBRARY_PATH=/opt/mxl/lib:/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  BIN=/tmp/avsync-qr/mxl-avsync SAMPLE=/tmp/avsync-qr/avsync-sample-flow \
  VCPKG_LIB_DIR=/tmp/mxl/build/vcpkg_installed/x64-linux/lib \
  bash tests/integration/live.sh
```

The unit case passed 20 assertions. With no PTP URL the closed loop printed:

```
content vs grain 3585808608 0.0 0.0 0.0
```

That is seq, `video_content_vs_grain_ms`, `audio_content_vs_grain_ms`, `content_vs_grain_av_ms`. The same run's offset line was `3585808608 35.0 warn`, and `live.sh` ended `live.sh ok`. Arrival fields were absent.

## Next step

Left on purpose: the AMWA suite (no Docker, and no mDNS registry on this host), a separate interlaced file mux (the plan does not ask for one), stage 4 (per-channel sequences, programme lip-sync, IS-07), the phone on a device, the LED/piezo rig, and the ST 2110 hour run.

## Mac iPhone development setup (2026-10-25)

Added an Expo development client and device/LAN start scripts on SDK 52, with its compatible React Native patch. Replaced the unsupported Unicode settings glyph with Ionicons. The existing Swift capture source is an unregistered scaffold: callbacks discard samples, there is no podspec/Expo module registration or C++ PhoneSession bridge, and the JS module is a report store only. A development build currently tests the UI and Expo camera/audio APIs; it does not validate synchronized native measurement. Native bridging and real-device calibration remain pending.

## Recorded iPhone workflow (2026-10-25)

Replaces the nonfunctional mobile placeholder: calibration had used JS timer frames and audio metering, and measurement had no capture/analysis call. The local `Avsync` Expo module now links the repository C++ detector sources through CocoaPods. AVFoundation decodes actual camera movies, preserving audio/video media PTS, applying video display orientation, and passing luma/PCM into PhoneSession. Calibration locates a sharp sound and extracts real frames around it for manual contact selection. Replay uses the actual movie. Recording, analysis, errors, result export, persistent calibration/results and OS/90-day expiry are wired into the UI.

Explicit deviations from §12: a bounded 5-second calibration take and 8-second test take replace live detection/automatic stop on a transient; capture uses Expo camera movie recording and media PTS, not the specified raw host-clock capture; frame rate is observed rather than forced to at least 60 fps; rolling-shutter readout is not corrected; test event rate is currently fixed at 2/s. Manual clap/tap calibration is an approximate reference, not a validated replacement for the LED/piezo rig. Uncertainty remains unknown and no validated grade or absolute latency is shown. Android analysis remains unsupported. These limits are shown in the app/README. The prior statement that no C++ bridge or Expo registration exists is superseded by this implementation; the old raw capture scaffold remains excluded from the build.

Validation: 17 JS tests; native iOS decoder test measured +34.999975 ms on a deterministic +35 ms encoded video, five matched events/150 frames, actual calibration JPEGs and waveform, and explicit failures for absent audio/markers. Real-device optical/acoustic accuracy is still unvalidated.

## Native live capture and original UI (2026-10-26)

User requested restoration of the original camera-first UI, continuous analysis, maximum camera FPS, post-transient calibration frames and measurement with zero correction when uncalibrated. The native Expo view now uses AVCaptureVideoDataOutput and AVCaptureAudioDataOutput in one session, with PCM16/32 conversion and shared sample timestamps. It selects the maximum supported frame-rate range, sets activeFormat and both frame durations, and reports configured versus processed FPS. C++ analysis publishes roughly once per second from bounded windows. This supersedes the movie-only measurement workflow; the file analyzer remains for debugging/tests. The use of AVCaptureAudioDataOutput rather than AVAudioEngine is an explicit implementation choice to keep both tracks in one capture-session clock.

Calibration uses the same raw capture path, retaining about 750 ms before a transient and waiting for at least 700 ms of both tracks after it. It rejects takes without frames on both sides; no fixed 100-frame truncation remains. Review preserves frame stepping, sound replay and before/after counts. Missing/expired calibration means 0 ms correction; legacy movie-path calibrations are invalidated by capture-path version. The original dark preview, guide, result, tabs and settings layout is restored.

A user camera recording reproduced the corner search selecting QR/text/code squares instead of four image corners and expanding corner boxes into nearby text. The locator now uses local contrast, spatial corner constellations and geometry/reference-strip ranking, without that expansion. Phone rectification uses fixed 640×360 geometry to avoid integer strip-width drift. A cached pose reduces repeated searches. The previously unrecognized, non-occluded user recording now produces three matched events; this demonstrates recognition, not independently validated offset accuracy. The separate recording containing a browser context-menu obstruction is not a valid full-picture validation case.

Validation: 17 JS tests including explicit zero correction without calibration; four existing C++ locator/phone/calibration tests (33 assertions); native encoded-signal, orientation and missing-track tests, live PCM16 analysis, post-transient buffering and 240 fps frame-count regression. Native iPhone build succeeded. Physical capture accuracy/rolling-shutter validation remains open; processed FPS may be lower than the configured sensor rate and is shown separately. Android remains unsupported.

## Reject inconsistent phone measurements (2026-10-26)

User-reported large fluctuations were confirmed from the app's saved results: two pairs in each result, with within-result spreads of about 493 ms and 1019 ms; configured capture was 240 fps and processed capture about 222–224 fps. The saved calibration was only about 7.1 ms, so calibration magnitude cannot explain those spreads. The old cache did not retain individual live event details, so it cannot conclusively separate all optical/pairing issues from real source-path variation.

A concrete acceptance bug was reproduced: parity-valid wrong event codes and repeated block flicker could become extra video events. Phone-specific tracking now requires marker phase/event-number agreement, three-frame confirmation while retaining the first frame timestamp, sequential IDs and plausible event timing. A ring trim keeps six seconds of samples while retaining sequence/pose lock, replacing periodic destructive resets. Publishing requires at least three consistent pairs with spread bounded by max(50 ms, three processed-frame intervals); otherwise the UI clears the number and asks for consistent events. This spread gate is an acceptance criterion, not a capture-accuracy claim. It deliberately withholds a number if the real source offset varies too much as well.

Added a bounded cache-only diagnostic history (120 reports with individual event timestamps/IDs, reasons and raw offsets), preserved across restarts, without live camera/audio recordings. Regression tests cover three-frame parity-valid sequence corruption and flicker at 240 fps, unchanged +35 ms timing, preserved state under rolling trim, and suppression of alternating +35/+235 ms offsets. The capture path and calibration format are unchanged.

## Curated test files (2026-10-26)

Added `testfiles/` with eight real-renderer clips: 1080p50 H.264/AAC at 0/+100/−100 ms, 1080p25 and 1080p59.94 H.264/AAC at 0 ms, 720p50 ProRes HQ/PCM24 at 0 ms, 1080p50 H.264/PCM16 MKV at +35 ms, and 2160p50 HEVC/AAC at 0 ms. Delivery MP4s use 8-bit 4:2:0, with hvc1 for HEVC. Each has an event manifest, decoded analysis report and indexed actual stream metadata/hash. All eight final files passed at least three matched events with ≤2 ms error against their named offset. All are below 95 MiB per clip.

The optional `AVSYNC_BUILD_TESTFILE_TOOL` target exposes just the existing file tools, allowing generation on this Mac without compiling Linux live-service code. The Python driver uses a ProRes/PCM reference and FFmpeg delivery encoding: direct H.264/AAC generation in the current Mac FFmpeg 8.1.1 environment reproduced about −18.7 ms actual offset from a requested 0 ms clip. That direct generator path remains a known issue; final fixtures avoid it and are independently decoded/checked. Intermediate container checks are explicitly superseded after transcode rather than falsely reported as final checks. Pixel-format and timestamp compatibility are documented in the testfiles README.


## Phone failure-stage diagnostics (2026-10-26)

The on-device cache from a failed browser test contained 120 status reports and no paired events. For 112 reports, cumulative located/valid-frame counters stayed unchanged while the UI incorrectly claimed that picture code had been found and it was listening. The cache did not contain independent video-event/audio-hit evidence, so it cannot identify the failed capture stage retrospectively or establish that Safari caused it.

Diagnostic schema 2 separates recent located/decoded-frame counts, accepted buffered video events, sequence/phase/timing rejection counts, pending/locked/decoded identities, last-valid/event ages, buffered audio level/sample count, recognized chirp identities/times/correlation, and paired events. Chirp detection now also runs when no video event was accepted, making audio failure distinguishable from video failure. Status messages use current interval picture counts instead of cumulative lifetime counters. The bounded cache still stores numeric/event diagnostics only, not live audio/video recordings. Acceptance thresholds, camera FPS and calibration are unchanged. Offline regressions distinguish picture loss after earlier detection, black video with audible chirps, and valid video with silent audio. A new physical Safari/camera test is pending because the user was unavailable; do not claim this instrumentation fixes optical recognition or validates accuracy.


## Visual recognition and optional phone latency estimates (2026-10-26)

User requested gray/orange/green audio/image pills, an actual detected-picture outline and retention of latency as an estimate despite unverified phone UTC accuracy. Audio green means a valid chirp-ID/picture-event association; the four chirp shapes do not encode full timecode. Picture green requires three-frame confirmed code with a short 150 ms visual lease at event boundaries. The native four-corner outline follows actual geometry at up to 10 Hz, handles portrait aspect-fill cropping and expires on absent frames. UI feedback expires independently if native reports stall.

Explicit deviation from the original phone-only-AV requirement (§12): a separate estimated-latency panel maps capture-session timestamps to phone UTC and compares them with a matching LIVE QR's TAI event schedule. It assumes configured TAI−UTC (default 37 s), extrapolates nearby identities using the true grain-grid period, and expires references within three seconds. No capture clock, FILE mode, mismatched QR or unknown per-event sweep audio time suppresses the corresponding estimate. Device/source clock accuracy, rolling-shutter/capture delay and physical accuracy remain unknown. AV calibration is differential and does not correct these per-path estimates. Negative values are retained to expose clock errors.

Vision QR decoding runs separately at most once per second. A user-triggered, three-request HTTPS clock sanity check via worldtime.timezone.io reports API−phone difference bounds and RTT, with expiry/cache/jump/failure checks. This is not PTP/NTP synchronization or an independent accuracy bound; the app neither sets UTC nor silently adjusts estimates. The replacement endpoint was tested after worldtimeapi.org failed. The same native build is required for geometry, Vision and clock mapping; Metro alone only updates UI.


## Corrected audio-timecode requirement and text coverage (2026-10-26)

The user explicitly requires full send-time information in audio itself, decodable without image/QR and through a telephone/G.711 path. Four repeating chirp IDs and QR-derived audio latency are insufficient. The earlier interpretation of audio green as a picture-event association is superseded: legacy chirps remain orange; green is reserved for an independently decoded, CRC-validated audio timecode. An experimental native encoder/decoder and offline comparison now exist under `tests/audio-timecode/`; the wire format is still a candidate and is not connected to the production generator or phone app. The current QR-assisted latency panel is a legacy fallback and does not fulfill audio-only measurement.

Candidate direction (proposal, not a finalized wire format): a short known chirp defines the timing anchor; an attached voice-band data burst carries source/session identity, event identity, actual audio-send TAI timestamp, video-relative send offset/time reference, version and integrity/error-correction data. Decoder completion time must not replace the stored arrival time of the chirp anchor. Telephone FSK in the V.23 frequency/rate family is a starting candidate, with a slower fragmented profile if real-phone testing requires it. G.711 A/mu-law at 8 kHz, telephone filtering, AGC, noise, resampling/drift, packet loss/PLC and speaker/microphone echo must be tested; codec-table success alone does not establish call-path compatibility. Audio-only latency still has separate receiver-clock uncertainty.

The reported pixelated generator text was traced to draw_text discarding Blend2D's A8 antialiased mask via a coverage threshold, then writing fully opaque 10-bit pixels. It now composites all nonzero coverage into the existing 10-bit luma. Layout/font sizes and machine-readable marker/strip/QR rendering are unchanged. New text tests require intermediate edge shades, opaque strokes, background preservation, both light/dark text and safe clipping/padding. Result-picture contrast tests now check strong foreground ink rather than requiring antialiased fringes to have full contrast.


## Audio-timecode candidate comparison (2026-10-26)

User authorized tests of both rates and prefers **1200 baud**. `tests/audio-timecode/` now provides a dependency-free C++20 encoder/blind decoder, independent wire-vector checks and a Python/FFmpeg driver. A 30-ms chirp retains its centre as the timing anchor; a 10-ms guard precedes a 476-symbol FSK telegram at 1300/2100 Hz. The 25-byte candidate carries version/flags, source/session ID, 32-bit event sequence, 64-bit audio-send TAI ns, signed source audio/video offset ns and CRC-32, with terminated K7/rate-1/2 coding, interleaving and soft Viterbi decoding. This is a custom candidate, not a conformant V.23 modem. Duration is 436.667 ms at 1200 baud and 833.333 ms at 600 baud; the latter was compared at 1 event/s, not silently overlapped at 2/s. Fragmentation is not implemented.

After a separate exploratory run, frozen parameters were tested with 128 packets/condition and a new seed. All 25 non-extreme-noise conditions decoded every complete packet in 1200/600 1-Hz streams and the additional 1200 2-Hz stream. This includes actual 8-kHz G.711 A/µ-law, telephone filtering, AGC, Opus, resampling/drift, noise through 6 dB, echo and 40-ms data erasures. At 0 dB, 1200 1-Hz decoded 65/128 and 1200 2-Hz 62/128, versus 600 1-Hz 128/128; at −6 dB both rates failed. No wrong payload or negative-control timecode was accepted. All full 64-bit timestamps and identities were checked without supplying image/manifest information to the decoder. Full row counts, sample hashes and limitations are in `tests/audio-timecode/results-2026-10-26.json` and its results note. The actual call/acoustic path, streaming implementation and live generator/iPhone integration remain open; this benchmark does not establish physical clock/capture accuracy.

Live integration must also handle telegram overlap when source offsets change, and replace the legacy ±2-period association assumption with full identity/timestamp matching and explicit buffering limits. The offline test checks source offset fields as data; it does not prove video pairing or variable-offset scheduling.


## Audio-onset reference and event-rate selection (2026-10-27)

User requests the white visual flash to align with the chirp start, and a choice
of 1 or 2 chirps/s. The audio-timecode experiment now defaults to an onset
reference, explicitly signalled by CRC-protected header 0x23; historical 0x21
packets retain centre semantics. Matched-filter synthesis/detection remains
centre-based internally; reported arrival and transmitted timestamp refer to
the same declared point. This is an experimental deviation from specification
§4/§6's legacy centre reference, not a silent reinterpretation of old files.
The probe accepts --event-rate 1|2 and validates contradictory periods/overlap.
1200 baud supports both; the full 600-baud packet supports only 1/s.

Production generator AVSYNC_EVENT_RATE already supports these rates. Live
generator/phone integration of the new audio format, a white pulse on each event
instead of the legacy alternating marker, and compact 17/15-byte encoding remain
pending. No released signal or phone capture behaviour is changed here.

Validation: 128-packet start-reference channel matrix (93 rows, no hard-gate
violations or wrong payloads); 8-packet historical-centre matrix; dedicated
1/2-Hz A/µ-law +35-ms timing/reference/mixed-stream/invalid-option regression.
See tests/audio-timecode/RESULTS-2026-10-27.md for stress failures and remaining
physical/video/live-integration limits.

## Route-independent readiness (1.0.1 unreleased)

Supersedes the original §16.4 media-dependent readiness contract: an analyzer is deployment-ready before routing and remains ready on unroute or signal loss. Process/HTTP health and configured Query API registration are still required. The generator also waits for creation of both output flows. Media readiness and input state remain diagnostics, now also included together in `/statusz`. Heartbeat reads/writes share the runtime mutex.

Regression scripts cover an analyzer started before its generator, readiness before first IS-05 routing and after unroute/reroute, no-signal readiness including a late-started analyzer, and Query API disappearance for both roles. Signal-loss regression now runs in the live CI job. Historical 1.0.0 release notes are preserved with a link to the new contract.

## Deployment feedback completed for 1.0.1

The user revised the release process: points 1–4 share the existing PR, and a successful tested candidate may be merged/released. Node labels now use configured `NMOS_LABEL` verbatim; device labels append the role, with unchanged sender/receiver labels. Web signal edits are no longer assigned from every generator poll. Signal and configuration drafts have explicit Apply/Discard, failed-write retention and protection for edits made during a pending save. Settings rendering is memoized on form state rather than status/preview ticks. This follows the siblings' separation of local editor state from polled live data; no sibling code was copied.

Clock selection and deployment requirements are in `docs/clock-reference.md`: URL override, optional ptp4l socket with an abstract host-network reply endpoint, kernel fallback, unreported default error handling and NTP TAI requirements. An isolated-network pod needs kernel mode or an explicit URL unless its management response path is separately made reachable. Core remains independent of media/network libraries. Physical PTP accuracy, ST 2110 hardware runs and mobile accuracy validation are not inferred from protocol mocks or software checks.

The release candidate reports app/core/CMake 1.0.1; the existing tag workflow verifies version agreement and publishes the matching versioned notes and container. Validation results are recorded after execution, with unsupported hardware-dependent checks called out separately.

## Additional file-path regression found during 1.0.1 validation

The unchanged Stage-2 tile check failed on a generated 720p50 ProRes signal scaled to 640×360 and padded into 960×540. The unchanged 1.0.0 release image failed on the same retained file, establishing a pre-existing locator bug. High-scoring QR/text candidates displaced real corners, and unrestricted size-biased refinement expanded hits incorrectly. The focused fix keeps spatial extrema across bounded size ranges, retains tolerant coarse scoring, refines locally with complete rings, and ranks poses using geometry/reference cells/parity. `read_located_marker` rectifies to stable 640×360 to avoid integer strip-width drift. Public API signatures are unchanged.

A full-renderer QR/text unit regression checks the intended (80,40), 640×360 pose, all four corners, three sequences and both marker states: 54 assertions pass; the original locator fails 51 of those assertions. Existing fiducial and phone cases remain green, and the unchanged full Stage-2 integration passes. No unpublished mobile implementation or private footage was imported into this release.


## Complete onset/timecode integration (2026-10-27)

Supersedes the prior prototype-only status. Production generator, CLI/file
analyzer, live analyzer and iOS native bridge now share core/src/timecode.cpp.
The compact v3 packet carries source ID, 48-bit Q32.16 common event time, a
signed 1/16-ms source offset (omitted for protected zero), and CRC-32; K7 FEC and
interleaving remain. Full 1200-baud duration is 330/303.333 ms, including prefix.
The transmitted and received references are chirp onset. Old four-ID signals
and experimental centre packets retain compatibility; no silent 15-ms shift.
The main Signal draft form exposes 1/2 Hz and 1200/600/legacy. Invalid profiles
and overlapping FILE sweeps are rejected; live collisions are counted/skipped.
The marker now flashes white on each coded event, with matching QR/tracker
metadata and exact integer source times. Coded identity pairing replaces the
legacy repeating-ID time window. Packet completion does not replace chirp
arrival. Audio-only file analysis and phone estimated latency need no image/QR.
The phone's 1-Hz stability window was extended while retaining current-picture
freshness gates. Physical calls, optical/acoustic capture accuracy and Android
capture remain outside synthetic validation. No new release is implied by this
branch. Wire contract and test commands are in docs/audio-timecode.md.


Local validation completed: Core/picture CTest, 30 JS tests, full generated-file
integration (1/2 Hz, 59.94, 600/legacy, G.711 +3217 ms), 128-packet production
channel matrix and the full native iOS simulator suite. The simulator/native
suite exposed and verified a shared compatible Vision QR-reader fallback for
camera and file analysis. Results and hardware limits are recorded in
tests/audio-timecode/RESULTS-2026-10-27-COMPACT.md. Linux/live/NMOS testing is
delegated to the user's peer host on the pushed branch.

Follow-up regression checks preserved both picture-search paths: the merge's
digital-only refinement rejected a previously readable local camera take. The
established camera search is now retained as a fallback after digital geometry/
strip validation. Digital CTest, exposure/softening and native rendered-signal
tests pass; local legacy-camera recognition is restored without claiming offset
accuracy. No private footage or raw frame is included. The native publication
window now uses the later received side, retaining 12 seconds for the identity
pairer's bounded delay window. A +3217-ms AV / +3337-ms estimated audio-latency
case passes through the actual native report, not merely the core pairer.


## Linux integration feedback: explicit Matroska variant (2026-10-27)

The full CLI correctly rejects Matroska's 1-ms timestamp scale by default
(specification §9.3), while the portable testfile wrapper opts into container
shifts. The timecode integration test and example now explicitly request
`--allow-container-shift` for their intentional MKV/H.264 variant. No container
checks, codec gates, analysis tolerances or strict defaults were changed.


## Linux integration feedback: coded MXL index diagnostics (2026-10-27)

The coded MXL audio path now supplies `have_grain_time` and `grain_tai_ns`,
just as the legacy path does. The detected chirp onset on the 48-kHz input
timeline is rounded to its nearest sample index relative to the current block,
then converted through the MXL SDK's index-to-timestamp helper. This restores
content-versus-grain diagnostics without changing sub-sample AV measurements,
the stored chirp arrival mapping or the packet-completion time. File/phone
observations still do not claim MXL grain timestamps. The unchanged closed-loop
`tests/integration/live.sh` exercises the missing-field regression.


## Linux integration feedback: QR metadata for located file tiles (2026-10-27)

The unchanged Stage-2 scaled/padded-tile regression exposed a coded-signal
pairing failure: QR lookup used the full input frame's geometry, leaving
located video observations unidentified while coded audio had a protected
identity. File analysis now also attempts QR lookup on the locator's rectified
canonical picture before configuring its marker tracker. This restores source,
profile and event-rate adoption without changing locator geometry/scoring or
inventing video identity from the manifest.


## Linux integration feedback: preserve QR pixels in padded canvases (2026-10-27)

A standalone rendered v3 reproduction decoded the original 1280x720 QR and
the exact 640x360 tile crop, but not a second bilinear rectification whose
pose differed by two pixels. QR lookup now retains its fast standard geometry
ROI and falls back to scanning the original full frame with ZXing when that
ROI fails. This recovers tile metadata before rectification and avoids
relaxing locator tolerances or fabrication from audio/manifest identity.
The real ProRes/downscaled recording also required ZXing's global-histogram
binarizer as a final retry on the same raw pixels; its default local binarizer
could not read the roughly 1.5-pixel modules. QR error correction/parsing and
all measurement gates remain unchanged. The unchanged Stage-2 encoded
scaling/padding test is the integration regression, supplemented by a rendered
v3 full-canvas QR unit test that verifies exact payload/source/rate recovery.

## Signal-change reacquisition and CI dependency (2026-10-27)

An explicit QR source/mode/profile/rate change now clears the old native/live
audio decoder and identity windows. This prevents previously decoded timecodes
from suppressing legacy pairing until their 20-second cache expires. A core
regression decodes a compact packet, switches to legacy and verifies immediate
fresh-buffer legacy chirp acquisition. QR updates naming later events do not
clear state. The new external-FFmpeg CI regression also installs the ffmpeg
executable explicitly; the pre-existing packages supplied libraries only.


## Native phone source and optical live input (2026-10-27)

User authorizes an iPhone source filmed into the server analyzer. This extends
§12 beyond capture and supersedes §3's prohibition only for explicitly marked
phone-clock **estimates**, not verified latency. The portable PhoneGeneratorPlan
shares the compact modem and QR event timeline. Native playback queues audio
on AV host time with reported output presentation latency and uses CADisplayLink
target timestamps for a 60-Hz raster. UI selects 1/2 Hz and preserves Measure/
Results. No transport or remote IS-05 control is introduced.

A protected 0x08 estimated-source flag and QR clk=phone-utc are propagated into
results/UI/widgets/result pictures, even with a locked receiver. Existing normal
packets remain byte-compatible; old decoders reject the new phone flag safely.
Source/capture clock and physical output timing remain unvalidated. Capture
calibration is never reused as source-output calibration.

The live analyzer gains a bounded, cached fiducial/rectification fallback. It
keeps original pixels for QR, adopts source strip rate while retaining received
MXL times, and publishes no video event from an invalid/lost pose. Optical AV
uncertainty is unknown. See docs/phone-generator.md for lifecycle, test commands
and hardware limits. Validation results are recorded after execution.


Local phone-source validation: Core/Picture CTest and all 30 JS tests pass;
the complete existing native capture/calibration regression suite stays green.
The actual UIKit generator renderer/QR and every 60-Hz strip/flash phase pass
at 1/2 Hz; its audio independently decodes with the protected estimated flag,
including G.711 A/µ-law at 8 kHz. Full simulator and generic iPhone builds pass.
Simulator UI inspection verified both rates, Stop, Close and restart, and
backgrounding stops output until explicitly restarted. It exposed a delayed
dismissal-completion callback that left JS busy; cleanup now resolves before
the animation ends, verified by a second start. Physical output/capture timing
and a new physical-device installation remain unverified.

## Linux optical fixture feedback (2026-10-27)

A real native MXL fixture carries PhoneGeneratorPlan's 720p60 source as a
960x540 tile in a 1920x1080/50 camera raster. Its QR, strip and marker were
readable, but the 960-pixel search quantized outer edges and left a few
pixels of margin; strict canonical geometry rejected it. PictureReader now
tries bounded local quad insets/outsets on original pixels only after the
initial pose fails. At most eight original-pixel steps per direction are
tried, scaled to the search resolution. Existing geometry/parity/state gates
are unchanged, and an initially valid strip identity must be preserved.
A rendered phone-QR regression at 1920x1080 and 3840x2160 covers initial/cached/search reads and loss.
The normal direct path and existing valid poses retain their fast path.

## Reproducible native phone camera regression (2026-10-27)

The independent Linux validation publisher/harness is now versioned as
`tests/tools/phone_fixture.cpp` and `tests/integration/phone_generator.py`.
CMake builds `avsync-phone-fixture` only with MXL. The fixture uses the shared
PhoneGeneratorPlan and renderer, current TAI, a 720p60 source strip in a
960x540 tile inside 1080p50, compact estimated-source audio, +35-ms planned AV
and a three-second picture loss with continuous audio. The harness verifies
1/2 Hz, correct protected source identity, explicit estimated latency and
loss/reacquisition, including rejection of invalid/stale video observations.
Random IDs, separate temporary domains, a free port and finally-based cleanup
keep existing routes/services untouched. It preserves the validated camera-
frame timing tolerance and gates; physical phone/camera accuracy is not inferred.
The existing Linux/MXL live CI job invokes this regression after the normal
live test; portable builds do not acquire an MXL fixture dependency.


Executed Linux camera fixture: 1/2-Hz runs recovered 18/37 valid pairs, all
+34.992 ms for the planned +35 ms, no video observations inside the image
lapse, then successful reacquisition. Every phone result retained estimated
source/latency labels and unknown uncertainty. Three CTest suites and the
normal direct MXL integration passed. These are synthetic SDK/software
results, not physical camera/phone timing calibration. The signed iPhone
build also passes macOS codesign verification with access to trust services;
installation awaits an available physical device.


## EAS Cloud / TestFlight delivery (2026-10-28)

The user authorizes a cloud-built, independently launchable iPhone app in
TestFlight, with eventual App Store distribution. The native app keeps its
existing bundle identifier and tested old React Native architecture explicitly.
EAS production uses store distribution, Release, bundled JS (no development
client or Metro dependency), remote incremented iOS build numbers, and a pinned
Xcode 26.2 image to meet the current Apple SDK upload requirement. SDK 52 and
existing native capture/generator code are retained. The Git-root EAS archive
keeps shared C++ sources above mobile-app while excluding generated projects,
test media, build outputs and local signing material. EAS manages remote
signing credentials; no keys/passwords belong in the public repo. Only exempt
OS-provided HTTPS encryption is used by the app, so the non-exempt-encryption
flag is false. TestFlight upload is separate from a public App Store review.


EAS project f55d25d9-cd44-4dc3-b4e4-50b6111a516c and App Store Connect record
6827797077 are linked. Store signing/profile and an App Manager-role API key
are managed remotely; only non-secret project/app identifiers are versioned.
The first cloud build is 2.0.0 (1). Production Hermes bundle export and clean
CNG prebuild pass; Expo Doctor's sole remaining warning is the existing
unmaintained expo-av calibration-replay dependency (17/18 pass), not a
version/native compatibility failure. TestFlight delivery status is tracked
separately from source configuration and from public App Store review.


The first EAS production build 2.0.0 (1) and its submission both completed
successfully. The downloaded store artifact was inspected: bundle ID/version
match, iPhoneOS 26.2 / Xcode 26.2, minimum iOS 15.1, embedded main.jsbundle,
compiled native analyzer/generator and privacy manifests are present. No Metro
connection is required for this Release artifact. Successful submission alone
does not establish Apple's final TestFlight processing/installation state.


## Mobile/server generator appearance parity (2026-10-28)

User reports the first phone source rendered only a grayscale subset and asks
for the server pattern with bars/visual sync plus editable name/subtitle/image.
Rendering is now shared in generator/picture_render.cpp, separated from ZXing
QR decoding in picture.cpp. Both targets use the same EG1 bars, fiducials,
marker, strip, QR, source-ident block and sync-scale layout. iOS bundles the
same DejaVu font and app mark, using CoreText A8 text coverage instead of
linking desktop Blend2D/FFmpeg/ZXing into the phone. Sync math moves into a
portable source; native CALayers animate the common square and timing strip
without rewriting static imagery or using JS for timing. The server's default
render is unchanged; only native static plates suppress the moving square.

Generate has persisted name/subtitle and a system PHPicker image selection.
Only the selected image is copied to private Application Support and bounded
to 512 px; stable image UUIDs survive container-path changes. State replacement
removes only the previous app-owned copy; the Photos original is untouched.
Invalid IDs/remote paths cannot be passed to the renderer. Source labels/images
do not alter codec/source/event identity or capture/output calibration. Existing
2-argument native generate remains supported; new clients use generateStyled.


## Platform-aware icon sizing (2026-10-28)

Before the next TestFlight build, user requests an enlarged SVG-derived mark
without the old outer tile/padding. assets/app-icon.svg now makes the former
inner panel the full canvas, enlarging artwork by 24.27%. A pinned generation
script derives all raster assets: opaque square/frame-free iOS launcher/touch
icons; blue-framed content marks for web, test picture and 44-pt mobile header;
transparent safe-zone Android foreground plus monochrome and legacy variants.
Mask/corner/system highlight belongs to iOS or the Android launcher. The SVG
and generated platform views remain separate from a private user's selected
source-ident photo. The script checks iOS opacity and Android safe-circle
bounds. Android capture remains unsupported; only icon packaging is prepared.

### Mobile name and settings (2026-10-28)

The user requested AVsync as the mobile display name (no MXL transport is used on the phone). Keep the existing bundle identifier, Expo slug and EAS project so installed copies update normally. The header and mobile test picture use AVsync. Settings show the correction actually applied, its saved date and whether a stored correction is inactive; invalid/missing calibration still uses 0 ms. A separate dismissible backdrop closes the scrollable settings sheet without swallowing its controls; Android Back dismisses the same modal.

### Public project site and privacy policy (2026-10-28)

User requests GitHub Pages to introduce the AVsync mobile app and MXL containers,
plus a public privacy policy. Buildless site/ publishes independently on gh-pages;
no app/server merge, tag or release is implied. Marketing distinguishes TestFlight
from public App Store availability, Android plans from implemented iOS capture,
and estimated phone latency from clock-referenced container latency. The policy
records actual temporary calibration files (not deleted by clearing correction),
local state/images/diagnostics, optional HTTPS clock requests, explicit sharing,
Apple/TestFlight diagnostics and GitHub Pages security logs. User selected GitHub
profile plus repository support as public contact.
The mobile Settings sheet links to the public privacy policy and its support
contacts. This JavaScript change takes effect in the next distributed build;
previously delivered 2.0.0 (2) remains unchanged.


## Container web UI corrections (2026-10-29)

User reports an always-broken generator preview, disabled Apply after choosing
an image, and misleading red normal activity. The template called missing
onImage; restore selection state, pending filename and Apply/Discard input reset,
without discarding a newer selection during an in-flight upload. Generator has
only generated preview; analyzer keeps input/result. Missing JPEGs hide the
broken image behind a placeholder while polling can recover it. Normal generator
activity is a green header pill, muted/stopped neutral; red remains for failures.
This explicitly updates the old red-banner requirement in specification §11.
No codec, media scheduling, API or route changes.


## Mobile result retention and outline stability (2026-10-29)

User reports a vanishing Save target and flashing outline while filming WebRTC.
Source inspection found unconditional JS clearing for status reports and a 1.6-s
report timeout, plus immediate replacement of outline geometry by a single miss.
The UI now retains the last native-accepted sample with explicit live/held/paused
state, pair age/count/spread, and preserved acquisition timestamp on save/export.
Duplicate reports of one pair do not refresh its age. Validated audio/QR identity
changes and explicit clear/calibration changes invalidate retained readings.
Latency can show the same paired snapshot when fresh estimates are unavailable,
labelled historical. Signal pills still describe current capture.

The native presentation tracker requires two nearby observations to acquire a
quad, lightly smooths corner motion, rejects a one-off large jump and holds a
missed quad for at most 600 ms (dim amber after 180 ms). It resets on capture stop
or calibration/reset; green has a short independent confirmation lease. This
changes neither PhoneSession, pairing thresholds, capture FPS nor event times.
The supplied diagnostic has real intermittent pairing and widely varying event
offsets; UI stability is not proof those timing variations have been corrected.
PR #34 changes only web/docs/tests, so its CI rebuild has no intentional media
algorithm change. The retained 815c55f staging binary additionally has the newer
compact audio protocol, unlike released/main legacy media. No server rollout is
part of this mobile fix.


## Paired phone video latency and channel diagnostics (2026-10-29)

A new user sample contained accepted video/audio pairs and a fresh CRC audio
packet, but only audio latency. Source inspection found the video estimate
unnecessarily gated on a QR read within three seconds; publishing audio then
replaced the global reason with estimated, hiding a missing video reference.
This is a reproducible omission path, not proof that QR expiry alone caused
all reported physical recognition/timing failures.

The phone may now recover video latency from a fresh accepted timecoded pair
and that exact CRC packet's common video-send TAI timestamp. Source ID, audio
send time, audio reception time and per-event source offset must match; stale,
future, FILE and invalid pairs are rejected. This never subtracts a calibrated
median from an unrelated audio estimate. The existing fresh QR path remains.
Per-channel state and video-source fields plus QR age/sequence diagnostics make
missing video references visible even when independent audio latency succeeds.
This extends the user-authorized estimated phone latency, with unknown clock
and capture accuracy, without changing server reference rules or phone pairing,
optical detection, camera FPS, calibration or acceptance thresholds. QR is still
needed to establish picture identity and its limited sequence projection.
A connected physical capture is required to investigate the remaining jitter.

Validation: all 32 JS unit tests, the actual React App Save/retention regression,
and the full native AVFoundation suite pass. New native 1/2-Hz tests with a
QR observed only at t=0 retain +120-ms video/+155-ms audio estimates after
QR expiry. Audio-only input still never invents video latency. Unit cases
reject wrong source/send/reception/offset identities, invalid and stale/future
pairs and FILE mode, and show that AV calibration does not affect latency.
These are deterministic software tests; no physical phone capture was made.

## Opt-in iPhone raw diagnostics (2026-10-29)

For the user-authorized connected-device investigation, a Debug-only recorder
can be explicitly enabled at process launch. Production Release/TestFlight
builds exclude it. It records at most five seconds/512 MiB of the same luma and
PCM buffers analyzed by PhoneSession, preserving capture timestamps, QR arrival
ordering, clock anchors and accepted video-event trace. A bounded asynchronous
writer limits memory; debug drops are counted separately from analysis input.
Raw files remain private local cache data and must not be committed/uploaded.
The standalone replay helper exercises PhoneSession with the stored inputs and
checks accepted sequences/times, with a separate per-frame marker trace. No
optical algorithm, capture format or acceptance gate changes in this addition.

## Sparse timing-field disturbance (2026-10-29)

The connected iPhone supplied a five-second private raw take with 595 frames,
zero debug drops and no QR observation during that initial take. Exact replay
reproduced zero video events. Of 594 located frames, 448 had a valid Gray strip
but all had Invalid marker phase. The central field was over 98% consistently
black or white in most frames; a small opposite-luminance disturbance made the
full min/max span exceed 400. The original span rule therefore invalidated an
otherwise readable test picture. Setup obstructions (paused playback, player
controls and a desktop notification) were separately observed in earlier takes;
those are not evidence that the original long-run jitter is entirely a setup
problem.

Only the timing-field uniformity span now uses the 5th-to-95th percentile, with
the same mean, threshold and 400-level rejection gate. Gray-strip parity,
reference contrast/noise and three-frame/sequence/pairing rules are unchanged.
This tolerates sparse bright/dark cursor-like defects while rejecting a mixed
transition covering a material part of the timing field. A real device timing
accuracy claim still requires independent validation. Raw footage stays local.


## Compact phone optical onset retention (2026-10-29)

The same private take exposes a second timing bug after marker recovery: the
first clear optical white frame precedes the accepted barcode timestamp by
0–71 ms. Dating the pulse from the first parity-valid code therefore makes
otherwise regular audio/video pairs jump. Compact PhoneSession now observes
black/white phase independently of strip parity, retains the first clear white
frame after black and uses it only after the new sequence passes the existing
three-frame checks. Geometry must remain continuous, the phase observation gap
must be at most 50 ms and code confirmation within 120 ms of the onset. Missing
phase continuity reanchors without inventing a late onset. Legacy timing and pairing checks are preserved; compact sequence-gap
validation is described below. First compact QR
acquisition clears speculative legacy sequence lock while retaining already
received audio; actual source changes still clear audio as before.

A deterministic test corrupts parity for the first 60 ms of each flash: accepted
compact events retain their original optical timestamps. A white-only sequence
with no observed black/white edge cannot manufacture events. Source-acquisition
and sparse cursor regressions pass. Offline replay of the 595-frame take with
an explicitly supplied matching source reference produces ten video events and
nine pairs; the nine-pair range shrinks from about 76 ms with marker recovery
alone to about 14 ms after onset retention. The reference was projected from a
real same-source QR and checked against the decoded common audio timestamp;
no QR arrived during that initial raw window. This controlled replay is not an
independent absolute-offset/latency validation. Raw files are not in the repo.

A subsequent live trace showed a parity-valid wrong code cluster acquiring
sequence lock outside the QR's permitted ±60-event identity window. Such
observations were already excluded from timecoded pairing, but could poison
tracking first. The same existing identify_video window is now checked before
pending/confirmed/locked state is updated. This does not widen the window;
a stale initial QR still requires reacquisition for compact picture identity.
A regression verifies that an out-of-window code cannot acquire lock and that
the next matching code can. Compact sequence gaps require the separate temporal validation below.

Validation: core/picture CTest, 32 JS tests, actual App retention/Save callbacks,
raw diagnostic opt-in/bounds/exact replay and full native AVFoundation suite
pass. Signed local iPhone builds were installed. A later preservation check found empty saved state after development/copy operations; the exact reset point was not isolated. Available exported calibration/results were recovered through the native storage API and verified after relaunch, with a private external backup. Device preferences and private assets must be backed up before future mutations. In
a 45-report physical follow-up before the final lock guard, 31 reports were
accepted readings and 35 exposed video latency, including four using the new
paired-audio reference while QR was expired. Recognition loss and wrong-code
lock were still observed in that sample; the final guard addresses the latter,
not a claim of uninterrupted capture or calibrated absolute timing. No new
TestFlight/cloud build is part of this diagnostic task.


The final live follow-up exposed repeated losses after whole missed pulses:
requiring delta==1 forced repeated reacquisition even when the new code and
optical interval agreed. Compact tracking now permits gaps of two to four
sequence steps only after an established optical anchor and only when onset
spacing agrees with delta*period within the original quarter-period tolerance.
Sequence state advances by the actual delta; no observation is synthesized for
missing pulses. Larger/unjustified jumps and legacy behavior remain guarded.
Tests verify immediate recovery after a genuinely missed pulse, exact retained
timestamps and rejection of a +2 jump arriving after only one period.


A longer trace still contained a roughly half-second outlier after a tracking
loss. The compact white phase now also requires a frame-position code that is
inside the source's 100-ms flash window, rejecting previous-period black strip
content during display scan-out. An uncertain anchor cannot publish a first
measurement until an observed optical interval has been established. Tests
cover the parity-valid previous-period strip and the 60-ms barcode delay.
These guards improve correctness and may withhold a pulse when code evidence
is incomplete; remaining live loss is not presented as fixed or validated.


## Compact confirmation across isolated parity loss (2026-10-29)

The remaining optical trace contains frequent isolated strip-parity failures.
For compact signals only, a parity failure can retain prior agreeing votes
while geometry and white phase remain continuous, reference contrast remains
valid, the onset is at most 120 ms old, and both the latest-valid gap and total
vote window are bounded. The total window is 40–120 ms according to observed
frame spacing; different valid codes, source/phase/geometry loss and timeout
reset votes. Three agreeing valid samples remain required. This supersedes
strict consecutiveness only for these bounded compact parity gaps; legacy
confirmation is unchanged. A regression invalidates every third strip and
still recovers exact optical timestamps; contradictory jumps and missing-edge
negative cases remain guarded. Raw replay recovered an additional genuine
pulse without changing its optical timestamp. No change to pair-count/spread
acceptance gates or calibration.

## Shared QR + flash acquisition (2026-10-29)

Maintainer-directed replacement of the custom corner/Gray-strip dependency for
compact timecode sources: all event identity is in a large, compact AVS2 QR,
with an adjacent equal-size flash panel. This supersedes the compact-source
geometry/strip decisions in §§4/5/12; legacy input remains readable. File/MXL/
iPhone generators and receivers share payload, geometry and optical tracker.
The iOS fast path samples the original 8-bit camera plane without raster copy
or perspective rectification. QR processing is asynchronous, carries its
capture timestamp and corners, and can identify an already observed edge.

No per-frame drop/duplicate statistics are inferred without the old strip.
A/V identity uses full source and video-send time independently present in
both channels. Source clock estimates and unknown capture uncertainty remain
explicit. Existing saved readings/calibration must be backed up and verified
before any physical-device installation; no TestFlight or release is required.

Validation and deployment results are recorded in docs/qr-flash.md once run.

AVS2 validation passed on macOS and Linux, actual Apple Vision/native pipelines,
controlled iPhone-source-to-MXL capture and the existing live/NMOS suites.
See docs/qr-flash.md for exact cases and limits. The source layout's visual sync
scale now lies below both measurement panels. Sparse pulse-time QR evidence
must agree with the decoded identity; its bounded 100-ms sampling window also
handles slower QR pixel settling without moving the first optical timestamp.
The old custom locator is only the compatibility path for legacy signals.
A later physical iPhone test remains pending; the user chose to run it later.


## AVsync 2.0 release layout (2026-10-29)

The maintainer requested centered icon/AVsync branding in place of TEST SIGNAL
for the compact picture, a black centerline on the moving box below the white
scale ticks, the existing source caption labelled Title and a smaller subtitle.
The obsolete separate header Title input is hidden; storage/API keys remain
compatible, preserving user labels. The native generator composites a shared
transparent tick foreground above its animated layer, rather than covering
static ticks. This explicitly supersedes the older mandatory TEST SIGNAL
header for AVS2; NMOS labels/descriptions and generator UI still identify tests.

Release target is container 2.0.0 plus a new App 2.0.0 TestFlight build. It
includes the previously validated independent audio timecode/AVS2 and local
capture changes. Android capture and independent physical timing accuracy are
not claimed. Public screenshots come from the actual native shared renderer.
The user reported both optical tests successful and markedly steadier, with
10–30-ms video variation on the SRT/browser path; no new accuracy validation
or attribution to WebRTC alone follows from that observation.


## Live writer timing (2.0.2, 2026-10-30)

The generator used one thread for video and audio: it slept until `T_k`, took the index from `mxlGetCurrentIndex` (rounds to the nearest grain), rendered, committed, then wrote audio up to `T_{k+1} + AVSYNC_AUDIO_LEAD_MS`. On a busy node the render took most of a grain, video arrived about one render time after `T_k`, and a wake-up more than half a grain late skipped the grain (platform: 8–9 missed grains per minute; a missed event grain gave a −20 ms event).

Now video grain `k` is rendered right after grain `k − 1` and committed at `T_k − AVSYNC_VIDEO_LEAD_MS` (`next_video_slot` in core, unit tested). Late grains are still written; the writer skips only when more than four grains behind. Audio has its own thread, as §2.2 always said, with 10 ms blocks half a block off the video grid. Default video lead 20 ms: one grain at 50p, so a reader that asks for the current index (rounded, from `T_k −` half a grain) finds the grain present at 50p and slower; a render up to 20 ms over its budget still lands before `T_k`; and it equals the audio lead, so both essences leave the generator about equally early. Real-time scheduling (`SCHED_FIFO`) was not added: the image has no `CAP_SYS_NICE`, and with the lead and catch-up no grain was missed at a platform-like load in the lab.

## Emit offsets and chain latency (2.0.2, 2026-10-30)

The analyzer was right (latency = arrival − `T_k`), but on a direct path it shows the generator's write timing, and a negative audio latency next to an AV sync of 0 read as a fault. The UI and measurement API now lead with "AV sync (what MXL consumers see)" and call the latency "arrival vs timestamp". The generator publishes its emit offsets in its status and as the flow tag `urn:x-mxl:tag:avsync-emit-offset-ms/v1.0` (same style as `urn:x-mxl:tag:test-signal/v1.0`). The analyzer reads that tag from the Query API for the flows it reads and adds chain latency. Choice: the AVS2 payload has no spare room (fixed 59 characters, other flag bits forbidden; a longer payload breaks 2.0.0/2.0.1 analyzers), and the analyzer already knows the flow ids and the Query API address. Limit: only the immediate sender's tag is read, so behind a gateway chain latency is absent. The audio emit offset is the block mean, −(lead + 5 ms). The lookup is plain HTTP (the PTP URL client), so it also works with `NMOS_ENABLE=false` and is tested with a stand-in (`tests/integration/chain-latency.sh`).

## Generator render cost and event accounting (2.0.4, 2026-10-30)

The live AVS2 picture was rendered and packed in full per grain (about 8 ms at 1080p on an idle core; bars 3.3, pack 2.5, QR 1.0, icon 0.6). On a node with about 70 % CPU from other apps that exceeded a grain. `LivePicture` (generator/picture_render.cpp) draws the static parts once per settings key and per grain redraws only the parts whose inputs changed, within boxes found by drawing each part on a sentinel frame; overlapping boxes are redrawn together. The output is byte-identical to `render_picture` (unit test across formats and settings changes). A second render thread was not needed. The analyzer used to jump to the head when one grain behind; it now catches up and jumps only beyond half the flow history. `events_total` counted the last 1000 retained events; it is now a counter, and the live pairer reports unclaimed audio as `missing_video` and keeps a bounded history.

## Absolute latency from entered emit offsets (2.0.5, 2026-10-31)

Maintainer decision: keep the 2.0.2 flow tag `urn:x-mxl:tag:avsync-emit-offset-ms/v1.0` and its Query API lookup, add no new custom tag. Emit offsets per essence: operator-entered `AVSYNC_SOURCE_EMIT_VIDEO_MS` / `_AUDIO_MS` (live) win; else the tag of the directly connected generator flow; else none. Entered values also work behind gateways, mixers and SRT. The absolute latency is the chain latency clamped by its uncertainty (`apply_source_emit` in core, unit tested): ≥ 0 as is, below 0 within ± u as 0, further below as `emit_offset_mismatch` without a value. The uncertainty is 1 ms (video arrival) or 6 ms (audio: 1 ms + half the 10 ms source block) plus the clock accuracy when reported. Alert rules are promtool-tested in CI; `tools/bench_paths.py` is the platform's per-release four-path bench. Custom tags published: `urn:x-mxl:tag:test-signal/v1.0` (IS-04 device, sources, flows, senders and the MXL flow definitions) and `urn:x-mxl:tag:avsync-emit-offset-ms/v1.0` (generator video and audio flows, 2.0.2).


## Phone clock reference and platform 2.0.5 integration (2026-10-31)

Maintainer decision: implement iOS NTP and Android GNSS time, incorporate the
platform/report 2.0.5 fixes in the app, leave calibration UI design for later.
The app compiles the current shared detector (including sub-sample correlation)
and the experimental two-way maths. Native iOS SNTP supplies a process-local
host-clock/UTC mapping; Android's raw GNSS clock maps to elapsedRealtime with
reported uncertainty and leap conversion. The missing Android capture/JNI and
generator are explicitly unsupported, not claimed by the clock module.

Deviation from the earlier coarse HTTPS check: qualified native references
now correct timestamp-relative phone latency and scheduled iOS source time;
results stay estimated/unvalidated. Optional entered source emit offsets add
estimated nonnegative emission-to-capture latency and signed diagnostics.
Clock contribution is never presented as total physical timing uncertainty.
References expire after 5 min with explicit 50-ppm holdover assumption and a
configurable uncertainty limit. Saved snapshots are immutable. Source changes
do not reuse another source's offsets. New capture calibration records bind to
model/OS/audio route/sample rate/camera mode; incompatible old records remain
stored but inactive. No new calibration wizard or autonomous two-device flow.
See docs/phone-clock.md for checks and remaining hardware validation.


## Phone capture-rate comparison (mobile 2.0.6, 2026-10-31)

Maintainer request: diagnose video latency variation with stable audio, retrieve
TestFlight diagnostics and compare a lower camera rate. Default changes from
maximum to 120 fps; Settings selects 60/120/240 or Maximum. Prefer the previous
fastest mode's raster to avoid confounding rate and pixel count; report actual
format/rate when hardware falls back. Mode changes drain/reset capture state;
results/settings/calibration are retained, with existing compatibility checks.
No frame-time smoothing or adjustment of the measured flash timestamp.

Bounded native telemetry records delivered PTS gaps, AVFoundation didDrop reasons
and callback/poll work. The inferred missing-frame count and drop callbacks
overlap and are never added. Event-local gaps support testing burst loss at
flash onset; average delivered fps alone does not establish jitter's cause.
The UI distinguishes current clock qualification from an immutable reading's
acquisition reference. See docs/phone-capture.md for the comparison protocol.
Container/core version and wire format stay 2.0.5.


## Foreground phone screen wake (mobile 2.0.7, 2026-10-31)

Maintainer request: prevent idle dimming/locking during AVsync operation, with
an app setting. New persisted `keepScreenAwake` defaults true. JS requests an
iOS wake lease during foreground live capture (with permissions) or calibration,
including frame review after the camera unmounts. A separate native generator
lease follows actual start/stop and the same preference. No dependency update.

A main-thread owner coordinator restores the captured idle-timer state after
the last release, suspends requests while inactive and restores only remaining
requests on foreground return. This replaces the generator's independent global
idle-timer save/restore, avoiding cross-owner interference. Teardown releases
leases. Measurement brightness stays unchanged; existing generator brightness
handling stays separate. Future Android capture needs its native equivalent;
no new Android capture/generator capability is claimed. Container behavior and
platform test/deployment state are unaffected.


## Calibration playback and live capture isolation (mobile 2.0.8, 2026-11-01)

Maintainer request: investigate a 120-fps test and add waveform-side play/pause,
blue playback position, tap seeking, repeating/accelerating held frame arrows
and video playback to calibration review. The review plays original JPEG frames
at their capture times against the audio playback clock. It never substitutes
preview timing for the selected frame's calibration timestamp. Live review WAV
and dense waveform are cropped to the retained video window and report the
exact audio origin; older full-WAV takes remain readable. Playback commands
coalesce, stop at the window end, and cancel/unload on exit or inactivity.
A development/test-only preview accepts a local fixture without altering saved
state; it is excluded from production native builds.

Diagnostics showed long serial capture-queue stalls in both incremental audio
timecode scanning and report generation. Native live capture now only buffers
audio/updates fast video tracking. One deep, bounded DSP snapshot is processed
on a separate queue at the existing one-second reporting cadence. Only decoded
packet history is merged back; capture/QR/clock state stays owned by capture.
Generation and source checks discard obsolete worker results. Existing core
callers retain synchronous scanning by default. Snapshot cost and worker delay
are reported, and reading freshness includes that delay. No pulse timestamp
smoothing or display/transport compensation is introduced. Protocol and
container release version stay 2.0.7; real iPhone improvement remains a field test.

## Stable sender ID (2026-11-07)

Maintainer request: the analyser will group saved results by sender ID, so the
ID must survive a generator restart. Deviation: the iPhone generator no longer
makes a random `phone-…` ID on every start. All generators use one core function,
`generator_test_id(prefix, install_id, app_version, settings)`: prefix + 12 hex
digits of FNV-1a 64 (top 48 bits) over the fields, each ended by a newline.
Settings are `key=value` strings; a future timing setting (music, output offset,
sender calibration) is one more entry. Name, subtitle and image are not inputs.
- iPhone: prefix `phone-`, a random install ID kept in UserDefaults (new after a
  reinstall), version `<CFBundleShortVersionString> (<CFBundleVersion>)` so each
  TestFlight build gets a new ID, settings `rate=<1|2>`.
- Container: an `AVSYNC_TEST_ID` that is set stays as it is. Its default changes
  from the NMOS seed to `<seed>-` + hash of the seed, `kAppVersion` and the timing
  settings (rate, audio timecode, video format, AV offset, audio/video lead,
  source emit offsets; maintainer 2026-11-07: they shift picture or sound). The
  binary has no build or commit id, so the version alone stands for the build.
  The settings page shows the automatic id greyed in the empty field. The id is computed
  when used, so a live rate change gives the new id at once, and config export
  keeps the empty value instead of freezing an old id. `GET /api/v1/generator`
  shows `test_id`. The analyzer's own fallback label stays the NMOS seed.
- Android (2026-11-08): prefix `phone-`, a random install ID in the app's
  preferences (new after a reinstall), version `<versionName> (<versionCode>)`,
  settings `rate=<1|2>`, through the same core function.
The core test holds the shared test vector.

Generator name in the QR: not done. The live QR of the phone and the container
(timecode 600/1200) is the compact `AVS2:`/`AVS3:` text of exactly 59 characters;
the core parser rejects any other length and Android reads only `AVS3:`. A name
in it would make today's analysers lose the picture. Only the JSON QR (legacy
timecode, FILE) ignores unknown keys. Open for a maintainer decision.

## AVS4 picture QR (2026-11-07)

Maintainer decision: no backwards compatibility (two iPhones, one Android phone
and two containers, all updated together). AVS4 replaces the AVS2/AVS3 QR text
and answers the open "generator name in the QR" point above.

- Carries everything AVS3 did, plus the real test id, the generator name
  (container: Signal form Title, `AVSYNC_SOURCE`; phone: Title field; at most 24 UTF-8 bytes, cut at a
  whole character) and the sender calibration (method none/clap/transponder/
  pulse-train, offset, uncertainty, date; the offset has the `av_offset_ms` sign:
  sound minus picture, positive = sound later). Generators send method none until the
  source-output calibration exists. Layout: SPECIFICATION "QR + optical code".
- Size: before, 59 alphanumeric characters at version 4 (33 modules), ECC Q.
  After, at most 90 characters at version 4 (33 modules), ECC M. The module
  count and the picture layout stay the same. Keeping ECC Q would need version 6
  (41 modules, about 20 % smaller modules at the same QR size) for the same 90 characters.
- Compact encoding, chosen to stay inside version 4: base45 (QR alphanumeric,
  5.5 bits per character, against 4 bits per byte value for hex), flags, rate and
  format packed into one byte, k in 40 bits, offset in 24 bits, test id at 6 bits
  per character, source id derived from the id (CRC-32) instead of sent. A test
  id that does not fit (more than 50 characters, 42 with a calibration block, or other characters than
  `0-9a-zA-Z-_`) falls back to the source id alone and the analyzer shows
  `source-<hex>` as before. Stable phone (18) and container ids fit.
- Readability: a synthetic check (blur, noise, downscaling, ZXing, 40 seeds per
  cell) gave the same smallest readable module size for AVS3/Q and AVS4/M
  (about 1.6 px per module clean, 2 px with noise); with strong blur plus noise
  ECC M read a little less often. The picture tests (QR through a simulated
  240 fps camera at 640×360), the file QR round trips (crop, rotation, camera
  tile, H.264) and the MXL phone fixture all pass. Not yet tried on a real
  monitor at distance.
- Analyzer outputs: phone report `signal.name`, the real `signal.testId` and
  `signal.senderCalibration`; container `/api/v1/status` `signal` and the web UI
  Input card. Results grouping (mobile app) will use `signal.name` later.
- `AVS2:`/`AVS3:` are no longer generated or parsed (no test fixture needs them).
  The JSON QR (legacy timecode) is unchanged.

## Saved results by sender (mobile, 2026-11-07)

Maintainer request: group Results by sender, with nicknames and a per-sender
reference. Pure logic in `mobile-app/src/results.mjs` (grouping, Δ, check
marker, result limit, state loading) with node tests; Results, Measure and App
only render it. Session state gains `senders: {[sourceId]: {nickname,
referenceId}}`; older state loads with an empty map. Saved results now also keep
the signal's `testId` and the report's `captureContext`. No native change.

Deviations from the request: the default nickname is a short form of the
sender ID (`testId`, e.g. `phone-3fa9…`, or the hex `sourceId`), not the
generator title, because the title is only drawn in the picture and is in
neither the QR nor the report. The check marker compares `cameraMode` and the
calibration offset; results saved before this change have no `cameraMode`, so
only calibration is compared for them. The 100-result limit stays, but a
reference result is never dropped by it. `sourceId` 0 (a QR without a timecode
ID) counts as unknown sender.


## Calibrator wizard (2026-11-08)

Maintainer design (2026-11-08): Settings → With calibrator, a three-step wizard
(plug in, camera, screen) for the calibrator board (contract
`docs/calibrator.md`, hardware on PR #69). The clap calibration is unchanged.

- Analysis in core C++ (`calibrator.hpp`): sound onsets (click/beep), flash
  onsets from row bands, camera pairing, display pairing, robust median and
  uncertainty; the calibration pattern (frame based) and the beep. Unit tests
  on synthetic signals (noise, missing pulses, stray sound, rolling shutter
  with known, estimated and fitted readout, long exposure, slow screen,
  sensor mismatch, external TV, failures). `PhoneAnalyzer::begin_calibrator`
  runs the camera take (and an audio-only take for an external screen).
- Screen calibration is a mode of the generators, not a React view: iPhone
  `generateStyled(..., {mode: 'calibration'})` (same display link, layers,
  audio engine and player node), container `AVSYNC_PATTERN=calibration`
  (live key, Signal API `pattern`, web form "Picture"). Android: added
  later the same way (see "Android generator and calibrator take").
- Results: camera → analyser calibration record (method `calibrator-pulse`,
  same validity as the clap); screen → `senderCalibration` in the session
  state (method `transponder`, 90 days, same OS version, sent only on the same
  audio output) → AVS4 QR of the phone generator.

Deviations and choices:

- AVS4 method: `transponder` for the sender calibration (the board answers
  each screen swap with a click). `pulse-train` stays unused: the flash train
  of camera mode calibrates the analyser, not a sender.
- Contract additions, no firmware change (listed in `docs/calibrator.md`):
  the generator's sound is a 4 ms 1.5 kHz beep; camera mode uses every paired
  pulse incl. the start pulses; display mode does not need the swap times
  (beep 0–450 ms after the click).
- iOS rolling shutter: no readout time from the camera, full-frame exposure;
  the readout is fitted over the pulses (the board's clock drifts against the
  camera). The camera take locks exposure at the lowest ISO.
- The screen calibration needs the microphone, so the generator runs the
  audio session in play-and-record (built-in speaker) instead of playback.
  Same output node and latency compensation; to verify on a device (open
  point in `docs/calibrator.md`).
- Constants still 0: buzzer delay, display path difference. Camera mode
  subtracts 1.5 cm sound travel.
- Decided (maintainer, 2026-11-08): the analysers subtract the sender calibration
  once in core (`Pairer::set_sender_calibration`), keep the raw value
  (`raw_av_offset_ms` / `rawOffsetMs`) and the calibration next to it. The
  phone's analyser calibration stays in the app (`liveView`), so nothing is
  counted twice.
- The wizard and the calibrator take were iOS only at first; Android got them
  with its generator (next section).
- Debug → Clear calibration clears the sender calibration too (decided; with
  a confirm that says both are cleared).
- The iPhone pattern size assumes about 6 pt per mm (current iPhones); the
  outline is a placing guide, the pattern line itself is exact.

## Android generator and calibrator take (2026-11-08)

Maintainer rule: all generators get the same features. Android gets the phone
generator (test signal and calibration pattern) and the calibrator take, behind
the same JS API as iOS (`supportsGenerator`, `generate`, `generateStyled`,
`pickGeneratorImage`, `generatorImageInfo`, camera view `beginCalibrator`), so
the app has no platform branch for them (only the Title placeholder).

- Shared core and renderer: `PhoneGeneratorPlan`, `generator_test_id`, the AVS4
  QR, `render_picture`/`render_sync_foreground` and the calibration functions
  compile into the Android library as on iOS (`generator_jni.cpp`).
- Text: Android draws the renderer's text itself (DejaVu Sans from the iOS
  resource folder, `GeneratorText.kt` through JNI), as iOS uses CoreText.
  Deviation from the server: not Blend2D; glyph shapes can differ by a pixel.
- Frame time: Choreographer's expected presentation time on Android 13+;
  before that the frame start plus two display periods (an estimate). The
  screen asks for a 60 Hz display mode; on a display that stays at 90/120 Hz
  each frame still shows the 60 Hz plan's frame for its time.
- Sound: one streaming AudioTrack, packets placed by `AudioTrack.getTimestamp`
  (frame ↔ System.nanoTime) instead of AAudio/Oboe: exact sample placement from
  API 24, no native audio code or new dependency. The timestamp includes the
  output latency, so nothing is subtracted. An underrun stops the signal.
- Calibrator camera take: lowest ISO when the camera allows manual exposure,
  else auto exposure locked at the lowest exposure compensation; high-speed
  mode only AE lock.
- The calibration pattern is drawn in real millimetres (display xdpi).
- Not verified on a device here (no emulator with KVM): timing, the pattern,
  the microphone during playback, the photo picker. Device test list in the PR.
