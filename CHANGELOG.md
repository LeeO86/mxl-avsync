# Changelog

## Hardware (in development)

- Calibrator board v0.3 under `hardware/calibrator/` (signal contract in
  `docs/calibrator.md`): KiCad 9 project, JLCPCB files, CH32X035 firmware with host
  tests. USB-C powered by the phone (no battery, no cables supplied); the firmware never
  enables USB, so a phone only supplies power, and it can be updated over USB-C with the
  BOOT button and open tools (wchisp, chprog). Comparator with hysteresis for the sensor
  pair, 1 nF sensor filters. AVsync logo on both sides (gold ENIG copper, white silk,
  black mask), QR code to the project site. Board files CERN-OHL-P-2.0, firmware MIT.
  A first batch of 10 is ordered; not tested yet.

## [Unreleased]

## 2.4.0 (2026-12-29)

Release notes: [docs/release-notes-2.4.0.md](docs/release-notes-2.4.0.md).

Container only; the phone apps stay Mobile 2.2.0.

### Changes to know before the update

- **`master_enable: false` on a sender now stops it.** The flow is removed from the disk, and `true` makes it again with the same id, usually within 0.1 s (2160p50 with 1 s of history: 0.5 s). Before, the PATCH was accepted and the function went on writing. Look for controllers that send `false` without meaning it.
- **A sender that is off stays off** after a restart and an update (`senders.json` in the state directory). `/readyz` is 200 with senders off. An activation that was scheduled and is still waiting is lost at a restart. With `NMOS_ENABLE=false` all senders are on.
- **The analyzer takes its connections up again after a restart** (`routes.json` in the state directory). Before, it came back as `not_routed` until a controller connected it again. A receiver that was off stays off.
- **Without `NMOS_HOST_ADDRESS` the node announces all IPv4 addresses of the host** (not loopback or link-local; also those of container bridges), not `127.0.0.1` any more. That is what an empty value did before; not set and empty are the same now. The first address is used where only one fits. The log names them (`nmos_host_address`). Set it to announce only one address, or to `127.0.0.1` for a node that only this host may use.
- **Going back to 2.3.0 or older:** that version does not know `senders.json` and `routes.json`, so every sender is on air again and the analyzer is not connected. The next update reads the old files: it switches the senders off again and connects the analyzer as before. Delete the two files before it if that is not wanted.
- **Settings that started before and end with 78 now:**
  - A true/false setting with any other text, for example `ture`, `2`, `"true "`, `" "`, `enabled`. These counted as false.
  - `LOG_LEVEL` with any other word than `trace`, `debug`, `info`, `warn` (`warning`), `error`, for example `verbose` or `critical`. Before, it was ignored. The API refuses it with 400.
  - `MXL_OUTPUT_DOMAIN_ID` that is not the id in `MXL_OUTPUT_DOMAIN_DIR`. Before, the function ran with `/livez` 503. Without `MXL_OUTPUT_DOMAIN_ID` that stays so.
  - `AVSYNC_STATE_DIR` and `STATE_DIR` with different values.
- **Settings that mean something else now:**
  - `True`, `on`, `ON`, `Yes` count as true; they counted as false.
  - `STATE_DIR` works as a second name of `AVSYNC_STATE_DIR`; it was ignored. A value that is already set there takes effect now.
  - An empty value means "not set", so the default counts. `NMOS_ENABLE=""`, `WEB_ENABLE=""`, `AVSYNC_AUDIO_ENABLE=""`, `AVSYNC_EVENT_LOG=""` and `AVSYNC_RESULT_ENABLE=""` were false and are true now; `WIDGET_FRAME_ANCESTORS=""` was no limit text and is `'self'` now; an empty number ended the start with 78. `HOST_ID=""` stays as it was, because the NMOS ids are made from it.
- **The image has no `AVSYNC_STATE_DIR` of its own any more.** The default is still `/config`.
- **There are no moving image tags `2.x` and `2` any more.** Use the full version. The old ones stay on the last version that had them.
- The licence label of the image is `MIT AND GPL-2.0-or-later`: the source code stays MIT, but FFmpeg from Ubuntu is built with x264.

### Changed

- `/livez` is 503 when a media thread has not moved for 10 s, with its name in `reason` and in the log (`media_thread_stalled`). A missing input, registry or controller never makes it 503.
- When a media thread hangs at the end of the process, the NMOS node is still removed from the registry and the process ends with 143 after half of `SHUTDOWN_TIMEOUT_S`. The output domain then stays on the disk.
- Domain and flow ids are compared without regard to capitals.
- `null` for the MXL ids of a sender means `auto`.
- The image for a version tag is only built after every unit and integration test, also when the workflow is started by hand, and only when the registry says that the version does not exist yet.

### Added

- `senders` in `/api/v1/status`, a note in the header of the web UI ("video off by NMOS"), the metric `mxl_avsync_sender_enabled{sender}` and the log lines `sender_enabled` and `sender_disabled` with the address of the client.
- Metric `mxl_avsync_input_missing_samples_total{input="audio"}`: input samples the analyzer was too late for.
- `THIRD_PARTY_LICENSES.md`, and the licence texts and the list of Ubuntu packages in the image under `/usr/share/doc/mxl-avsync/`.

### Fixed

- The uploaded source picture is synced to the disk before it replaces the old one.

## 2.3.0 (2026-12-28)

Release notes: [docs/release-notes-2.3.0.md](docs/release-notes-2.3.0.md). Container only; the phone apps stay Mobile 2.2.0.

The container handles wrong input, replaced flows and overlapping instances better, and readiness no longer depends on the registry.

### Changed

- **`/readyz` stays 200 when the NMOS registry is lost later.** The node must be registered once since the start; after that `nmos_registered` and the metric `mxl_avsync_nmos_registry_up` show the state. A 503 has a `reason`. The analyzer also waits for its result flow.
- **Wrong settings are refused more strictly.** A number with other text behind it (`80x`), a negative `AVSYNC_AUDIO_CHANNEL` and a wrong `NMOS_TAGS` end the start with 78. Some wrong settings ended with 75 instead of 78, for example `AVSYNC_EVENT_RATE=4` with a timecode or the same port twice. The messages name the setting.
- **`NMOS_PORT` and `NMOS_PORT` + 1 must both be free**, else the start ends with 75. Before, a used NMOS port could end the process with 133.
- **`MXL_CLEANUP_ON_EXIT` always removes the own domain**, also one that a killed process or an init container had created, after the media has stopped and the NMOS node is gone. A directory with another domain below it, or with a flow that another process writes, is never removed, and nothing is removed after a failed start.
- `AVSYNC_AUDIO_CHANNELS`, `AVSYNC_VIDEO_FORMAT` and `AVSYNC_RESULT_*` are now reported as `restart_required`. A live change of the channels disturbed the sound of the running flow.
- Settings changed over the API are checked with the same limits as at the start.
- Malformed requests are refused with 400 (also JSON with more than 64 open brackets), and any other error in a handler gives 500; both are logged as `request_failed`.
- `GET /widgets`: `params` is now a JSON Schema, and `title`, `version` and `min_size` are new. The message `widget-size` also has `w` and `h`.
- The commit size hint of the audio flow is 720, the largest real commit (was 2000).

### Fixed

- **The analyzer stayed on a dead copy of a flow** when the same domain id and flow id exist in two directories (an original and a mirror). It now moves to the one that runs, for video and audio each on its own, and never leaves a copy that runs.
- The search for a restarted flow no longer waits for `AVSYNC_HOLD_MS`; it starts after 1 s without new data.
- A flow with invalid files was opened again about 20 times per second. Now at most every 2 s, and the state is `no_signal` with the detail `flow is not valid`.
- Unreadable or invalid domains and flows of other writers are left out; they no longer end the analyzer.
- When the output flows could not be made at the start, the function waited for ever. It now tries again once per second; the generator shows the state `waiting` with the reason.
- A new instance that started while the old one with the same settings deleted its domain could stay without flows. The two now wait for each other.
- Many open connections that send nothing took `/livez` and the web UI away. When all 32 places are taken, the connection that has waited longest without a request now makes room; one that is being answered is never cut.
- The end of the process waited up to 30 s for a registry that does not answer. Now at most about a third of `SHUTDOWN_TIMEOUT_S`.
- `NMOS_TAGS` was ignored. It is now added to the node and the device.
- A sender that got `auto` in an IS-05 PATCH now shows its real domain and flow on `/active`.
- `/metrics` rounded counters above one million.

### Added

- [docs/contract-conformance.md](docs/contract-conformance.md): the requirements for MXL media functions and how this version meets them.
- The release workflow stops when the image version already exists or the release notes are missing, and the GitHub release shows the image digest.

## 2.2.1 (2026-12-01)

Release notes: [docs/release-notes-2.2.1.md](docs/release-notes-2.2.1.md). Container only; the phone apps stay Mobile 2.2.0.

- **A silent or slow client no longer freezes the web and NMOS servers.** They served one connection at a time with no timeouts, so one connection that sent nothing (a browser opening a connection in advance, a dropped network link, a port scan) stopped every request, `/livez` included, until it closed, and the liveness probe then restarted the pod. A client that read a big reply slowly blocked them too. Now each connection is served on its own thread (up to 32 at once; more get 503), a request must arrive within 3 s and a reply must be taken within 2 s, and request handlers still run one at a time, as before. Replies are sent completely (before, one `send()` could send only part of a large reply), and a WebSocket message over 64 KB is framed correctly. New test `tests/integration/slow_client.py`.

## 2.2.0 (2026-11-09) and Mobile 2.2.0 (2026-11-09)

Release notes: [docs/release-notes-2.2.0.md](docs/release-notes-2.2.0.md). AVS4 is not
compatible with 2.1.x: update containers, iPhones and Android phones together.

### Container

- Analyzer (live and file): subtracts the sender calibration from the AVS4 QR
  from `av_offset_ms` (and `deviation_ms`, grade, metrics). Events keep
  `raw_av_offset_ms` and `sender_calibration_ms`; `/api/v1/measurement` has
  `raw_offset_ms` and `sender_calibration_ms`; the web UI Input card shows
  "AV sync raw"; the file result `summary` has `sender_calibration_ms` and
  `median_raw_av_offset_ms`. Not calibrated: no change.
- Generator: the default `AVSYNC_TEST_ID` is now `<NMOS seed>-` plus a short
  hash of the seed, the app version and the timing settings (event rate, audio
  timecode, video format, AV offset, audio/video lead, source emit offsets),
  the same rule as the iPhone generator. It
  stays the same over restarts. A set `AVSYNC_TEST_ID` is used as before.
  `GET /api/v1/generator` shows the `test_id` in use; the settings page shows
  it greyed in the empty `AVSYNC_TEST_ID` field.
- Picture QR **AVS4** (replaces AVS2/AVS3, no backwards compatibility): carries
  the real test ID, the Signal form Title (`AVSYNC_SOURCE`) as the generator name and the sender
  calibration (not calibrated for now). Same QR size, error correction M. The
  analyzer's `/api/v1/status` has a new `signal` object (`test_id`, `name`,
  `sender_calibration`, …) and the web UI shows it in the Input card. File
  generator and analyzer use AVS4 too (SPECIFICATION "QR + optical code").
- Container generator: `AVSYNC_PATTERN=calibration` (live; Signal API
  `pattern`, web form "Picture") sends the calibration pattern instead of the
  test signal, for a phone with the calibrator on a TV or monitor.

### Mobile

- Test signal (iPhone and Android) no longer stops by itself about 5 minutes
  after the last clock check ("Clock reference expired"). The app keeps
  checking the clock while the signal runs and hands each new check to it; the
  source timestamps slew to it at most 100 ppm (0.1 ms per second), never
  jumping, and only for events not queued yet (core
  `PhoneGeneratorPlan::retime`). It still stops when no check gets through for
  too long (no network), or when a new check is further off than the
  uncertainty limit. The status line shows "NTP UTC (check … s ago,
  adjusting ±… ms)". A signal started before the first clock check (device
  UTC) now switches to NTP UTC with the first check within the limit, slewed
  the same way; one further off keeps it on device UTC (no stop, said in the
  status line). Before, it stayed on device UTC for the whole run.
  The app now also checks a minute before the holdover would pass the limit,
  not only after. New native call `updateGeneratorClock(options)`
  (`docs/phone-clock.md`).
- Android test signal: Signal → Start test signal now works on Android, with
  the same picture, options (1 or 2 events/s, title, subtitle, image), AVS4 QR
  (test ID, title, sender calibration), stable sender ID and "Stopped" screen
  as on the iPhone. Frames are timed with Choreographer, the sound with one
  AudioTrack placed to the sample by its output timestamps
  (`docs/phone-generator.md`). Not tested on a phone yet.
- Calibrator wizard on Android: Settings → With calibrator now shows on Android
  too. The camera step uses the new camera view method `beginCalibrator`
  (lowest ISO where the camera allows it), the screen step the generator's
  calibration mode with the microphone listening. Not tested with a board yet.
- Analysers subtract the sender calibration: when the AVS4 QR carries one, the
  AV offset shown and saved is the measured value minus the sender's own
  screen-vs-speaker offset. Measure and Results show the raw value and the
  sender calibration in a small line; saved results keep `rawOffsetMs` and
  `senderCalibrationMs`. Done once in core C++, so iOS and Android behave the
  same; this phone's own camera-vs-mic calibration is still subtracted on top,
  once. "check" in Results also marks a different sender calibration.
- Debug → Clear calibration now asks first and says it clears both: the
  analyser calibration and the sender calibration.
- Results: a sender's default name is its Title from the QR (the newest one),
  then the short ID. A nickname you set always wins.
- iPhone test signal: Stop now clears the whole picture (the scale and the
  marker stayed on screen before) and shows a large "Stopped".
- Calibrator wizard (iPhone): Settings → With calibrator. Step 2 measures
  camera vs microphone with the calibrator board's flashes and clicks and saves
  it like a clap calibration (method `calibrator-pulse`). Step 3 shows the
  generator's calibration pattern (halves swap every 500 ms, a beep 100 ms
  later) and saves screen vs speaker as the phone's sender calibration; the test
  signal then sends it in the AVS4 QR (method `transponder`) instead of "not
  calibrated". A TV fed by the container's calibration pattern can be measured
  too (not saved). New camera view method `beginCalibrator(mode)`, generator
  option `mode: 'calibration'` and `senderCalibration*` options. Not tested
  with a real board yet (`docs/calibration.md`, `docs/calibrator.md`).
- iPhone generator: the source ID stays the same when the generator is stopped
  and started again. It changes only after a reinstall, a new app version or
  build, or another event rate; name, subtitle and image do not change it
  (`docs/phone-generator.md`).
- New picture QR **AVS4** (replaces AVS2/AVS3; update all phones and containers
  together, old ones cannot read it). It also carries the real test ID, the
  generator Title (at most 24 bytes, cut at a whole character) and the sender
  calibration (sent as "not calibrated" for now). Same QR size (version 4,
  33 × 33 modules), error correction M instead of Q. The phone report's `signal`
  has the new `name` and `senderCalibration` and the real `testId` (was
  `source-<hex>`). The Android reader takes `AVS4:` (`docs/phone-generator.md`).
- Results are grouped by sender, with a nickname per sender (pencil) and one
  reference result per sender (★). The other results of that sender show Δ AV
  offset and, when both have a latency, Δ video/audio latency; Measure shows the
  live Δ ("Δ +18.4 ms vs Studio iPhone"). "check" marks a Δ when the camera mode
  or calibration differs from the reference. Saved results now also keep
  `testId` and `captureContext`; older saved state loads unchanged
  (`mobile-app/src/results.mjs`, `mobile-app/README.md`).
- Tap to focus (iOS and Android): a quick tap on the camera picture in Measure
  runs the 1.5 s automatic focus and exposure again, metered on the tapped
  spot, then locks as before. A yellow square marks the spot and fades after
  the lock. Frames from those 1.5 s are dropped and the measurement starts
  fresh after the lock; the last reading stays greyed meanwhile. Taps are
  ignored during calibration. New camera view method `focusAt(x, y)`.
- Restart and camera start: frames and audio of the 1.5 s automatic step are no
  longer measured; the measurement starts fresh after the lock. Restart meters
  focus and exposure at the centre again (forgets a tapped spot). On Android,
  Restart now re-runs the 1.5 s step and lock as on iOS. If the lock cannot
  happen (no camera result within 3 s of retries on Android, or the camera
  cannot be configured on iOS), the measurement starts anyway.
- Android test APK from GitHub Actions (`.github/workflows/android-apk.yaml`): a
  release APK (arm64-v8a) as a workflow artifact, on demand and on pull requests
  that touch the app or the core (`mobile-app/README.md`).
- Android: 120 and 240 fps also on phones that offer them only in the
  camera's high-speed mode. The frames are read on the GPU as small luma
  copies (320 px wide live, 640 px for calibration, 960 px for the QR about
  10 times a second); exposure is AE-locked there because that mode allows no
  manual exposure. If the mode fails the app uses the normal camera.
  `captureContext.capturePath` (`normal` or `high_speed`) and
  `captureStats.gpuReadMaxMs` are new; Debug shows both.
- Android: a normal session that lists 90 or 120 fps gets it at a size whose
  YUV and preview streams both keep up (1 % slack on the listed frame time).
- Android: the exposure lock retries every 100 ms when no camera result has arrived
  yet, instead of giving up.
- Android Debug shows the locked exposure (it always said "auto": the Android report
  had no `exposureMs`, while the lock itself worked), "AE locked" for the high-speed
  path, and "(asked N, camera max)" when the camera cannot reach the chosen rate. The
  30 fps choice works on Android.
- Android: the icons (Settings gear and others) show in the release build (the
  Ionicons font is loaded at start; `expo-file-system` is now a direct dependency,
  since loading the font needs it and it was not linked), and the status bar is
  dark with light icons instead of white. Found on the Android emulator.
- Android: the instrumented test (`connectedDebugAndroidTest`) builds; React
  Native's `libc++_shared.so` and the module's no longer collide.

## 2.1.1 (2026-11-04) and Mobile 2.0.8 build 12 (2026-11-04)

TestFlight build 12 was built from the PR head before this release commit (same
code, it still reports core version 2.1.0); the app version stays 2.0.8.

- Settings shows the clock as the NTP check's accuracy and its age
  ("NTP ±1.2 ms · checked 42 s ago"). The growing 50-ppm holdover allowance
  is only used internally and shown in Debug.
- The clock is checked again as soon as the holdover allowance passes the
  limit (at most every 30 s), not only after 4 minutes. With a ±14 ms NTP
  check, latency was hidden from about 2 minutes after each check.
- Debug shows the last six audio bursts: decoded or not, start-chirp match,
  wrong sync bits (of 32) and level; on iOS also the microphone gain. This is
  to find why the phone needs a loud signal. The phone report gains
  `diagnostics.audioBursts`.
- Debug shows "QR age —" before any QR was seen, not "1e+30 ms". The phone
  report leaves out `diagnostics.qrAgeMs` until then.
- Audio timecodes decode in rooms with strong echo or a weak 2100 Hz tone. A
  packet that fails as received is tried again through an equalizer fitted to
  its known start. A field recording (phone in a room) went from 0 to
  27 of 27 packets; louder playback had not helped. AV timing is unchanged.
  Debug marks such bursts "ok (echo filter)"; the report adds `eq` per burst.
- The live decoder no longer decodes the same burst again on every scan, so
  the audio scan costs less than before (about 6 instead of 14 ms per scan on
  a server core for that recording).
- Video latency is shown again for a platform (PTP) source. The shared phone
  analyzer gave it only for the phone's own generator; audio latency was not
  affected.

## 2.1.0 (2026-11-03); its app part ships in Mobile 2.0.8 build 12

- **AVS3 optical code** replaces the AVS2 single white flash in every
  generator (MXL, file, phone). The flash panel is split into two fields that
  are always opposite (constant total light) and swap 8 times around each
  event. The analyzer times every A = B crossing from the edge samples and
  averages them, so slow panels, local dimming, frame-rate conversion, auto
  exposure and tone curves no longer move the event time. The QR names each
  event from half a period before its burst; the burst pattern carries the
  event parity. AVS3 receivers ignore AVS2 sources; update generators and
  receivers together. [Details and simulation](docs/qr-flash.md).
- **Shared phone analyzer** (`PhoneAnalyzer`) in the core for iOS and Android:
  the reading is the median of the last 8 pairs with its spread, video and
  audio latency are medians too. `docs/mobile-native.md` is the native contract.
- **iOS capture:** automatic fastest camera mode; focus, white balance and a
  full-frame exposure locked after 1.5 s; the recording audio session is set
  again on every capture start (after the calibration review it was left in
  playback mode).
- **New, much simpler app UI:** Measure (one AV number, spread, two latencies,
  Save, Restart), Signal (one Start button, options folded), Results. Settings
  has calibration, clock and screen wake; all technical controls and live
  diagnostics are in Settings → Debug. The clock synchronizes on its own.
  Calibration reviews in a modal while the camera stays mounted.
- Removed: the iOS stream/file analyzers, their native tests and the unused JS
  modules of the old UI; the native Mac test sender (PR #60) is not merged.
- New simulator `avsync-optical-sim` (tests/tools/optical_sim.cpp).

## Mobile 2.0.8 build 10 (2026-11-01)

- Focus slow QR work around actual pulses with geometry refresh/reacquisition;
  retain cheap photometry on every frame, including unexpected early/late
  flashes. Eliminate unchanged black-frame identity retries and stop mismatching
  candidates early without relaxing the identity gate or altering timestamps.
- Throttle unidentified full-raster acquisition and avoid duration-ring COW
  allocations. Add buffer/probe/QR/housekeeping timings, workload counts and
  bounded normalized flash traces. Sustained 240-fps device delivery remains
  a hardware check. This diagnostic update does not claim validated physical
  timing accuracy.

- Distinguish the measured sync uncertainty from the assumed 50-ppm holdover
  allowance. The allowance is not measured phone drift and does not increase
  clock correction or latency. Independent repeat checks compare references at
  the same native time without claiming oscillator accuracy.
- Show capture frame gaps, delivered fps, callback/snapshot/analysis costs and
  event-local brackets in Timing diagnostics and Settings. Share a metadata-only
  snapshot distinguishing the current report/reference from the held reading.
- Invalidate an in-flight clock result when time settings change. Preserve saved
  readings, capture timestamps and the existing clock qualification policy.
- Count worker delivery delay consistently in display, Save and diagnostic ages,
  so saving cannot relabel a held reading as live at the freshness boundary.
- Distributed as TestFlight build 10 after local native/portable tests and all
  CI checks passed. Camera-rate selection remains explicit (initial 120 fps).

## Mobile 2.0.8 (2026-11-01)

- Calibration review plays recorded frames with the audio clock: waveform-side
  play/pause, blue playback cursor, tap-to-seek, video playback and accelerated
  held-arrow frame stepping. Save always uses an original captured frame time.
  Crop live review audio/waveform to the retained frame window with its exact
  capture-time offset; retain both sides of the detected contact.
- Move live audio-timecode scanning and report DSP off the serial capture queue.
  One deep snapshot at a time preserves timestamps and bounded packet history;
  route/reset/source changes discard stale results. Add snapshot cost/delivery
  age diagnostics and include worker delay when displaying reading age.
  Physical jitter improvement still requires an iPhone/player comparison.

## 2.0.7 (2026-10-31)

- Video arrival is stamped by a watch thread that polls the video flow head every 0.5 ms (as audio since 2.0.5), not by the analyzer's main loop after it got the grain. A loop that was busy (QR or timecode decode, catching up) when the writer committed stamped the grain late, by up to the remaining work, and a fixed phase between that work and the writer's 20 ms commits could hold for minutes: the two modes on the platform (video 8.6 vs 15.8 ms median, p95 14 vs 31). Lab, analyzer under CPU and memory load: video arrival vs timestamp p50/p95 −16.4 / −11.4 ms → −18.6 / −18.0 ms (the generator commits at about −18.9).
- Finer histogram buckets. `latency_abs_seconds`: 1 ms steps to 10 ms, 5 ms to 60 ms, 10 ms from 400 to 600 ms (59 buckets + Inf); `histogram_quantile` p50 on a 495 ms SRT path now reads 495 (was 350), on 42.7 ms mixer audio 42.6 (was 35.0). `av_offset_seconds`: steps of 0.5–10 ms near 0 next to the grade edges (33 buckets + Inf). All earlier `le` values stay.
- `audio_content_vs_grain_ms` uses the audio content time (the AVS2 packet's send time; legacy: video set time + expected offset). It used the detected time, which is on the grain timeline, so it was always about 0, and `content_vs_grain_av_ms` showed a path's whole video re-stamp (−480 ms on the SRT loop) as an AV difference. Behind a constant re-stamp both now show the shift (−480 / −476.5 ms) and `content_vs_grain_av_ms` the real −3.5 ms.
- `video_content_vs_grain_vs_index_shift_ms` / `audio_content_vs_grain_vs_index_shift_ms` are the sum of content vs grain and the index shift (0 when they agree); they were the difference, so a constant re-stamp counted twice (−960 ms behind a 480 ms re-stamp, now 0). Unchanged (about 0) on a direct link.

## Mobile 2.0.7 (2026-10-31)

- Keep screen awake (on by default) prevents idle dimming/locking during live
  capture, calibration including frame review, and running iOS signal output.
  Pause/stop, leaving the capture tab, backgrounding and module teardown release
  each owner. Settings can disable the feature; measurement brightness is unchanged.
- Share native wake ownership between measurement and generator, restoring the
  original idle-timer setting only after the final owner releases it. No global
  iOS auto-lock setting or measurement timing changes.

## Mobile 2.0.6 (2026-10-31)

- Select 60/120/240 fps or Maximum in Settings. Default to 120 fps for a
  controlled lower-load comparison; preserve the fastest mode's raster when
  supported. A rate change resets live acquisition, retains saved results and
  keeps calibration compatibility tied to the actual capture mode.
- Persist bounded capture diagnostics: recent delivered rate, PTS frame gaps,
  AVFoundation drop reasons, callback/poll durations and gaps around measured
  video events. Drop callbacks and PTS-inferred losses are separate evidence.
- Display acquisition-time clock evidence separately from the current phone
  reference. No change to pulse timing, pairing or latency smoothing.

## Mobile 2.0.5 (2026-10-31)

- Native iOS SNTP and Android GNSS time references, with clock/timebase identity,
  age, RTT/uncertainty, expiry and configurable server/qualification limit.
  Correct latency once using the native monotonic mapping and retain exact
  acquisition-time evidence in saved/exported results. No system clock changes.
- Mobile 2.0.5 adopts the shared core's audio-correlation/quality fixes. Optional
  per-source emit offsets distinguish timestamp-relative and estimated chain
  latency; signed raw values remain in diagnostics. Physical accuracy stays
  unvalidated, capture/source uncertainty unknown. iOS generator uses a qualified
  reference for scheduled source time while retaining estimated output flags.
- Calibration compatibility now includes model/OS/route/sample rate/camera mode;
  the existing UI is retained. Experimental two-way maths bridge is available
  on iOS; real device exchange/wizard is not implemented. Android's clock module
  does not claim the pending capture/generator NDK port.

## 2.0.6 (2026-10-31)

- Absolute-latency metrics per essence: `mxl_avsync_latency_abs_ms` and `mxl_avsync_latency_abs_uncertainty_ms` (gauges, median over the grade window of `AVSYNC_GRADE_EVENTS` events, `NaN` without a value), `mxl_avsync_latency_abs_seconds` (histogram of every event since start, 1 ms to 5 s, +Inf) and `mxl_avsync_emit_offset_mismatch_total` (counter). All exported from the first scrape.
- `AVSyncGeneratorRenderSlow` fires at render p99 above 75 % of the new gauge `mxl_avsync_generator_render_budget_seconds` (grain period + video lead: 30 ms at 50p with the default 20 ms lead), not a fixed 10 ms that a healthy busy node (p99 17.6 ms, 0 late) exceeded permanently. New rule `AVSyncEmitOffsetMismatch`.
- `mxl_avsync_av_offset_ms` is the median over the grade window (the last `AVSYNC_GRADE_EVENTS` valid events, the events the grade uses), as the specification says; before it was the last event. `mxl_avsync_av_offset_deviation_ms` is that window's median deviation (it was always 0). `mxl_avsync_av_offset_seconds` counts every paired event since start, like `events_total`; before it counted the last 1000 retained events and stopped growing after about 8 minutes.
- The audio onset block is rendered 3 ms ahead and committed on time: measured audio emit −24.94 ms (spread 0.02 ms); in 2.0.5 the packet synthesis delayed it to −24.2 … −22.5 ms.

## 2.0.5 (2026-10-31)

- Absolute latency as the headline: `video_latency_abs_ms` / `audio_latency_abs_ms` (emission → arrival) with `*_latency_abs_uncertainty_ms`, never negative. A chain latency below 0 inside its uncertainty is 0 ("0 ± u"); further below 0 gives no value and the flag `emit_offset_mismatch`. The UI latency card and the widget show "v ± u ms" with the clock source, state and accuracy; "arrival vs timestamp", the source emit offsets and the raw chain latency move to a Diagnostics card. The measurement API adds `clock`, `latency_basis` and the absolute fields; all earlier fields stay.
- Source emit offsets, per essence: new live settings `AVSYNC_SOURCE_EMIT_VIDEO_MS` / `AVSYNC_SOURCE_EMIT_AUDIO_MS` (copy them from the generator's `/api/v1/status` `emit_offsets`) win and are labelled `entered`; otherwise the 2.0.2 flow tag of the directly connected generator flow from the Query API (`nmos-tag`); otherwise none, and the latency is "relative to the source timestamp". `source_emit_offsets` gains `video_source` / `audio_source`. No new NMOS tag.
- Exact audio emit offset: the generator commits each event's audio onset at exactly −(`AVSYNC_AUDIO_LEAD_MS` + 5 ms) (measured −24.2 ms, spread < 0.1 ms; `emit_offsets.audio_commit_vs_onset_ms`, `audio_ms` = its p50, `audio_nominal_ms`), and the analyzer stamps audio arrival with the commit seen by a second reader polling every 0.5 ms. Direct link: audio chain +1.1 ms with the nominal (2.0.4 bench: −2.1, p5 −4.4, p95 +4.8), about +0.3 with the measured value. Audio absolute-latency uncertainty 1.5 ms (was 6).
- Legacy signal: an analyzer that saw the marker change late (grains skipped while it was starved for CPU) graded the event at the late grain, one to six frames off (warn/fail, AV down to −120 ms). Since 2.0.4 it catches up before it jumps, so the gaps were longer than in 2.0.1. The strip names each grain's position in the period, so the event time is now taken from it (flag `event_time_from_strip`). Lab, on-time generator, analyzer under CPU and memory load, 3 min: 2.0.5 before this fix 223 pass / 60 warn / 83 fail / 40 missing_video, after 358 pass / 0 warn / 0 fail (8 `out_of_range`, 1 `missing_audio`). A legacy chirp found again by the detector's rescans next to a paired one is no longer reported as `missing_video`.
- Alert rules in `deploy/prometheus/avsync-rules.yaml`, checked and unit-tested with promtool in CI: missing-event ratio, no events, input grains skipped, grade, generator missed/late grains, render p99. `AVSyncNoEvents` matched no series before (label mismatch between `input_state` and `events_total`); fixed.
- `tools/bench_paths.py`: per-release bench over several analyzer paths (events deduplicated by `event_id`, losses by reason, AV sync, warn/fail share, latency, correlation, generator missed/late).
- The live pairer reports `missing_video` only after a warm-up of two event periods, so an analyzer that starts mid-event does not count that event as lost.

## 2.0.4 (2026-10-31)

- Generator render cost: the AVS2 picture is no longer drawn and packed in full on every grain. Bars, icon and titles are drawn once per settings change; each grain redraws and repacks only what changed (sync scale, flash edges, QR and event line per event, GIF frames), byte-identical to a full render. 1080p50: 7.9 → 0.84 ms per grain (p99 10.8 → 3.7 ms); the v210 packer is also faster (2.5 → 1.6 ms for a full frame). Lab, node-like load (two bursty busy loops per generator CPU plus four memory-bandwidth threads, 5 min): 2.0.3 missed 805 grains/min (27 %) and committed p50 +37 / p99 +118 ms after `T_k` at 0.48 core; 2.0.4 missed 0, commit p50 −16.8 / p99 −7.2 ms (before `T_k`), 0.14 core.
- New `mxl_avsync_generator_render_seconds` histogram (render + pack per video grain).
- Analyzer reads every input grain in order and catches up after a stall, instead of jumping to the newest grain whenever it was one behind. Jumping skipped the grain with an event's first flash frame under CPU load and gave events one frame off (lab node-like load: 34 of 602 → 0 of 607). New `mxl_avsync_input_grains_skipped_total{essence="video"}` counts grains not analysed (written invalid by a source that missed them, overwritten, or a stall longer than half the flow history).
- `mxl_avsync_events_total{result}` is a real counter: every closed event is counted once, under `paired` or its reason. Before, it counted the last 1000 retained events, so it stopped growing after about 8 minutes (and `AVSyncNoEvents`, `rate(...paired[1m]) == 0`, could fire on a healthy analyzer). New results `quality` and `other`. An audio event that no video event claims within its window is now reported as `missing_video` (it was dropped silently); with a 2.0.3 generator missing 27 % of grains, 14 of 361 events were lost this way in 3 min and are now counted.
- Live analyzer pairing keeps only open events and recent observations; before, its history grew for the life of the process.

## 2.0.3 (2026-10-30)

- Audio correlation is the best sub-sample match of the expected chirp. The AVS2 decoder correlates at 8 kHz, where the generator's chirp sits half a sample off the grid, and took the value at the integer lag: a bit-exact MXL path read 0.80, while a resampling path (x264 + AAC over SRT) read up to about 0.98. It is now the maximum over sub-sample shifts of the reference (±0.5 sample, 1/20 steps); the timecode is not in the 30 ms window. Bit-exact AVS2 0.796 → 1.000, AAC 128k 0.976 → 1.000, Opus 128k 0.796 → 1.000, legacy 0.994 → 1.000; added noise lowers it. Timing is unchanged (identical offsets in every case).
- One quality rule: `good` needs a correlation of at least 0.85 and no clipping, for detector hits (analyzer, phone) and AVS2 packets alike (AVS2 packets were always `good`). AVS2 events on a clean path move from the 0.25 ms to the 0.05 ms audio uncertainty row.
- The 2.0.1 operations note "about 0.80" for AVS2 is corrected: it was this measurement error, not a property of the signal. Alert thresholds near 0.9 work for AVS2 again.

## 2.0.2 (2026-10-30)

- The live generator no longer drops video grains under CPU load. It wrote grain `k` only after `T_k` (render, then commit about one render time late), took the grain index from `mxlGetCurrentIndex`, which rounds to the nearest grain, and so skipped a whole grain whenever the loop woke more than half a grain late. A skipped event grain showed as a single event one frame off (−20 ms at 50p, `video_content_vs_grain_ms` −20). Now grain `k` is rendered right after grain `k − 1` is committed and committed at `T_k − AVSYNC_VIDEO_LEAD_MS` (new, default 20 ms, restart, 0–100); a late grain is still written, and grains are skipped only when the writer is more than four grains behind. Lab, generator and analyzer sharing two CPUs with a bursty load (5 min): missed grains 44/min → 0, events one frame off 10 of 605 → 0 of 605, video commit vs `T_k` median +13.5 ms → −18.6 ms.
- Audio is written by its own thread (as SPECIFICATION §2.2 describes) every 10 ms block, between `AVSYNC_AUDIO_LEAD_MS` and that lead plus one block ahead of its timestamp. Before, it was written once per video grain after the video render, so a slow render also shortened the audio lead.
- `mxl_avsync_output_frames_late_total{essence="video"}` now counts generator grains committed after their own timestamp (before: a loop that woke more than one grain late). With the default lead it stays 0 unless the generator falls more than 20 ms behind.
- Presentation of latency: the UI and `/api/v1/measurement` lead with the index-based offset, labelled "AV sync (what MXL consumers see)" (new `av_sync_ms`); the per-essence latency is labelled "arrival vs timestamp" (new `video_arrival_vs_timestamp_ms` / `audio_arrival_vs_timestamp_ms`, same values as `video_latency_ms` / `audio_latency_ms`) with a note that directly behind the generator it shows the generator's own write timing. Existing fields keep their names and values.
- The generator publishes its emit offsets (commit time − content timestamp): `/api/v1/status` `emit_offsets` (video −`AVSYNC_VIDEO_LEAD_MS`, audio −(`AVSYNC_AUDIO_LEAD_MS` + 5 ms), plus the measured video commit time p50/p99/max), and the NMOS flow tag `urn:x-mxl:tag:avsync-emit-offset-ms/v1.0` on its video and audio flows. An analyzer with a Query API (`NMOS_QUERY_ADDRESS` or the registry address) reads the tag of the flows it reads and adds `video_chain_latency_ms` / `audio_chain_latency_ms` (and the `*_source_emit_offset_ms` used) to events and the measurement; its status shows `source_emit_offsets`. Behind a gateway (no tag) chain latency stays absent.
- `AVSYNC_PTP_STATUS_URL`: optional `grandmaster`, `port_state`, `ptp4l_offset_ns`, `phc2sys_offset_ns` and `path_delay_ns` in the page fill `gm_present`, `gm_identity`, `port_state` and `master_offset_ns` and show the offsets and path delay in the status. The two-key page still works.

## 2.0.1 (2026-10-30)

- `AVSYNC_EVENT_RATE` and `AVSYNC_AUDIO_TIMECODE` are live settings: when set in the environment they are start values, and the Signal API/UI change them on the running generator (before, the change was silently ignored with `ok:true`).
- Kernel clock: `esterror` at the 16-s kernel default is "not reported" even when `maxerror` is low, so ptp4l + phc2sys hosts (esterror 16 s, maxerror 0) lock with unknown accuracy instead of "estimated error exceeds clock limit". `maxerror` above 1 s (about 33 min without a discipline update, e.g. phc2sys stopped) unlocks.
- The live MXL generator draws the uploaded source picture next to the Title, replaced by a new upload and restored after a container restart (not a new pod: `/config` is an emptyDir); before, only file output showed it. Pictures are decoded once, outside the lock the generator uses, and scaled at load to at most 256 px per side; uploads above 16 MiB, 600 frames or 64 MiB decoded are refused with 413, a failed upload keeps the previous picture, and a broken stored picture is skipped with a `source_image_skipped` warning. `mxl_avsync_output_frames_missed_total{essence="video"}` now counts generator grains never written (it was always 0).
- Operations (docs only): with AVS2, `mxl_avsync_audio_correlation` is about 0.80 (legacy about 0.99), so review alert thresholds near 0.9; AVS2 events no longer carry the per-event `video_drop` reason (no frame counter strip), while `mxl_avsync_video_drops_total` / `mxl_avsync_video_duplicates_total` are stubs that were always 0 in every version; for a staggered upgrade run 2.0 generators with `AVSYNC_AUDIO_TIMECODE=legacy` until every analyzer runs 2.0. SPECIFICATION no longer claims that `config.json` is written.

## 2.0.0 (2026-10-29)

- Introduce the shared AVS2 QR + flash picture in file, MXL and iPhone sources
  and receivers. Decode full event identity independently of flash timing;
  retain legacy input compatibility. Upgrade compact-signal receivers together.
- Replace per-frame full-picture rectification on iOS with sparse camera-plane
  photometry. Support crops retaining QR quiet zone and flash field, validate
  pulse-time QR evidence, and preserve onset through delayed QR pixel settling.
- Center the app icon above AVsync, use Title for the existing saved source
  label, remove the obsolete extra Title control and render a smaller subtitle.
- Draw a black centerline on the moving sync box and keep white scale ticks
  above it, using the same foreground in native iPhone and server rendering.
- Refresh public project-site screenshots and release installation guidance.


- Keep the last valid mobile measurement saveable through temporary signal loss,
  label its age and spread, and preserve acquisition time in saved/exported results.
  Source changes and explicit clears still discard the retained snapshot.
- Stabilize the camera outline with bounded hold/fade and corner smoothing;
  reject one-off geometry jumps and expire lost targets within 600 ms. The
  detector's timing, validity gates and AV samples remain unchanged.

- Fix source-picture selection so Apply enables and uploads PNG/GIF files; retain
  failed or newly selected uploads and reset the file input on Apply/Discard.
- Show only role-appropriate previews and replace unavailable images with a
  recoverable placeholder. Generator pages no longer request analyzer input.
- Move generator activity from the red banner to a green header status pill,
  with neutral muted/stopped states. Error banners remain for actual failures.


- Brand the mobile app AVsync, enlarge the header mark and generate separate
  iOS launcher, framed content and Android adaptive/themed icons from one SVG.
- Show the applied calibration and saved date in mobile settings; distinguish
  inactive corrections from 0 ms and dismiss the sheet by tapping its backdrop.

- Share the server color-bar/sync-scale renderer with the iPhone generator.
  Add saved source name/subtitle and a private system-picker image import.

- Add a native iPhone fullscreen generator (1200 baud, 1/2 Hz) and automatic
  optical/tile search in the live analyzer. Preserve source-frame timing across
  camera frame rates and explicitly mark phone source latency as estimated.

- Integrate compact audio-only timecode across the generator, file/live analyzers
  and native iOS app, with CRC/FEC, full event identity and legacy compatibility.
- Align each white pulse to chirp onset and add draft-preserving 1/2-Hz and
  1200/600-baud controls. Count skipped live collisions; reject overlapping files.
- Decode audio without picture/QR and show separately estimated phone latency,
  independent signal pills, picture outline and current-stage diagnostics.
- Restore working native capture/calibration, retain zero correction without
  calibration, and preserve antialiased generator text. Add end-to-end channel,
  file, native iOS and form regressions; hardware timing remains unverified.

## 1.0.1 (2026-10-26)

- Fixed a pre-existing `--locate` failure on scaled, padded full-renderer signals: QR/text squares could displace real corners. Spatial candidate retention, local ring refinement, strip/geometry checks and stable 640×360 rectification now recover the full picture. Regression coverage checks actual corner coordinates and multiple marker sequences/states.

- NMOS node labels equal `NMOS_LABEL` exactly, with the role on the device label; sender and receiver labels are unchanged.
- Clock source selection: explicit URL override, optional read-only ptp4l management queries, then kernel fallback, with `sync_source`, reasons and PTP grandmaster/offset diagnostics in status, UI and metrics. Unreported kernel PTP error defaults no longer prevent lock; NTP still requires a configured TAI offset and reported error within the limit.
- Web Signal and Settings forms preserve local edits during periodic status/preview refreshes. Apply/Discard and Unsaved changes are explicit; failed saves and edits made during an in-flight save are retained.

- Readiness no longer waits for analyzer routes, input flows or signal, preventing a deployment deadlock when controllers route only ready pods. `/readyz` checks process/HTTP health and configured NMOS Query API registration; the generator also waits for output-flow creation. Media state remains visible through `/statusz`, metrics and the UI. Regression coverage includes startup before routing, unroute/reroute, signal loss and registry disappearance.

## 1.0.0 (2026-10-25)

- Clock check without an external URL: `sync_state` comes from the kernel clock (`adjtimex(2)`, read-only, no privilege). `locked` needs STA_UNSYNC clear, a TAI offset and `esterror` ≤ `AVSYNC_CLOCK_MAX_ERROR_US` (default 100). It cannot tell PTP from NTP. `AVSYNC_PTP_STATUS_URL` stays as an override. New gauges `mxl_avsync_clock_synchronized`, `mxl_avsync_clock_esterror_seconds`, `mxl_avsync_clock_tai_offset_seconds`; `/api/v1/status` `ptp` has `clock_synchronized` and `tai_offset_s`.
- Web UI: the Measurement tab shows every measurement value as labelled cards next to the result picture. Events show UTC ISO time and offsets at 0.1 ms. The header, tabs, cards and colours follow the sibling functions, with a light theme. `/api/v1/status` has `video_rate_fps`.
- The generator's audio flow has a proper description, like the video flow.

- Event model, chirp synthesis and matched-filter detection, marker and Gray strip, pairing, grading and statistics in `avsync-core`.
- `mxl-avsync generate`, `analyze`, `validate` and `merge`. Default file is MOV + ProRes 422 HQ + PCM 24-bit. Container time bases are checked.
- `mxl-avsync serve` with REST, widgets, `/livez`, `/readyz`, `/metrics` and an IS-04/IS-05 node for `AVSYNC_ROLE=generator|analyzer`.
- Clean PCM timing error is ~0 ms (target ≤ 0.1 ms). SNR 10 dB and the G.711 table-codec test aid are 100 % detection on the unit rows in `docs/test-matrix.md`.
- Live MXL video (`video/v210`) and audio (`audio/float32`) reader and writer in `mxlio/`, linked only into `mxl-avsync`. Interlaced flows are fields. `/readyz` is 200 when those flows are open. Closed loop on one host: set offsets 35, 0 and −35 ms came back as 35.0, 0.0 and −35.0 ms.
- Result picture flow `uuid_v5("mxl-avsync/<seed>/flow/result/<format>")` (default 960×540). About 1 fps JPEG previews at `/api/v1/preview/input.jpg` and `/api/v1/preview/generated.jpg` (404 `no frame yet` until a frame exists). No preview stream.
- With `NMOS_REGISTRY_ADDRESS` set, `nmos_registered` and `mxl_avsync_nmos_registry_up` follow the Query API (`GET /x-nmos/query/v1.3/nodes/<id>` on `NMOS_QUERY_ADDRESS` or the registry host, port `NMOS_QUERY_PORT`). `/readyz` stays 503 until that node is listed. `mxl_avsync_nmos_activations_total` counts IS-05 activations. The header pill reads `registered`, `not registered` or `off`.
- NMOS node is nmos-cpp `fe303849` when enabled. Ids stay `mxl-avsync/<seed>/...`. DNS-SD is off by default. IS-05 activation opens the analyzer's readers. A taken NMOS port exits 75. The ST 2110 hour run is not a feature of this repo; it goes through mxl-st2110-gateway.
- `AVSYNC_PTP_STATUS_URL` is polled for `{"sync_state","accuracy_ns"}`. Only `http://` is accepted. A missing URL or a failed read leaves `sync_state` `unknown`. When the clock is `locked` and the QR names the event, live results include `video_latency_ms`, `audio_latency_ms`, the index shifts and `av_offset_arrival_ms`.
- `mxl-avsync paths` lists `sibling-gateways` instead of `srt-live`, `g711-sip`, `st2110-loop` and `fabrics-cross-node`.
- Live results include `video_content_vs_grain_ms`, `audio_content_vs_grain_ms` and `content_vs_grain_av_ms` from the QR or chirp time and `mxlGrainInfo.index`. Arrival comparisons are added only when the PTP clock is locked.
- An IS-05 `master_enable: false`, or a change of domain or flow id, closes the analyzer readers on the next loop. `input_state` becomes `not_routed` (or `waiting` when the new flow is not in the scan path yet) and `/readyz` is not ready. Paired events stop until the new route is open.
- `PATCH /api/v1/generator` and `PUT /api/v1/config` change a live key such as `AVSYNC_AV_OFFSET_MS` on a running process, including when that variable was set in the environment at start. The next events use the new offset. Import still skips env-set keys.
- The current grade, the grade metric and the result picture become `invalid` after `AVSYNC_STALE_S` without a new valid event. The measurement then names the age and does not repeat the in-sync sentence.
- The offset histogram, `mxl_avsync_audio_correlation`, `mxl_avsync_audio_level_dbfs` and the analyzer's `mxl_avsync_output_frames_total{essence="video"}` follow the live events and the result writer.
- `GET /api/v1/events` returns the newest `limit` records, newest first, and a `total` count. `since` still drops older sequence numbers.
- The result picture draws the signed offset at about a third of the picture height, the sentence under it, a 60 s trend in the bottom third, the input state, the age, and the full-picture states NO SIGNAL, WAITING, NOT ROUTED and NO EVENTS.
- The node label includes the role and is not the device label. Senders, flows and the device carry `urn:x-mxl:tag:test-signal/v1.0`. Video flow descriptions include the rate and the offset. Receivers publish BCP-004-01 constraint sets. `interface_bindings` names the host interface. Node `hostname` has no domain suffix.
- Settings groups the keys from `GET /api/v1/config`, applies them with `PUT`, shows validation errors and `restart_required`, keeps env-set keys read-only, and exports and imports the document. Grading windows are in that form.
- The `avsync` widget shows the signed offset, the sentence and the grade colour, the latency only when a measurement has one, and a trend from the statistics series. Grey is the invalid state. The `generator` widget shows TEST SIGNAL ACTIVE, the set offset, and mute and stop controls.
- The result picture keeps text inside a 5% margin, uses a luma step of at least 300 against the grade colour, names the latency or `reference: unknown`, the routed sender ids, a timestamp and the event count.
- Tabs take their address from the URL hash (`#Input`, `#Events`, `#NMOS`, `#Status`, and the role's other tabs).
- The web page has Input, NMOS, Status and Events tabs, and header pills for role, label, version, NMOS (`registered`, `not registered` or `off`), health and input state. `/api/v1/status` includes `nmos_enable` and `nmos_port`.
- A generator that finds a leftover domain with a different id names `MXL_OUTPUT_DOMAIN_ID` and `NMOS_SEED` in the status detail and fails `/livez`. It does not delete that directory.
- Demo Compose file and Kubernetes pod run both roles on a shared memory volume with NMOS and DNS-SD off. No registry.
- QR decode is zxing-cpp 2.3.0, the decoder named in the spec. Encode stays Nayuki. The earlier quirc decoder is gone.
- Metrics are exported from process start, at 0 until something happens. The names are `mxl_avsync_info`, `mxl_avsync_generator_active`, `mxl_avsync_generator_audio_muted`, `mxl_avsync_generator_events_total`, `mxl_avsync_output_frames_total`, `mxl_avsync_output_frames_late_total`, `mxl_avsync_output_frames_missed_total`, `mxl_avsync_input_state`, `mxl_avsync_input_resyncs_total`, `mxl_avsync_events_total`, `mxl_avsync_grade`, `mxl_avsync_av_offset_ms`, `mxl_avsync_av_offset_deviation_ms`, `mxl_avsync_av_offset_seconds`, `mxl_avsync_video_drops_total`, `mxl_avsync_video_duplicates_total`, `mxl_avsync_audio_correlation`, `mxl_avsync_audio_level_dbfs`, `mxl_avsync_reference_sync`, `mxl_avsync_nmos_registry_up`, `mxl_avsync_nmos_activations_total`. `mxl_avsync_video_latency_ms` and `mxl_avsync_audio_latency_ms` are not exported.
- The image `HEALTHCHECK` calls `/livez` on `WEB_PORT` (default 8180).
- The Events tab shows a TAI timestamp instead of the raw nanosecond count, offsets to 0.1 ms, and correlation to three decimal places.
- An IS-05 receiver activation needs `transport_params` with `mxl_domain_id` and `mxl_flow_id`. `sender_id` alone does not route the analyzer.
- Image `ghcr.io/leeo86/mxl-avsync`. The runtime user is 1000:1000. The build stage runs the unit tests. `cap_sys_nice` is not set. `v1.0.0` is not tagged yet. `deploy/k8s/deployment.yaml` is one Deployment per role and was not applied. AMWA IS-04-01, IS-04-02, IS-05-01 and IS-05-02 run in CI via `tests/nmos/amwa.sh`; that job was not executed on the machine that added it.
- SIGTERM removes this node's resources from the registry before the process exits. The IS-04-02 suite is aimed at the registry registration and query ports. The CI registry priority is 0. AMWA results of Not Applicable, Test Disabled, Could Not Test, Manual and Not Implemented are accepted.

## 1.1 / 2.0

- Fiducial search for a scaled or cropped picture, `analyze --locate`.
- File-mode H.264 bitrate rows and G.711 PCMU/PCMA at 8 kHz, as test aids only (FFmpeg). Not live SRT or SIP inputs.
- Cross-node merge view (`merge`, `POST /api/v1/merge`).
- Phone measurement core (rolling shutter, calibration) and the Expo app sources under `mobile-app/`.
