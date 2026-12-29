#!/usr/bin/env python3
"""Start, readiness, NMOS state, own domain, exit codes and a clean end, against a small registry stand-in.

    contract.py        environment: BIN (default build/mxl-avsync)

The files stay in /dev/shm (the path is printed); every run uses a new directory.
"""
import atexit, json, os, signal, socket, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
BIN = os.environ.get("BIN", f"{ROOT}/build/mxl-avsync")
WEB, NMOS, REG = 18900, 18902, 18910  # the Query API is REG + 1
API = f"http://127.0.0.1:{WEB}"
CONNECTION = f"http://127.0.0.1:{NMOS}/x-nmos/connection/v1.2/single"
NODE = f"http://127.0.0.1:{NMOS}/x-nmos/node/v1.3"
WORK = tempfile.mkdtemp(prefix="avs-contract-", dir="/dev/shm")
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
failed = []


def http(url, body=None, method=None):
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    try:
        with opener.open(request, timeout=5) as reply:
            return reply.status, json.loads(reply.read() or b"null")
    except urllib.error.HTTPError as ex:
        return ex.code, json.loads(ex.read() or b"null")


def wait_for(what, check, seconds=20):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            value = check()
            if value:
                return value
        except OSError:
            pass
        time.sleep(0.05)
    raise SystemExit(f"FAIL timeout: {what}")


def check(what, ok, detail=""):
    print(f"  {'ok  ' if ok else 'FAIL'} {what} {'' if ok else detail}", flush=True)
    if not ok:
        failed.append(what)


class Registry:
    """Registration and Query API on two ports. It starts empty, like a restarted registry."""

    def __init__(self):
        self.store, self.deleted = {}, []
        registry = self

        class Handler(BaseHTTPRequestHandler):
            def answer(self, code, body=None):
                data = b"" if body is None else json.dumps(body).encode()
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                kind, _, name = self.path.split("/v1.3/")[1].partition("/")
                found = registry.store.get((kind, name))
                self.answer(200, found) if found else self.answer(404, {"code": 404, "error": "", "debug": None})

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                if "/health/nodes/" in self.path:
                    known = ("nodes", self.path.rsplit("/", 1)[1]) in registry.store
                    return self.answer(200, {"health": str(int(time.time()))}) if known else self.answer(404, {"code": 404, "error": "", "debug": None})
                resource = json.loads(body)
                key = (resource["type"] + "s", resource["data"]["id"])
                new = key not in registry.store
                registry.store[key] = resource["data"]
                self.answer(201 if new else 200, resource["data"])

            def do_DELETE(self):
                kind, name = self.path.split("/resource/")[1].split("/")
                registry.deleted.append(kind)
                registry.store.pop((kind, name), None)
                self.answer(204)

            def log_message(self, *args):
                pass

        self.servers = [ThreadingHTTPServer(("127.0.0.1", port), Handler) for port in (REG, REG + 1)]
        for server in self.servers:
            server.daemon_threads = True
            threading.Thread(target=server.serve_forever, daemon=True).start()

    def close(self):
        for server in self.servers:
            server.shutdown()
            server.server_close()

    def nodes(self):
        return [data for (kind, _), data in self.store.items() if kind == "nodes"]


def environment(role, **extra):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("AVSYNC_", "NMOS_", "MXL_", "WEB_"))}
    env.update(AVSYNC_ROLE=role, NMOS_SEED=f"contract-{role}", NMOS_LABEL="Contract", NMOS_PORT=str(NMOS), WEB_PORT=str(WEB),
               NMOS_HOST_ADDRESS="127.0.0.1", NMOS_REGISTRY_ADDRESS="127.0.0.1", NMOS_REGISTRY_PORT=str(REG),
               AVSYNC_VIDEO_FORMAT="720p50", AVSYNC_STATE_DIR=f"{WORK}/state", MXL_DOMAIN_SCAN_PATH=f"{WORK}/mxl",
               MXL_OUTPUT_DOMAIN_DIR=f"{WORK}/mxl/{role}", MXL_CLEANUP_ON_EXIT="true")
    env.update(extra)
    return {key: value for key, value in env.items() if value is not None}  # None: not set


def start(role, **extra):
    log = open(f"{WORK}/log-{role}.txt", "a")
    process = subprocess.Popen([BIN, "serve"], env=environment(role, **extra), stdout=log, stderr=log)
    atexit.register(process.kill)  # a test that ends early leaves nothing running
    wait_for(f"{role} answers", lambda: process.poll() is not None or http(f"{API}/livez"))
    return process


def stop(process):
    begin = time.monotonic()
    process.send_signal(signal.SIGTERM)
    code = process.wait(timeout=60)
    return code, time.monotonic() - begin


def ends_with(**extra):
    done = subprocess.run([BIN, "serve"], env=environment(extra.pop("role", "generator"), **extra), capture_output=True, text=True, timeout=60)
    return done.returncode, done.stderr


def role(name, senders, receivers):
    print(name)
    tags = {"urn:x-example:group/v1.0": ["one", "two"]}
    ready = lambda: http(f"{API}/readyz")
    process = start(name, NMOS_TAGS=json.dumps(tags))
    wait_for("only the registry is missing", lambda: "registered" in ready()[1].get("reason", ""))
    code, body = ready()
    check("readyz 503 with a reason without a registry", code == 503 and not body["ready"], (code, body))
    registry = Registry()
    wait_for("ready", lambda: ready()[0] == 200, 60)
    node = registry.nodes()[0]
    device = next(data for (kind, _), data in registry.store.items() if kind == "devices")
    check("NMOS_TAGS on the node and the device", all(item["tags"].get(k) == v for item in (node, device) for k, v in tags.items()), (node["tags"], device["tags"]))
    check("the tag of the function stays", "urn:x-mxl:tag:test-signal/v1.0" in device["tags"], device["tags"])
    check("the label and the control of the Connection API", node["label"] == "Contract"
          and any(c["type"].startswith("urn:x-nmos:control:sr-ctrl/v1.2") for c in device["controls"]), device["controls"])

    for sender in http(f"{NODE}/senders")[1]:
        url = f"{CONNECTION}/senders/{sender['id']}"
        before = http(f"{url}/active")[1]["transport_params"]
        code, _ = http(f"{url}/staged", {"master_enable": True, "transport_params": [{"mxl_domain_id": "auto", "mxl_flow_id": "auto"}],
                                         "activation": {"mode": "activate_immediate"}}, "PATCH")
        after = http(f"{url}/active")[1]["transport_params"]
        check(f"{sender['label']}: auto gives the real domain and flow", code == 200 and after == before and before[0]["mxl_flow_id"] == sender["flow_id"], (code, before, after))
    check("number of senders and receivers", len(http(f"{NODE}/senders")[1]) == senders and len(http(f"{NODE}/receivers")[1]) == receivers)
    for receiver in http(f"{NODE}/receivers")[1]:
        url = f"{CONNECTION}/receivers/{receiver['id']}"
        ids = {"mxl_domain_id": "22222222-2222-4222-8222-222222222222", "mxl_flow_id": "33333333-3333-4333-8333-333333333333"}
        code, _ = http(f"{url}/staged", {"master_enable": True, "transport_params": [ids], "activation": {"mode": "activate_immediate"}}, "PATCH")
        active = http(f"{url}/active")[1]
        node_view = http(f"{NODE}/receivers/{receiver['id']}")[1]["subscription"]
        check(f"{receiver['label']}: IS-04 and IS-05 agree without a sender_id", code == 200 and active["master_enable"] and node_view["active"]
              and node_view["sender_id"] == active["sender_id"], (code, active, node_view))
        http(f"{url}/staged", {"master_enable": False, "activation": {"mode": "activate_immediate"}}, "PATCH")
        node_view = http(f"{NODE}/receivers/{receiver['id']}")[1]["subscription"]
        check(f"{receiver['label']}: off", not node_view["active"], node_view)

    with opener.open(f"{API}/metrics", timeout=5) as reply:
        lines = reply.read().decode().splitlines()
    typed = {line.split()[2] for line in lines if line.startswith("# TYPE")}
    names = {line.split("{")[0].split()[0] for line in lines if line and not line.startswith("#")}
    missing = [n for n in names if n not in typed and n.rsplit("_", 1)[0] not in typed]
    check("every metric has a TYPE line", not missing, missing)
    widgets = http(f"{API}/widgets")[1]
    check("widgets", all(w["title"] and w["version"] and w["min_size"]["w"] and w["params"]["type"] == "object" for w in widgets), widgets)

    registry.close()
    wait_for("the lost registry is visible", lambda: not ready()[1]["nmos_registered"])
    check("readyz stays 200 without the registry", ready()[0] == 200, ready())
    registry = Registry()
    wait_for("the node is back in an empty registry", lambda: ready()[1]["nmos_registered"], 60)
    check("the node came back, with all its senders and receivers", len([1 for kind, _ in registry.store if kind in ("senders", "receivers")]) == senders + receivers, list(registry.store))
    ids = sorted(name for _, name in registry.store)

    process.kill()
    process.wait()
    registry.store.clear()
    process = start(name)  # the domain of the killed process is still there
    wait_for("ready again", lambda: ready()[0] == 200, 60)
    wait_for("same ids", lambda: sorted(name for _, name in registry.store) == ids)
    code, seconds = stop(process)
    check("SIGTERM: 143, node deleted, own domain removed", code == 143 and "nodes" in registry.deleted and not registry.nodes()
          and not os.path.exists(f"{WORK}/mxl/{name}"), (code, registry.deleted))
    print(f"       {seconds:.1f} s")
    registry.close()


def main():
    os.makedirs(f"{WORK}/mxl")
    print(f"files: {WORK}")
    role("generator", 2, 0)
    role("analyzer", 1, 2)

    print("own domain")
    offline = {"NMOS_ENABLE": "false"}
    foreign = f"{WORK}/mxl/foreign"
    os.makedirs(foreign)
    with open(f"{foreign}/domain_def.json", "w") as file:
        file.write('{"id":"44444444-4444-4444-8444-444444444444"}')
    process = start("generator", MXL_OUTPUT_DOMAIN_DIR=foreign, **offline)
    wait_for("refused", lambda: http(f"{API}/livez")[0] == 503)
    code, _ = stop(process)
    check("a domain with another id is neither written nor removed", code == 143 and os.listdir(foreign) == ["domain_def.json"], os.listdir(foreign))
    code, text = ends_with(MXL_OUTPUT_DOMAIN_DIR=foreign, MXL_OUTPUT_DOMAIN_ID="55555555-5555-4555-8555-555555555555", **offline)
    check("with MXL_OUTPUT_DOMAIN_ID, another id: 78, both ids in the text, nothing written", code == 78 and "44444444-" in text and "55555555-" in text
          and os.listdir(foreign) == ["domain_def.json"], (code, text[-300:], os.listdir(foreign)))
    capitals = f"{WORK}/mxl/capitals"
    os.makedirs(capitals)
    with open(f"{capitals}/domain_def.json", "w") as file:
        file.write('{"id":"ABCDEFAB-4444-4444-8444-444444444444"}')
    process = start("generator", MXL_OUTPUT_DOMAIN_DIR=capitals, MXL_OUTPUT_DOMAIN_ID="abcdefab-4444-4444-8444-444444444444", **offline)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200, 5)
    code, _ = stop(process)
    check("the same id in capitals is the same domain", code == 143, code)
    root = f"{WORK}/root"
    os.makedirs(f"{root}/other")
    with open(f"{root}/other/domain_def.json", "w") as file:
        file.write('{"id":"44444444-4444-4444-8444-444444444444"}')
    process = start("generator", MXL_OUTPUT_DOMAIN_DIR=root, **offline)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    code, _ = stop(process)
    check("a directory with another domain below is not removed", code == 143 and os.path.exists(f"{root}/other/domain_def.json"))

    for name, flows in (("generator", ("video_flow", "audio_flow")), ("analyzer", ("result_flow",))):
        locked = f"{WORK}/mxl/locked-{name}"
        os.makedirs(locked)
        os.chmod(locked, 0o555)
        process = start(name, MXL_OUTPUT_DOMAIN_DIR=locked, **offline)
        stack = lambda: sum(int(line.split()[1]) for line in open(f"/proc/{process.pid}/status") if line.startswith("VmData"))
        time.sleep(3)
        lines, size = len(open(f"{WORK}/log-{name}.txt").readlines()), stack()
        time.sleep(6)
        status = http(f"{API}/api/v1/status")[1]
        waiting = name == "analyzer" or (status["input_state"] == "waiting" and "no write access" in status["detail"])
        check(f"{name}, output directory without write access: alive, not ready, with the reason", waiting and http(f"{API}/livez")[0] == 200
              and http(f"{API}/readyz")[0] == 503, status)
        check("  no log line per try, no growing memory", len(open(f"{WORK}/log-{name}.txt").readlines()) == lines and stack() - size < 1024, stack() - size)
        os.chmod(locked, 0o755)
        wait_for("access given back", lambda: http(f"{API}/readyz")[0] == 200, 5)
        status = http(f"{API}/api/v1/status")[1]
        check("  the flows appear when the access is given back", all(status[flow] for flow in flows), status)
        code, _ = stop(process)
        check("  clean end", code == 143 and not os.path.exists(locked), code)

    print("two instances with the same settings")
    shared = f"{WORK}/mxl/shared"
    files = lambda: sorted((name, os.stat(f"{shared}/{name}").st_ino) for name in os.listdir(shared) if name[0] != ".") if os.path.exists(shared) else []
    first = start("generator", MXL_OUTPUT_DOMAIN_DIR=shared, **offline)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    before = files()
    second = subprocess.Popen([BIN, "serve"], env=environment("generator", MXL_OUTPUT_DOMAIN_DIR=shared, WEB_PORT="18920", **offline),
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for("the second one writes", lambda: http("http://127.0.0.1:18920/readyz")[0] == 200)
    code, _ = stop(second)
    check("the second one stops: the domain of the first one stays", code == 143 and files() == before, (code, files()))
    code, _ = ends_with(MXL_OUTPUT_DOMAIN_DIR=shared, **offline)
    check("the second one cannot start: the domain of the first one stays", code == 75 and files() == before, (code, files()))

    print("32 clients that send a body slowly")
    slow = [socket.create_connection(("127.0.0.1", WEB)) for _ in range(32)]
    for client in slow:
        client.sendall(b"PUT /api/v1/config HTTP/1.1\r\nHost: x\r\nContent-Length: 1000\r\n\r\n{")
    begin, answered = time.monotonic(), None
    while time.monotonic() - begin < 20 and answered is None:
        for client in slow:
            try:
                client.sendall(b" ")
            except OSError:
                pass
        time.sleep(1)
        try:
            answered = time.monotonic() - begin if http(f"{API}/livez")[0] == 200 else None
        except (OSError, ValueError):
            pass
    check(f"livez answers after {answered or 0:.0f} s", answered is not None and answered < 13)
    code, seconds = stop(first)
    check(f"SIGTERM with slow clients ends in {seconds:.1f} s, own domain removed", code == 143 and seconds < 5 and not os.path.exists(shared), code)

    print("exit codes")
    for name, extra in {"NMOS_TAGS": {"NMOS_TAGS": '{"a":"b"}'}, "AVSYNC_EVENT_RATE": {"AVSYNC_EVENT_RATE": "4"},
                        "NMOS_PORT": {"NMOS_PORT": str(WEB)}, "WEB_PORT": {"WEB_PORT": "80x"}, "AVSYNC_ROLE": {"role": "none"},
                        "NMOS_ENABLE": {"NMOS_ENABLE": "ture"}, "MXL_CLEANUP_ON_EXIT": {"MXL_CLEANUP_ON_EXIT": "true "},
                        "LOG_LEVEL": {"LOG_LEVEL": "verbose"}, "STATE_DIR": {"STATE_DIR": f"{WORK}/other-state"}}.items():
        code, text = ends_with(**extra)
        check(f"wrong {name}: 78 and the name", code == 78 and name in text, (code, text[-300:]))
    process = start("generator", NMOS_ENABLE="No", LOG_LEVEL="", AVSYNC_EVENT_RATE="", MXL_OUTPUT_DOMAIN_ID="", AVSYNC_STATE_DIR="", STATE_DIR=f"{WORK}/state")
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    check("empty means not set, STATE_DIR is the second name", stop(process)[0] == 143)
    for name in ("WEB_PORT", "NMOS_PORT"):
        with socket.create_server(("0.0.0.0", 18920)):
            code, text = ends_with(**{name: "18920"})
        check(f"{name} in use: 75", code == 75, (code, text[-300:]))
    with socket.create_server(("0.0.0.0", 18920)), socket.create_server(("0.0.0.0", 18921)):
        code, text = ends_with(NMOS_PORT="18920")
    check("both NMOS ports in use: 75", code == 75, (code, text[-300:]))

    print("registry that takes connections and never answers")
    with socket.create_server(("127.0.0.1", REG), backlog=64), socket.create_server(("127.0.0.1", REG + 1), backlog=64):
        process = start("generator")
        time.sleep(3)
        code, seconds = stop(process)
    check(f"SIGTERM ends in {seconds:.1f} s", code == 143 and seconds < 10, code)

    print("contract " + ("FAIL: " + ", ".join(failed) if failed else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
