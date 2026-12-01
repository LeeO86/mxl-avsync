# mxl-avsync 2.2.1

A fix for the container's web and NMOS servers. The phone apps are unchanged
(Mobile 2.2.0). Ports, environment, NMOS resources, metrics and dependency
pins are unchanged from 2.2.0.

## A silent or slow client no longer freezes the servers

- **Why.** The web and NMOS servers served one connection at a time, with no
  timeouts. One connection that sent nothing (a browser opening a connection in
  advance, a dropped network link, a port scan) stopped every request, `/livez`
  included, until it closed. The liveness probe then restarted the pod. A client
  that read a big reply slowly blocked the servers too.
- **What changed.** Each connection is served on its own thread (up to 32 at
  once; more get 503). A request must arrive within 3 s and a reply must be
  taken within 2 s. Request handlers still run one at a time, as before.
  Replies are sent completely (before, one `send()` could send only part of a
  large reply), and a WebSocket message over 64 KB is framed correctly.
- New test `tests/integration/slow_client.py`.

## What changes for the platform

- In-place upgrade; no settings change. No event, metric or field is new,
  renamed or removed.
