# mxl-avsync 2.3.0

The container handles wrong input, replaced flows and overlapping instances
better, and readiness no longer depends on the NMOS registry. The phone apps
are unchanged (Mobile 2.2.0), and so is the test signal (AVS4). Full list in
[CHANGELOG](../CHANGELOG.md).

## Please check before the update

- **`/readyz` stays 200 when the NMOS registry is lost later.** It is 503 until
  the node was registered once since the start; a 503 has a `reason`. For an
  alert use the metric `mxl_avsync_nmos_registry_up`. The analyzer is ready only
  when its result flow exists.
- **Wrong settings are refused more strictly** (exit code 78): a number with
  other text behind it (`80x`), a negative `AVSYNC_AUDIO_CHANNEL`, a wrong
  `NMOS_TAGS`. The message names the setting.
- **`NMOS_PORT` and `NMOS_PORT` + 1 must both be free**, else exit code 75.
- **`MXL_CLEANUP_ON_EXIT` always removes the own domain**, also one that existed
  before the start. A directory with another domain below it, or with a flow
  that another process writes, stays.
- `AVSYNC_AUDIO_CHANNELS`, `AVSYNC_VIDEO_FORMAT` and `AVSYNC_RESULT_*` need a
  restart (`restart_required`).
- `GET /widgets`: `params` is now a JSON Schema.
- With `AVSYNC_TEST_ID` unset, the default test ID changes, as with every
  version. Update generator and analyzer together.

## Fixed

- The analyzer moves to the running copy when a flow exists twice (an original
  and a mirror) and the one in use stops.
- A restarted flow is searched after 1 s without new data, whatever
  `AVSYNC_HOLD_MS` says.
- Malformed requests are refused with 400. Unreadable or invalid flows of other
  writers are left out.
- Idle connections no longer take `/livez` and the web UI away.
- Output flows that cannot be made at the start are tried again once per second.
- An old and a new instance with the same settings may overlap for a moment.
- The process no longer waits up to 30 s at the end for a registry that does not
  answer.
- `NMOS_TAGS` works, and a sender with `auto` shows its real flow.

No metric is renamed or removed. Ports are unchanged.
