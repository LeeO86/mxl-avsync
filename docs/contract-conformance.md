# Conformance

How mxl-avsync (the container, not the phone apps) meets the contract for MXL media functions. Status: met, gap, or not applicable. § means `SPECIFICATION.md`. "Tested with the image" means by hand with the container image, not in CI. A SHOULD that is not met is a gap too, with "SHOULD" in the text.

104 met, 27 gaps, 58 not applicable.

| Id | Status | Evidence |
| --- | --- | --- |
| CON-1 | met | This table. The gaps below are open. |
| CON-2 | met | This table. |
| CON-3 | met | This table: a deviation from a SHOULD is a gap with "SHOULD" in the text. |
| CON-4 | met | This file. |
| CFG-1 | met | `app/config.cpp`; one optional JSON file (`AVSYNC_CONFIG_FILE`). |
| CFG-2 | met | `load_config()` in `app/config.cpp`. |
| CFG-3 | met | Unknown variables are never read. |
| CFG-4 | gap | Exit 78 with the name of the setting (`tests/integration/contract.py`). But a few numbers (for example `AVSYNC_RESULT_RATE`, `AVSYNC_HOLD_MS`) have no limits. |
| CFG-5 | met | §10. |
| CFG-6 | met | §10.4. `STATE_DIR` is the second name of `AVSYNC_STATE_DIR` (`tests/unit/test_config.cpp`). |
| CFG-7 | met | There are no secrets; the export says `"secrets": false`. |
| CFG-8 | met | Nothing is fetched from the internet. |
| CFG-9 | met | The environment wins over `config.json` (CFG-2); the function writes no settings. |
| MXL-1 | met | `scan_flows()` in `mxlio/domain.cpp`; two domains with one id: the running one, then the original. `tests/integration/reopen.py`. |
| MXL-2 | met | `ensure_output_domain()`; `tests/integration/live.sh`. |
| MXL-3 | met | Exit 78 when `MXL_OUTPUT_DOMAIN_ID` is set. Without it `/livez` is 503. The file stays and the text names both ids. `tests/integration/contract.py`. |
| MXL-4 | met | A directory with another id is not written (MXL-3). |
| MXL-5 | met | `domain_def.json` and `options.json` are only written when they are missing. |
| MXL-6 | met | No `hostIPC` in `deploy/`; tested with the image in its own IPC namespace. |
| MXL-7 | met | `video/v210`, `audio/float32` (§5.4). |
| MXL-8 | gap | The flow ids depend on the video format, the number of channels and the result format (`nmos/ids.cpp`). A change of `AVSYNC_RESULT_RATE` keeps the id. |
| MXL-9 | met | `MXL_HISTORY_DURATION_NS`, default 200 ms. |
| MXL-10 | met | §17 (flows per role) and `docs/performance.md` (tmpfs). |
| MXL-11 | met | Audio 720 samples: a commit is 480, up to 720 at the start of an event. Video 1. |
| MXL-12 | met | `tests/integration/reopen.py`: 24 cases, the new picture and the new sound within 3 s. |
| MXL-13 | met | `input_grains_skipped_total`, `input_resyncs_total`, `input_missing_samples_total` (`tests/integration/liveness.py`). |
| MXL-14 | not applicable | The analyzer waits for each grain; there is no read delay. |
| MXL-15 | met | Commit in `docker/Dockerfile` and `.github/workflows/ci.yaml`. |
| MXL-16 | not applicable | A rule for the whole installation; the commit is in the label `io.dmf.mxl.revision` and in `mxl_avsync_info`. |
| MXL-17 | met | No change of the commit so far. |
| MXL-18 | met | Clean-up only after the id was checked; removal only with the own id, read again right before, and never with another domain below. `tests/integration/contract.py`. |
| TIM-1 | met | `mxlio/engine.cpp`, §2.2. |
| TIM-2 | met | The writers sleep on TAI. |
| TIM-3 | gap | The offset and the clock state are in `/api/v1/status` and in the metrics, not in `/readyz`, and nothing is logged. |
| TIM-4 | met | Picture and sound of an event are placed on one TAI time (§5). |
| TIM-5 | not applicable | The generator has no input; the analyzer's result is a measurement. The lead of the generator is in §2.2. |
| NMOS-1 | met | nmos-cpp; the AMWA suites run in CI (`tests/nmos/amwa.sh`). |
| NMOS-2 | met | `nmos/node.cpp`. |
| NMOS-3 | met | `nmos/ids.cpp`; the same ids after a restart in `tests/integration/contract.py`. |
| NMOS-4 | met | The id depends on the role of the port (video, audio, result). |
| NMOS-5 | met | UUIDv5 of the seed. |
| NMOS-6 | met | `tests/integration/contract.py`. |
| NMOS-7 | met | On node and device, `tests/integration/contract.py`. |
| NMOS-8 | met | `AVSync Test:Video` and so on (`nmos/node.cpp`). |
| NMOS-9 | met | Fixed labels, §7. |
| NMOS-10 | met | Labels are unique within the node. |
| NMOS-11 | not applicable | Labels cannot be changed by a user. |
| NMOS-12 | met | The ports follow from `AVSYNC_ROLE` and `AVSYNC_RESULT_ENABLE`. |
| NMOS-13 | met | §10.4. |
| NMOS-14 | met | Default `false`, then no registry is searched and none is announced to. |
| NMOS-15 | met | Registry gone and back empty: the node returns, `tests/integration/contract.py`. |
| NMOS-16 | met | `NMOS_HOST_ADDRESS`, else all IPv4 addresses that are not loopback or link-local, the first one in `href`, named in the log. `tests/integration/connections.py`. |
| NMOS-17 | met | See NMOS-16. `127.0.0.1` only when it is set, or with a warning when the host has no other address. |
| NMOS-18 | not applicable | There are no public URLs. |
| NMOS-19 | met | Also with `auto` in a PATCH, `tests/integration/contract.py`. |
| NMOS-20 | met | `tests/integration/contract.py`, `nmos.sh`. MXL parameters need v1.2 of the Connection API. |
| NMOS-21 | met | `tests/integration/reopen.py` "off_on". |
| NMOS-22 | met | `tests/integration/contract.py`. The exception is NMOS-26. |
| NMOS-23 | met | State `waiting`, then `running` when the flow appears. |
| NMOS-24 | met | `routes.json`; reader, IS-05 and IS-04 are the same after SIGTERM and SIGKILL. `tests/integration/connections.py`. |
| NMOS-25 | met | It only reads other flows from the Query API. |
| NMOS-26 | gap | Another flow id on a sender is refused with 400. `master_enable: false` stops a sender and removes its flow (`tests/integration/sender_enable.py`). But a receiver accepts a PATCH with only a `sender_id` and stays `not_routed`. |
| NMOS-27 | met | The API answers as soon as the process listens. |
| NET-1 | met | `WEB_PORT`, `NMOS_PORT` (+ 1 for the WebSocket). |
| NET-2 | met | `tests/integration/live.sh` runs several instances on one host. |
| NET-3 | met | `tests/integration/contract.py`. |
| NET-4 | met | `deploy/k8s/deployment.yaml` uses the pod network. Host networking only for `AVSYNC_PTP_SOCKET` (§10.3). |
| NET-5 | not applicable | There are no such listeners. |
| NET-6 | not applicable | There are no listeners inside the container only. |
| NET-7 | gap | One port and no other hosts. SHOULD: absolute paths (`/api/...`), so not under a sub-path. |
| NET-8 | gap | SHOULD: a source picture is sent in one request. |
| HLT-1 | met | Heartbeat of the process and of each media thread, and the own domain. `tests/integration/liveness.py`. |
| HLT-2 | met | `tests/integration/contract.py`, `nmos-registry.sh`. "Registered" means that the Query API has returned the node; after an unclean end this can still be the record of the old process. |
| HLT-3 | met | `tests/integration/nmos-registry.sh`: an analyzer without routes is ready. |
| HLT-4 | gap | One slow or silent client does not matter (`tests/integration/slow_client.py`), and idle connections on the web port make room (`tests/unit/test_http.cpp`). But 32 clients that send a body slowly can hold `/livez` for up to 10 s, and very many idle connections on `NMOS_PORT` use up the file descriptors. Not measured under full load. |
| HLT-5 | not applicable | The start takes a few seconds. |
| HLT-6 | met | `tests/integration/contract.py`. |
| SHD-1 | met | Media, NMOS node, own domain, 143. `tests/integration/contract.py`. |
| SHD-2 | met | See MXL-18. A domain in which another process writes stays, `tests/integration/contract.py`. |
| SHD-3 | not applicable | There are no child processes. |
| SHD-4 | met | 3.2 s with a registry that never answers, `tests/integration/contract.py`. |
| SHD-5 | met | SIGKILL and start with the domain left behind, `tests/integration/contract.py`. |
| SHD-6 | met | See SHD-5. |
| STA-1 | met | `AVSYNC_STATE_DIR`, default `/config`. |
| STA-2 | not applicable | There is no library and no recording. |
| STA-3 | met | `docs/platform-handoff.md`: the source picture, `senders.json` and `routes.json` are the only stored files. |
| STA-4 | met | Read before the start of the media. |
| STA-5 | met | Temporary file, sync, rename (`util/files.hpp`). |
| STA-6 | met | A picture, three yes/no values and the ids of two connections; there is one format of each so far. |
| STA-7 | met | A picture, a `senders.json` or a connection that cannot be read is skipped with a warning. |
| STA-8 | not applicable | There is no library. |
| STA-9 | not applicable | There is no library. |
| STA-10 | not applicable | There is no library. |
| STA-11 | gap | Not tested with a full volume. |
| STA-12 | gap | A generator starts with its test signal, also when it was stopped or muted before the restart. `AVSYNC_AUDIO_ENABLE=false` starts it muted. |
| STA-13 | not applicable | There are no secrets. |
| EXP-1 | gap | Settings only; the source picture and the connections are not part of it. |
| EXP-2 | gap | An import applies to the running process and is not stored. |
| EXP-3 | met | Merges, and keys of the environment are listed as skipped (§16.2). |
| EXP-4 | not applicable | There are no secrets. |
| EXP-5 | gap | The source picture is not named in the export. |
| API-1 | met | §16.2. SHOULD: there is no OpenAPI document. |
| API-2 | gap | SHOULD: the UI polls; the WebSocket sends one message only. Slow clients do not disturb others (`tests/integration/slow_client.py`). |
| API-3 | met | The state comes from the server. |
| API-4 | not applicable | There is no token. |
| API-5 | met | `/api/v1/info`, `mxl_avsync_info`. |
| OBS-1 | met | `tests/integration/metrics.sh`. |
| OBS-2 | met | `mxl_avsync_`. |
| OBS-3 | met | §16.5. |
| OBS-4 | gap | The labels have fixed words, except `identity` of `ptp_gm_info`, one value per PTP grandmaster. |
| OBS-5 | met | `mxl_avsync_info`. |
| OBS-6 | met | `clock_synchronized`, `clock_tai_offset_seconds`. |
| OBS-7 | not applicable | No real-time scheduling. |
| OBS-8 | met | Late and missed frames per output, skipped input grains, missing input samples, resyncs. |
| OBS-9 | met | Counters in memory, on a web thread. |
| OBS-10 | gap | JSON lines with a level on stderr. The messages of nmos-cpp and of a failed start are plain text, and there is no general rate limit (SHOULD). |
| OBS-11 | met | `tests/integration/contract.py`. |
| PRV-1 | not applicable | There is no video or audio stream; the UI shows a still picture once per second. |
| PRV-2 | not applicable | See PRV-1. |
| PRV-3 | not applicable | See PRV-1. |
| PRV-4 | not applicable | See PRV-1. |
| PRV-5 | not applicable | See PRV-1. |
| PRV-6 | not applicable | See PRV-1. |
| PRV-7 | not applicable | See PRV-1. |
| PRV-8 | not applicable | See PRV-1. |
| WID-1 | met | `tests/integration/contract.py`. |
| WID-2 | gap | `/widget/avsync`, `/widget/generator`. The parameter `theme` is refused with 400. |
| WID-3 | gap | Default `'self'`, no `X-Frame-Options` (`tests/integration/api.sh`). The value is not checked. |
| WID-4 | gap | `/widgets` sends no CORS header, the widget pages send `*`. |
| WID-5 | gap | 400 and 404. Another method gets 404, not 405. |
| WID-6 | gap | Both messages are sent, `widget-ready` before the first state. |
| WID-7 | met | 240×120 and 240×80. Not checked by a test. |
| WID-8 | gap | Works by touch, but the buttons are smaller than 44 px (SHOULD). |
| WID-9 | gap | It polls again by itself, but a lost connection is not shown. |
| WID-10 | gap | SHOULD NOT: the generator widget can stop and mute the test signal without a question. |
| WID-11 | met | There is no login. |
| WID-12 | met | All parameters are optional. |
| TAL-1 | not applicable | No tally. |
| TAL-2 | not applicable | No tally. |
| TAL-3 | not applicable | No tally. |
| TAL-4 | not applicable | No tally. |
| TAL-5 | not applicable | No tally. |
| TAL-6 | not applicable | No tally. |
| TAL-7 | not applicable | No signal is passed through. |
| SEC-1 | met | uid 1000 in the image; tested with uid 12345. |
| SEC-2 | met | Tested with all capabilities dropped and `no-new-privileges`. |
| SEC-3 | met | Tested with a read-only root file system; `/tmp` 16 MiB. |
| SEC-4 | not applicable | It writes its output domain into the MXL root. |
| SEC-5 | gap | A picture has a size limit and a fixed file name (`tests/integration/source-image.sh`), but it is held in memory. |
| RES-1 | gap | `docs/performance.md` has CPU and memory at 1080p50, but no exact CPU type. |
| RES-2 | met | No fixed CPUs. |
| RES-3 | not applicable | There are no memory checks. |
| RES-4 | met | No CPU flags beyond the x86-64 baseline; Blend2D detects features at run time. |
| RES-5 | met | Ordinary threads; nothing prevents exclusive CPUs. |
| RES-6 | met | `docs/performance.md` names memory and tmpfs of both roles. |
| RT-1 | not applicable | No real-time scheduling. |
| RT-2 | not applicable | No real-time scheduling. |
| RT-3 | not applicable | No real-time scheduling. |
| RT-4 | not applicable | No real-time scheduling. |
| RT-5 | not applicable | No real-time scheduling. |
| GPU-1 | met | Not used (§15). |
| GPU-2 | not applicable | No GPU. |
| GPU-3 | not applicable | No GPU. |
| CLS-1 | not applicable | Not a gateway. |
| CLS-2 | not applicable | Not a permanent function. |
| CLS-3 | not applicable | Not a gateway. |
| CLS-4 | not applicable | Not a gateway. |
| CLS-5 | not applicable | Not a gateway. |
| CLS-6 | not applicable | Not a replication agent. |
| REL-1 | met | A version is never pushed twice, and there are no moving tags like `2.3` (`.github/workflows/container.yaml`). |
| REL-2 | met | `CHANGELOG.md`. |
| REL-3 | met | `.github/workflows/container.yaml`, `docker/Dockerfile`. |
| REL-4 | met | An image for a version tag is only built after every unit and integration test (`.github/workflows/container.yaml`). |
| REL-5 | met | `tests/integration/contract.py`. |
| REL-6 | gap | README, changelog, licence, `NOTICE`, `THIRD_PARTY_LICENSES.md`, `deploy/`. The table of settings is in SPECIFICATION §10, not in README. |
| REL-7 | met | No details of an installation. |
| REL-8 | gap | From 2.3.0 on, the image digest is added. Commit, MXL commit, rollback and hardware tests are not listed for every release. |
| REL-9 | met | "What changes for the platform" in the release notes. |
| PLT-1 | not applicable | For the platform. |
| PLT-2 | not applicable | For the platform. |
| PLT-3 | not applicable | For the platform. |
| PLT-4 | not applicable | For the platform. |
| PLT-5 | not applicable | For the platform. |
| PLT-6 | not applicable | For the platform. |
| PLT-7 | not applicable | For the platform. |
| PLT-8 | not applicable | For the platform. |
| PLT-9 | not applicable | For the platform. |
| PLT-10 | not applicable | For the platform. |
| PLT-11 | not applicable | For the platform. |
