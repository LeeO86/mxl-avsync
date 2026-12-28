#!/usr/bin/env python3
"""The analyzer goes on by itself when the flows it reads stop, vanish or are replaced under the same id.

    reopen.py [--hold ms] [--legacy] [case ...]        environment: BIN (default build/mxl-avsync)

Every replacement generator has another AV offset. Only an event with the new offset counts, so the new
picture and the new sound were both read. The time is from the moment the new flows are in place to the
content time of that event; there are two events per second. The limit is 3 s.
The files stay in /dev/shm (the path is printed); every run uses a new directory.
"""
import argparse, json, os, signal, subprocess, sys, tempfile, time, urllib.error, urllib.request

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
BIN = os.environ.get("BIN", f"{ROOT}/build/mxl-avsync")
LIMIT = 3.0
WEB, NMOS = 18880, 18890  # analyzer; the generators follow
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
DOMAIN_ID = "11111111-1111-4111-8111-111111111111"


def http(url, body=None, method=None):
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    try:
        with opener.open(request, timeout=5) as reply:
            return json.load(reply)
    except urllib.error.HTTPError as ex:
        raise AssertionError(f"{method or 'GET'} {url}: {ex.code} {ex.read()[:300]}") from ex


def tai_ms():
    return time.clock_gettime(time.CLOCK_TAI) * 1000


def wait_for(what, check, seconds=15):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            value = check()
            if value:
                return value
        except OSError:
            pass
        time.sleep(0.02)
    raise AssertionError(f"timeout: {what}")


class Generator:
    count = 0

    def __init__(self, bench, directory, offset, fmt="720p50", domain_id=DOMAIN_ID, seed="reopen"):
        Generator.count += 1
        self.dir, self.offset, self.fmt, self.port = directory, offset, fmt, WEB + 100 + Generator.count
        os.makedirs(os.path.dirname(directory), exist_ok=True)
        before = {f: self.inode(f) for f in self.flows()}
        env = clean_env()
        env.update(AVSYNC_ROLE="generator", AVSYNC_VIDEO_FORMAT=fmt, AVSYNC_AV_OFFSET_MS=str(offset), AVSYNC_TEST_ID="reopen",
                   AVSYNC_SOURCE=f"offset {offset}", NMOS_ENABLE="false",
                   NMOS_SEED=seed, AVSYNC_STATE_DIR=f"{bench.work}/state", MXL_DOMAIN_SCAN_PATH=os.path.dirname(directory),
                   MXL_OUTPUT_DOMAIN_DIR=directory, MXL_OUTPUT_DOMAIN_ID=domain_id, WEB_PORT=str(self.port), **bench.legacy)
        self.log = open(f"{bench.work}/gen{Generator.count}.log", "w")
        self.process = subprocess.Popen([BIN, "serve"], env=env, stdout=self.log, stderr=self.log)
        bench.children.append(self.process)
        status = wait_for("generator flows", lambda: (s := self.status())["video_flow"] and s["audio_flow"] and s)
        self.video, self.audio = status["video_flow"], status["audio_flow"]
        wait_for("new files", lambda: all(self.inode(f) and self.inode(f) != before.get(f) for f in (self.video, self.audio)))

    def flows(self):
        if not os.path.isdir(self.dir):
            return []
        return [name[:-9] for name in os.listdir(self.dir) if name.endswith(".mxl-flow")]

    def inode(self, flow):
        try:
            return os.stat(f"{self.dir}/{flow}.mxl-flow/data").st_ino
        except OSError:
            return None

    def status(self):
        return http(f"http://127.0.0.1:{self.port}/api/v1/status")

    def stop(self, sig=signal.SIGTERM):
        self.process.send_signal(sig)
        self.process.wait(20)


def clean_env():
    return {k: v for k, v in os.environ.items() if not k.startswith(("AVSYNC_", "NMOS_", "MXL_DOMAIN", "MXL_OUTPUT", "WEB_"))}


class Bench:
    def __init__(self, name, hold, legacy=False):
        self.hold = hold
        self.legacy = {"AVSYNC_AUDIO_TIMECODE": "legacy"} if legacy else {}
        self.work = tempfile.mkdtemp(prefix=f"avs-reopen-{name}-", dir="/dev/shm")
        self.scan, self.stage = f"{self.work}/mxl", f"{self.work}/stage"
        os.makedirs(self.scan)
        os.makedirs(self.stage)
        self.children = []
        env = clean_env()
        env.update(AVSYNC_ROLE="analyzer", NMOS_SEED="reopen-ana", NMOS_PORT=str(NMOS), WEB_PORT=str(WEB), NMOS_HOST_ADDRESS="127.0.0.1",
                   AVSYNC_STATE_DIR=f"{self.work}/state-ana", MXL_DOMAIN_SCAN_PATH=self.scan, MXL_OUTPUT_DOMAIN_DIR=f"{self.scan}/own",
                   AVSYNC_HOLD_MS=str(hold), **self.legacy)
        self.log = open(f"{self.work}/ana.log", "w")
        self.analyzer = subprocess.Popen([BIN, "serve"], env=env, stdout=self.log, stderr=self.log)
        self.children.append(self.analyzer)
        self.api = f"http://127.0.0.1:{WEB}/api/v1"
        self.connection = f"http://127.0.0.1:{NMOS}/x-nmos/connection/v1.2/single/receivers/"
        wait_for("analyzer", lambda: http(f"{self.api}/status"))
        self.receivers = {}
        for r in http(f"http://127.0.0.1:{NMOS}/x-nmos/node/v1.3/receivers"):
            self.receivers["video" if r["format"].endswith("video") else "audio"] = r["id"]

    def patch(self, body):
        for kind in ("video", "audio"):
            one = dict(body)
            if "flows" in one:
                one["transport_params"] = [{"mxl_domain_id": one.pop("domain"), "mxl_flow_id": one.pop("flows")[kind]}]
            one["activation"] = {"mode": "activate_immediate"}
            http(self.connection + self.receivers[kind] + "/staged", one, "PATCH")

    def route(self, gen, domain_id=DOMAIN_ID):
        self.patch({"master_enable": True, "domain": domain_id, "flows": {"video": gen.video, "audio": gen.audio}})

    def status(self):
        return http(f"{self.api}/status")

    def resyncs(self):
        with opener.open(f"http://127.0.0.1:{WEB}/metrics", timeout=5) as reply:
            text = reply.read().decode()
        return float(text.split('mxl_avsync_input_resyncs_total{essence="video"} ')[1].split("\n")[0])

    def back(self, offset, since, seconds=12):
        """Seconds from `since` (TAI ms) to the first event with this offset, or None."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            assert self.analyzer.poll() is None, "the analyzer process is gone"
            hits = [e["video_event_time"] / 1e6 for e in http(f"{self.api}/events?limit=60")["events"]
                    if e.get("av_offset_ms") is not None and e["grade"] != "invalid"
                    and abs(e["av_offset_ms"] - offset) < 3 and e["video_event_time"] / 1e6 >= since]
            if hits:
                return (min(hits) - since) / 1000
            time.sleep(0.1)
        return None

    def close(self):
        for child in self.children:
            if child.poll() is None:
                child.send_signal(signal.SIGCONT)
                child.terminate()
        codes = [child.wait(30) for child in self.children]
        assert codes[0] == 143, f"analyzer exit code {codes[0]}"


def swap(live_dir, new_dir, flows, names=None):
    """Put the flow directories of a running writer in place of the old ones, as a mirror does."""
    for flow in flows:
        target = f"{live_dir}/{(names or {}).get(flow, flow)}.mxl-flow"
        os.rename(target, f"{target}.old{time.monotonic_ns()}")
        os.rename(f"{new_dir}/{flow}.mxl-flow", target)


def start(b, name="cam", offset=0, **kw):
    gen = Generator(b, f"{b.scan}/{name}", offset, **kw)
    b.route(gen, kw.get("domain_id", DOMAIN_ID))
    assert b.back(offset, 0) is not None, "no measurement before the case"
    return gen


def staged(b, offset=60, **kw):
    gen = Generator(b, f"{b.stage}/new", offset, **kw)
    time.sleep(0.5)
    return gen


def pause(b):
    gen = start(b)
    gen.process.send_signal(signal.SIGSTOP)
    time.sleep(5)
    gen.process.send_signal(signal.SIGCONT)
    return 0, tai_ms()


def stopped(b, seconds=5):
    start(b).stop()
    time.sleep(seconds)
    Generator(b, f"{b.scan}/cam", 60)
    return 60, tai_ms()


def away_9s(b):
    return stopped(b, 9)


def replaced(b, kinds=("video", "audio")):
    gen = start(b)
    staged(b)
    swap(gen.dir, f"{b.stage}/new", [getattr(gen, k) for k in kinds])
    return 60, tai_ms()


def replaced_video(b):
    # The offset is in the sound, so it stays 0; the QR in the picture names the new generator.
    _, since = replaced(b, ("video",))
    if b.legacy:
        return 0, since  # the legacy QR has no name
    wait_for("the new picture", lambda: (b.status()["signal"] or {}).get("name") == "offset 60", LIMIT)
    return 0, since


def replaced_audio(b):
    return replaced(b, ("audio",))


def killed(b):
    start(b).stop(signal.SIGKILL)
    time.sleep(5)
    Generator(b, f"{b.scan}/cam", 60)
    return 60, tai_ms()


def killed_at_once(b):
    start(b).stop(signal.SIGKILL)
    Generator(b, f"{b.scan}/cam", 60)
    return 60, tai_ms()


def domain_gone(b, seconds=5):
    gen = start(b)
    staged(b)
    os.rename(gen.dir, f"{b.stage}/old")
    time.sleep(seconds)
    os.rename(f"{b.stage}/new", gen.dir)
    return 60, tai_ms()


def domain_gone_9s(b):
    return domain_gone(b, 9)


def last_invalid(b):
    gen = start(b)
    staged(b)
    http(f"http://127.0.0.1:{gen.port}/api/v1/generator/stop", {}, "POST")  # writes invalid grains
    time.sleep(0.3)
    gen.process.send_signal(signal.SIGSTOP)
    time.sleep(0.2)
    swap(gen.dir, f"{b.stage}/new", [gen.video, gen.audio])
    return 60, tai_ms()


def other_format(b, fmt):
    gen = start(b)
    new = staged(b, fmt=fmt)
    path = f"{b.stage}/new/{new.video}.mxl-flow/flow_def.json"
    text = open(path).read().replace(new.video, gen.video)
    with open(path, "w") as out:
        out.write(text)
    swap(gen.dir, f"{b.stage}/new", [new.video, new.audio], {new.video: gen.video})
    return 60, tai_ms()


def lower_rate(b):
    return other_format(b, "1080p25")


def other_raster(b):
    return other_format(b, "1080p50")


def interlaced(b):
    return other_format(b, "1080i25")


def prefix(b):
    start(b, "cam10")
    other = "22222222-2222-4222-8222-222222222222"
    gen = Generator(b, f"{b.scan}/cam1", 60, domain_id=other)
    b.route(gen, other)
    return 60, tai_ms()


def same_activation(b):
    result = replaced(b)
    b.patch({"master_enable": True})
    return result


def off_on(b):
    start(b)
    b.patch({"master_enable": False})
    wait_for("not_routed", lambda: b.status()["input_state"] == "not_routed")
    b.patch({"master_enable": True})
    return 0, tai_ms()


# The same domain id twice (a mirror carries the id of its origin): one dies, its files stay, the other goes on.
def origin_to_mirror(b):
    start(b).stop(signal.SIGKILL)
    Generator(b, f"{b.stage}/new", 60)
    os.rename(f"{b.stage}/new", f"{b.scan}/mirror-cam")
    return 60, tai_ms()


def mirror_to_origin(b):
    # A generator does not write a mirror domain: write elsewhere and move the directory.
    gen = Generator(b, f"{b.stage}/new", 0)
    os.rename(gen.dir, f"{b.scan}/mirror-cam")
    b.route(gen)
    assert b.back(0, 0) is not None, "no measurement before the case"
    gen.stop(signal.SIGKILL)
    Generator(b, f"{b.scan}/cam", 60)
    return 60, tai_ms()


def there_and_back(b):
    first = start(b, "cam-a")
    first.stop(signal.SIGKILL)
    second = Generator(b, f"{b.scan}/cam-b", 60)
    assert b.back(60, tai_ms()) is not None, "the first move failed"
    second.stop(signal.SIGKILL)
    Generator(b, f"{b.scan}/cam-a", 90)
    return 90, tai_ms()


def both_dead(b):
    """Two dead copies: no swapping between them, and the live one is taken when it comes."""
    first = start(b, "cam-a")
    first.stop(signal.SIGKILL)
    Generator(b, f"{b.scan}/cam-b", 60).stop(signal.SIGKILL)
    time.sleep(3)
    before = b.resyncs()
    time.sleep(5)
    state = "no_signal" if b.hold < 8000 else "running"
    assert b.resyncs() - before <= 1 and b.status()["input_state"] == state, (b.resyncs() - before, b.status()["input_state"])
    Generator(b, f"{b.scan}/cam-b", 60)
    return 60, tai_ms()


def audio_moved(b):
    """The same domain id twice: the first one gets a new picture but its sound is dead, the second one has live sound."""
    gen = start(b, "cam-a")
    Generator(b, f"{b.scan}/cam-b", 60)
    staged(b)
    gen.process.send_signal(signal.SIGSTOP)
    swap(gen.dir, f"{b.stage}/new", [gen.video])
    return 60, tai_ms()


def copied(b):
    """Files copied by another tool, nobody writes them: MXL calls them invalid at every read."""
    gen = start(b)
    gen.process.send_signal(signal.SIGSTOP)
    for flow in (gen.video, gen.audio):
        old = f"{gen.dir}/{flow}.mxl-flow"
        os.rename(old, f"{b.stage}/{flow}")
        subprocess.run(["cp", "-r", f"{b.stage}/{flow}", old], check=True)
    time.sleep(1.5)
    before = b.resyncs()
    time.sleep(4)
    count = b.resyncs() - before
    print(f"    {count:.0f} reopens in 4 s with copied files", end="")
    assert count <= 8, "the reader reopens in a loop"
    gen.stop(signal.SIGKILL)
    Generator(b, f"{b.scan}/cam", 60)
    return 60, tai_ms()


def broken_neighbour(b):
    """Broken files of another domain below the MXL root do not matter."""
    os.makedirs(f"{b.scan}/bad/x.mxl-flow")
    with open(f"{b.scan}/bad/domain_def.json", "w") as out:
        out.write('{"id":null}')
    with open(f"{b.scan}/bad/x.mxl-flow/flow_def.json", "w") as out:
        out.write('{"id":"x","media_type":5,"frame_width":"w"}')
    start(b)
    return 0, tai_ms()


CASES = {f.__name__: f for f in (pause, stopped, away_9s, replaced, replaced_video, replaced_audio, killed, killed_at_once, domain_gone,
                                 domain_gone_9s, last_invalid, lower_rate, other_raster, interlaced, prefix, same_activation, off_on,
                                 origin_to_mirror, mirror_to_origin, there_and_back, both_dead, audio_moved, copied, broken_neighbour)}

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--hold", type=int, default=1000)
    parser.add_argument("--legacy", action="store_true", help="the picture and chirps before the audio timecode")
    parser.add_argument("cases", nargs="*", choices=[[], *CASES])
    args = parser.parse_args()
    failed = 0
    for name in args.cases or CASES:
        bench = Bench(name, args.hold, args.legacy)
        try:
            offset, since = CASES[name](bench)
            took = bench.back(offset, since)
            ok = took is not None and took <= LIMIT
            text = "never (12 s)" if took is None else f"{took:.1f} s"
            state = bench.status()
            print(f"  {'ok  ' if ok else 'FAIL'} {name}: {text}, resyncs {bench.resyncs():.0f}, {state['input_state']} {state['detail']}")
            bench.close()
        except Exception as ex:  # report it and go on with the next case
            ok = False
            print(f"  FAIL {name}: {ex!r}  ({bench.work})")
            for child in bench.children:
                if child.poll() is None:
                    child.kill()
        failed += not ok
    print("reopen ok" if not failed else f"{failed} cases failed")
    sys.exit(1 if failed else 0)
