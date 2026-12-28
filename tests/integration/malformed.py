#!/usr/bin/env python3
"""Malformed requests must get an answer or a closed connection and never end the process.

    malformed.py <port> [path ...]     path: more API paths, {} is replaced by a broken value
"""
import socket, sys

port = int(sys.argv[1])
paths = ["/", "/livez", "/readyz", "/metrics", "/widgets", "/widget/{}", "/api/v1/{}"] + sys.argv[2:]
bad = ["%zz", "%", "%4", "%00", "-1", "99999999999999999999999", "abc", "..%2f..%2fetc%2fpasswd", "a" * 9000]

def req(line, headers=(), body=b""):
    return (line + "\r\nHost: 127.0.0.1\r\n" + "".join(h + "\r\n" for h in headers) + "\r\n").encode("latin1") + body

cases = []
for value in ["abc", "", "-1", "99999999999999999999999", "18446744073709551615", "4294967296", "1e9", " 5 x"]:
    for method in ("GET", "POST", "PUT", "PATCH"):
        cases.append((f"{method} Content-Length {value!r}", req(f"{method} /api/v1/config HTTP/1.1", [f"Content-Length: {value}", "Content-Type: application/json"], b"{}")))
for path in paths:
    for b in bad:
        p = path.replace("{}", b) if "{}" in path else f"{path}?x={b}&since={b}&n={b}&ch={b}&lines={b}"
        cases.append((f"GET {p[:60]}", req(f"GET {p} HTTP/1.1")))
for body in [b"", b"{", b"[]", b"null", b"1", b'"x"', b'{"a":' * 3000, b"\xff\xfe"]:
    for method in ("POST", "PUT", "PATCH"):
        for path in paths:
            p = path.replace("{}", "1")
            cases.append((f"{method} {p} body {body[:12]!r}", req(f"{method} {p} HTTP/1.1", [f"Content-Length: {len(body)}", "Content-Type: application/json"], body)))
cases += [("empty", b"\r\n\r\n"), ("no version", b"GET /\r\n\r\n"), ("binary", bytes(range(256)) + b"\r\n\r\n"),
          ("chunked bad", req("POST /api/v1/config HTTP/1.1", ["Transfer-Encoding: chunked"], b"zz\r\nabc\r\n0\r\n\r\n")),
          ("range", req("GET / HTTP/1.1", ["Range: bytes=abc-99999999999999999999999"])),
          ("ws no key", req("GET /ws HTTP/1.1", ["Upgrade: websocket", "Connection: Upgrade"])),
          ("ws short key", req("GET /ws HTTP/1.1", ["Upgrade: websocket", "Connection: Upgrade", "Sec-WebSocket-Version: x", "Sec-WebSocket-Key: !"])),
          ("header 70k", req("GET / HTTP/1.1", ["X: " + "a" * 70000]))]

def alive():
    try:
        with socket.create_connection(("127.0.0.1", port), 3) as s:
            s.settimeout(5)
            s.sendall(req("GET /livez HTTP/1.1", ["Connection: close"]))
            return s.recv(64).startswith(b"HTTP/1.1 200")
    except OSError:
        return False

if not alive():
    sys.exit("server not alive before the test")
for name, raw in cases:
    try:
        with socket.create_connection(("127.0.0.1", port), 3) as s:
            s.settimeout(0.3)
            s.sendall(raw)
            try: s.recv(256)
            except OSError: pass
    except OSError:
        pass
    if not alive():
        sys.exit(f"FAIL: process gone or stuck after: {name}")
print(f"ok: {len(cases)} malformed requests, process alive")
