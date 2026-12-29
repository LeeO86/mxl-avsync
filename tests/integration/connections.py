#!/usr/bin/env python3
"""The analyzer takes its connections up again after a restart; the announced address without NMOS_HOST_ADDRESS.

    connections.py        environment: BIN (default build/mxl-avsync)
"""
import atexit, json, os, signal, subprocess, sys, time

from contract import API, BIN, CONNECTION, NODE, WORK, check, environment, failed, http, start, stop, wait_for

SENDER = "66666666-6666-4666-8666-666666666666"
QUIET = {"NMOS_REGISTRY_ADDRESS": ""}


def analyzer(**extra):
    return start("analyzer", **{**QUIET, **extra})


def state():
    return http(f"{API}/api/v1/status")[1]["input_state"]


def receivers():
    """What IS-05 and IS-04 say, by label."""
    found = {}
    for item in http(f"{NODE}/receivers")[1]:
        url = f"{CONNECTION}/receivers/{item['id']}"
        found[item["label"]] = {"subscription": item["subscription"], **{
            end: {key: http(f"{url}/{end}")[1][key] for key in ("master_enable", "sender_id", "transport_params")} for end in ("active", "staged")}}
    return found


def patch(label, enable, **more):
    receiver = next(item for item in http(f"{NODE}/receivers")[1] if item["label"] == label)
    body = {"master_enable": enable, "activation": {"mode": "activate_immediate"}, **more}
    return http(f"{CONNECTION}/receivers/{receiver['id']}/staged", body, "PATCH")[0]


def log(event):
    lines = [json.loads(line) for line in open(f"{WORK}/log-analyzer.txt") if line.startswith("{")]
    return [line for line in lines if line["event"] == event]


def main():
    os.makedirs(f"{WORK}/mxl")
    generator = subprocess.Popen([BIN, "serve"], env=environment("generator", WEB_PORT="18920", NMOS_ENABLE="false"), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    atexit.register(generator.kill)
    wait_for("generator", lambda: http("http://127.0.0.1:18920/readyz")[0] == 200)
    flows = http("http://127.0.0.1:18920/api/v1/status")[1]
    with open(f"{WORK}/mxl/generator/domain_def.json") as file:
        domain = json.load(file)["id"]

    print("first start")
    process = analyzer()
    wait_for("answers", lambda: http(f"{API}/readyz")[0] == 200)
    time.sleep(1)
    check("not routed", state() == "not_routed" and not any(r["active"]["master_enable"] for r in receivers().values()), receivers())
    for label, flow in (("AVSync In Video", flows["video_flow"]), ("AVSync In Audio", flows["audio_flow"])):
        code = patch(label, True, sender_id=SENDER, transport_params=[{"mxl_domain_id": domain, "mxl_flow_id": flow}])
        check(f"{label}: connected", code == 200, code)
    wait_for("running", lambda: state() == "running")
    before = receivers()

    for name, end in (("SIGTERM", lambda: stop(process)), ("SIGKILL", lambda: (process.kill(), process.wait()))):
        end()
        process = analyzer()
        wait_for(f"running again after {name}", lambda: state() == "running")
        now = receivers()
        check(f"after {name}: runs without a controller, IS-05 and IS-04 say the same as before", now == before, (before, now))

    print("switched off")
    check("off: 200", patch("AVSync In Video", False) == 200)
    wait_for("not routed", lambda: state() == "not_routed")
    stop(process)
    process = analyzer()
    wait_for("answers", lambda: http(f"{API}/readyz")[0] == 200)
    time.sleep(1)
    now = receivers()
    check("off after a restart, audio stays connected", state() == "not_routed" and not now["AVSync In Video"]["active"]["master_enable"]
          and now["AVSync In Video"]["subscription"] == {"active": False, "sender_id": None} and now["AVSync In Audio"] == before["AVSync In Audio"], now)
    check("on again: 200", patch("AVSync In Video", True) == 200)
    wait_for("running with the ids from before", lambda: state() == "running")
    check("null clears the connection", patch("AVSync In Video", False, sender_id=None, transport_params=[{"mxl_domain_id": None, "mxl_flow_id": None}]) == 200)

    print("state directory that cannot be written")
    os.chmod(f"{WORK}/state", 0o555)
    code = patch("AVSync In Audio", False)
    check("the change is accepted and the log says that it is not stored", code == 200 and (os.getuid() == 0 or len(log("route_state_not_saved")) == 1), code)
    os.chmod(f"{WORK}/state", 0o755)
    stop(process)

    print("routes.json that cannot be used")
    with open(f"{WORK}/state/routes.json", "w") as file:
        file.write('{"video":')
    process = analyzer()
    wait_for("ready", lambda: http(f"{API}/readyz")[0] == 200)
    check("starts with a warning, not connected", len(log("route_state_ignored")) == 1 and not any(r["active"]["master_enable"] for r in receivers().values()), receivers())
    stop(process)

    print("NMOS_HOST_ADDRESS")
    check("a given address stays, no log line", not log("nmos_host_address"))
    others = [a for a in subprocess.run(["hostname", "-I"], capture_output=True, text=True).stdout.split() if "." in a and not a.startswith("169.254.")] or ["127.0.0.1"]
    for given in ("", None):
        process = analyzer(NMOS_HOST_ADDRESS=given)
        wait_for("ready", lambda: http(f"{API}/readyz")[0] == 200)
        told = log("nmos_host_address")[-1]["addresses"]
        own = http(f"{NODE}/self")[1]
        controls = json.dumps(http(f"{NODE}/devices")[1][0]["controls"])
        announced = {item["host"] for item in own["api"]["endpoints"]}
        check(f"{'not set' if given is None else 'empty'}: all of {told}, in the log", sorted(told) == sorted(others) and announced == set(told)
              and f"//{told[0]}:" in own["href"] and all(f"//{a}:" in controls for a in told), (told, others, own, controls))
        stop(process)
    generator.send_signal(signal.SIGTERM)
    generator.wait(20)

    print("connections " + ("FAIL: " + ", ".join(failed) if failed else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
