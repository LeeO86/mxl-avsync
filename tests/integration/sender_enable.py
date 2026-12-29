#!/usr/bin/env python3
"""IS-05 master_enable of the senders: false removes the flow, true writes it again with the same id.

    sender_enable.py [format] [history ns]        environment: BIN (default build/mxl-avsync)

IS-05, IS-04, the status, the metric and the disk must agree after every step, and the other flows go on.
With a large format and history (2160p50 1000000000) it shows what a switch costs the other flows.
"""
import json, os, signal, subprocess, sys, time

from contract import API, BIN, CONNECTION, NMOS, NODE, WORK, check, failed, http, opener, start, stop, wait_for

FORMAT = sys.argv[1] if len(sys.argv) > 1 else "720p50"
HISTORY = sys.argv[2] if len(sys.argv) > 2 else "200000000"
WATCH = os.path.join(os.path.dirname(BIN), "avsync-flow-watch")
ZERO = "00000000-0000-4000-8000-000000000000"
OTHERS = {"NMOS_REGISTRY_ADDRESS": "", "MXL_HISTORY_DURATION_NS": HISTORY}


def tai_ms():
    return time.clock_gettime(time.CLOCK_TAI) * 1000


class Sender:
    def __init__(self, role, name, label):
        self.role, self.name = role, name
        self.sender = next(s for s in http(f"{NODE}/senders")[1] if s["label"] == label)
        self.url = f"{CONNECTION}/senders/{self.sender['id']}"
        self.flow = self.sender["flow_id"]
        self.dir = f"{WORK}/mxl/{role}/{self.flow}.mxl-flow"

    def inode(self):
        try:
            return os.stat(f"{self.dir}/data").st_ino
        except OSError:
            return None

    def patch(self, enable, now=True, **more):
        body = {"master_enable": enable, **more}
        if now:
            body["activation"] = {"mode": "activate_immediate"}
        return http(f"{self.url}/staged", body, "PATCH")

    def says(self):
        """What every view says: on or off."""
        with opener.open(f"{API}/metrics", timeout=5) as reply:
            metric = f'mxl_avsync_sender_enabled{{sender="{self.name}"}} 1' in reply.read().decode().splitlines()
        status = http(f"{API}/api/v1/status")[1]["senders"][self.name]
        active = http(f"{self.url}/active")[1]
        own = active["transport_params"][0]["mxl_flow_id"] == self.flow
        return {"active": active["master_enable"] and own, "staged": http(f"{self.url}/staged")[1]["master_enable"],
                "is04": http(f"{NODE}/senders/{self.sender['id']}")[1]["subscription"]["active"], "metric": metric,
                "status": status["enabled"], "writing": status["writing"], "disk": self.inode() is not None}

    def agree(self, what, on):
        begin = time.monotonic()
        while (says := self.says()) != dict.fromkeys(says, on) and time.monotonic() - begin < 2:
            time.sleep(0.01)
        ready = http(f"{API}/readyz")[0]
        check(f"{what}: every view says {'on' if on else 'off'}, still ready", says == dict.fromkeys(says, on) and ready == 200, (says, ready))

    def watch(self, seconds):
        kind = "audio" if self.name == "audio" else "video"
        return subprocess.Popen([WATCH, os.path.dirname(self.dir), self.flow, kind, str(seconds)], stdout=subprocess.PIPE, text=True)


def result(process):
    return json.loads(process.communicate(timeout=60)[0])


def back_on(sender, **more):
    """Switches on. The time to the first grain that a reader sees."""
    since = tai_ms()
    watch = sender.watch(2)
    code, _ = sender.patch(True, **more)
    seconds = (result(watch)["first_ms"] - since) / 1000
    check(f"{sender.name} on: first grain after {seconds:.2f} s", code == 200 and 0 < seconds < 1, (code, seconds))


def log(role):
    lines = []
    for line in open(f"{WORK}/log-{role}.txt"):
        if line.startswith("{"):
            lines.append(json.loads(line))
    return lines


def generator():
    global FORMAT
    print(f"generator {FORMAT}, history {HISTORY} ns")
    process = start("generator", AVSYNC_VIDEO_FORMAT=FORMAT, **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    video, audio = Sender("generator", "video", "AVSync Test Video"), Sender("generator", "audio", "AVSync Test Audio")
    video.agree("start", True)
    # The large format takes a moment until every page of the ring was written once.
    time.sleep(3)
    calm = [result(p) for p in (video.watch(4), audio.watch(4))]
    print(f"       without a switch: video {calm[0]}, audio {calm[1]}")

    for off, other in ((video, audio), (audio, video)):
        time.sleep(3)  # again: the flow that the first round opened anew
        inode = other.inode()
        readers = [other.watch(6), other.watch(6)]
        ended = off.watch(6)
        time.sleep(0.5)
        for _ in range(2):
            code, _ = off.patch(False)
            check(f"{off.name} off: 200", code == 200)
            off.agree(f"{off.name} off", False)
        other.agree(f"  {other.name}", True)
        back_on(off)
        off.patch(True)
        off.agree(f"{off.name} on", True)
        seen = [result(p) for p in readers]
        result(ended)
        check(f"  two readers of {other.name} lose nothing: {seen[0]}", other.inode() == inode
              and all(s["skipped"] == 0 and s["min_lead_ms"] > 0 for s in seen), seen)
    lines = [line for line in log("generator") if line["event"].startswith("sender_")]
    check("one log line per change, with the client", [(line["event"], line["sender"]) for line in lines]
          == [("sender_disabled", "video"), ("sender_enabled", "video"), ("sender_disabled", "audio"), ("sender_enabled", "audio")]
          and all(line["client"] == "127.0.0.1" for line in lines), lines)

    print("null, and ids that /constraints does not allow")
    code, _ = video.patch(False, transport_params=[{"mxl_domain_id": None, "mxl_flow_id": None}])
    check("off with null: 200", code == 200)
    video.agree("off with null", False)
    back_on(video, transport_params=[{"mxl_domain_id": None, "mxl_flow_id": None}])
    video.agree("on with null", True)
    video.patch(True, transport_params=[{"mxl_domain_id": "auto", "mxl_flow_id": "auto"}])
    before = [http(f"{video.url}/{end}")[1] for end in ("staged", "active")]
    for key in ("mxl_domain_id", "mxl_flow_id"):
        leg = [{key: ZERO}]
        later = {"mode": "activate_scheduled_relative", "requested_time": "5:0"}
        answers = [video.patch(False, transport_params=leg)[0], video.patch(False, now=False, transport_params=leg)[0],
                   video.patch(False, now=False, transport_params=leg, activation=later)[0]]
        bulk = http(f"{CONNECTION.replace('/single', '/bulk')}/senders", [{"id": video.sender["id"], "params": {"master_enable": False, "transport_params": leg}}], "POST")
        answers.append(bulk[1][0]["code"])
        after = [http(f"{video.url}/{end}")[1] for end in ("staged", "active")]
        check(f"foreign {key}: 400 at once, staged, scheduled and in bulk, nothing changes", answers == [400] * 4 and after == before, (answers, after))
    video.agree("after the refused ones", True)

    print("scheduled, and with the generator stopped")
    code, _ = video.patch(False, now=False, activation={"mode": "activate_scheduled_relative", "requested_time": "2:0"})
    http(f"{API}/api/v1/generator/stop", {}, "POST")
    time.sleep(0.5)
    http(f"{API}/api/v1/generator/start", {}, "POST")
    check("a scheduled off waits", code == 202 and video.says()["active"], code)
    time.sleep(2)
    video.agree("scheduled off, with a stop and a start before", False)
    http(f"{API}/api/v1/generator/stop", {}, "POST")
    audio.patch(False)
    audio.agree("off while stopped", False)
    http(f"{API}/api/v1/generator/start", {}, "POST")
    time.sleep(0.3)
    audio.agree("  and after the start", False)
    back_on(audio)

    print("restart")
    stop(process)
    other = "1080p50" if FORMAT != "1080p50" else "720p50"
    process = start("generator", AVSYNC_VIDEO_FORMAT=other, **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    changed = Sender("generator", "video", "AVSync Test Video")
    check("another format: another flow", changed.flow != video.flow)
    changed.agree("off, restart with another format", False)
    audio.agree("  audio", True)
    back_on(changed)
    process.kill()
    process.wait()
    check("(the killed process left its flow)", changed.inode() is not None)
    with open(f"{WORK}/state/senders.json", "w") as file:
        file.write('{"video":false}')
    process = start("generator", AVSYNC_VIDEO_FORMAT=other, **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    changed.agree("off at the start, with the flow of a killed process on the disk", False)
    stop(process)

    print("another process writes the flow that is off here")
    offline = {"NMOS_ENABLE": "false", "WEB_PORT": "18920", "AVSYNC_VIDEO_FORMAT": other, "MXL_CLEANUP_ON_EXIT": "false"}
    second = subprocess.Popen([BIN, "serve"], env={**os.environ, "AVSYNC_ROLE": "generator", "NMOS_SEED": "contract-generator",
                              "MXL_DOMAIN_SCAN_PATH": f"{WORK}/mxl", "MXL_OUTPUT_DOMAIN_DIR": f"{WORK}/mxl/generator", "AVSYNC_STATE_DIR": f"{WORK}/state2", **offline},
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for("the second one writes", lambda: http("http://127.0.0.1:18920/readyz")[0] == 200)
    inode = changed.inode()
    process = start("generator", AVSYNC_VIDEO_FORMAT=other, **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    changed.patch(True)
    time.sleep(0.5)
    changed.patch(False)
    time.sleep(0.5)
    check("its flow stays", inode is not None and changed.inode() == inode, (inode, changed.inode()))
    second.send_signal(signal.SIGTERM)
    second.wait(20)

    print("senders.json that cannot be written")
    os.chmod(f"{WORK}/state", 0o555)
    changed.patch(True)
    changed.agree("on", True)
    check("in the log", any(line["event"] == "sender_state_not_saved" for line in log("generator")))
    os.chmod(f"{WORK}/state", 0o755)
    code, _ = stop(process)
    check("clean end", code == 143 and not os.path.exists(f"{WORK}/mxl/generator"), code)


def analyzer():
    print("analyzer")
    process = start("analyzer", **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200)
    sender = Sender("analyzer", "result", "AVSync Result Video")
    sender.agree("start", True)
    sender.patch(False)
    sender.agree("off", False)
    stop(process)
    process = start("analyzer", **OTHERS)
    wait_for("answers", lambda: http(f"{API}/readyz")[0] == 200)
    sender.agree("off after a restart", False)
    back_on(sender)
    sender.agree("on", True)
    stop(process)
    process = start("analyzer", NMOS_ENABLE="false", **OTHERS)
    wait_for("writing", lambda: http(f"{API}/readyz")[0] == 200 and sender.inode())
    stop(process)


if __name__ == "__main__":
    os.makedirs(f"{WORK}/mxl")
    print(f"files: {WORK}")
    generator()
    if len(sys.argv) < 2:
        analyzer()
    print("sender_enable " + ("FAIL: " + ", ".join(failed) if failed else "ok"))
    sys.exit(1 if failed else 0)
