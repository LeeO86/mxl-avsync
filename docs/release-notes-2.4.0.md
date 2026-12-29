# mxl-avsync 2.4.0

A controller can switch the senders off and on, the analyzer keeps its
connections over a restart, and wrong settings are refused more strictly. The
phone apps are unchanged (Mobile 2.2.0), and so are the test signal (AVS4) and
the measuring method. Full list in [CHANGELOG](../CHANGELOG.md).

## Please check before the update

- **`master_enable: false` on a sender now stops it** and removes its flow;
  `true` makes it again with the same id. Before, the function went on writing.
  A sender that is off stays off after a restart (`senders.json` in the state
  directory).
- **The analyzer takes its connections up again after a restart**
  (`routes.json`). A receiver that was off stays off.
- **Without `NMOS_HOST_ADDRESS` the node announces all IPv4 addresses of the
  host**, not `127.0.0.1`, as an empty value did before. The log names them.
- **Exit code 78 where the function started before:** a true/false setting with
  any other text (`ture`, `2`, `"true "`), an unknown `LOG_LEVEL`, an
  `MXL_OUTPUT_DOMAIN_ID` that is not the id in the output directory, and
  `AVSYNC_STATE_DIR` and `STATE_DIR` with different values.
- **Other meaning than before:** `True`, `on` and `Yes` count as true.
  `STATE_DIR` works as a second name of `AVSYNC_STATE_DIR`. An empty value
  means "not set", so `NMOS_ENABLE=""` is now true, the default.
- **There are no moving image tags `2.x` and `2` any more.** Use the full
  version.
- With `AVSYNC_TEST_ID` unset, the default test ID changes, as with every
  version. Update generator and analyzer together.

## Going back

2.3.0 does not know `senders.json` and `routes.json`: every sender is on air
and the analyzer is not connected. The next update reads the old files again.
Delete them before it if that is not wanted.

## What changes for the platform

- Keep `/config` on a persistent volume, else the state of the senders and the
  connections are lost with the pod.
- `/livez` is 503 when a media thread has not moved for 10 s; `reason` names it.
- `/readyz` is 200 with senders that are off.
- New metrics: `mxl_avsync_sender_enabled{sender}` and
  `mxl_avsync_input_missing_samples_total{input}`. No metric is renamed or
  removed. Ports are unchanged.
- The image has `THIRD_PARTY_LICENSES.md` and the licence texts under
  `/usr/share/doc/mxl-avsync/`. Its licence label is
  `MIT AND GPL-2.0-or-later`, because of FFmpeg from Ubuntu; the source code
  stays MIT.
