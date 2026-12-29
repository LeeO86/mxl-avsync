#!/usr/bin/env python3
"""Lost input samples in the metrics; /livez: 503 with the name of a media thread that hangs, 200 when only the input is missing.

    liveness.py        environment: BIN (default build/mxl-avsync)

The analyzer thread hangs when it opens an input domain whose options.json is a pipe that nobody writes.
"""
import atexit, json, os, signal, subprocess, sys, time

from contract import API, BIN, WORK, check, environment, failed, http, opener, start, stop, wait_for

OFFLINE = {"NMOS_ENABLE": "false"}


def events(name):
    lines = [json.loads(line) for line in open(f"{WORK}/log-analyzer.txt") if line.startswith("{")]
    return [line for line in lines if line["event"] == name]


def missing():
    with opener.open(f"{API}/metrics", timeout=5) as reply:
        line = next(line for line in reply.read().decode().splitlines() if line.startswith("mxl_avsync_input_missing_samples_total{"))
    return float(line.split()[1])


def main():
    livez = lambda: http(f"{API}/livez")
    options, kept = f"{WORK}/mxl/generator/options.json", f"{WORK}/options.json"
    os.makedirs(f"{WORK}/mxl")

    print("analyzer that stands still for 1 s, with 200 ms of history")
    generator = subprocess.Popen([BIN, "serve"], env=environment("generator", WEB_PORT="18920", **OFFLINE), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    atexit.register(generator.kill)
    process = start("analyzer", **OFFLINE)
    wait_for("running", lambda: http(f"{API}/api/v1/status")[1]["input_state"] == "running")
    time.sleep(1)
    before = missing()
    process.send_signal(signal.SIGSTOP)
    time.sleep(1)
    process.send_signal(signal.SIGCONT)
    time.sleep(1)
    lost = missing() - before
    check(f"{lost:.0f} missing samples of 48000", 30000 < lost < 49000, (before, lost))

    print("analyzer with the flows of a dead generator")
    generator.kill()
    generator.wait()
    time.sleep(13)
    check("alive after 13 s", livez()[0] == 200 and http(f"{API}/api/v1/status")[1]["input_state"] != "running", livez())

    print("analyzer thread hangs")
    os.rename(options, kept)
    os.mkfifo(options)
    begin = time.monotonic()
    code, body = wait_for("livez 503", lambda: livez() if livez()[0] == 503 else None)
    seconds = time.monotonic() - begin
    check(f"503 after {seconds:.0f} s, with the name of the thread", seconds > 9 and body.get("reason", "").endswith(": analyzer"), (seconds, body))
    wait_for("log line", lambda: events("media_thread_stalled"), 2)
    with open(options, "w") as pipe:
        os.rename(kept, options)
        pipe.write("{}")
    wait_for("alive again", lambda: livez()[0] == 200)
    wait_for("log line", lambda: events("media_thread_moves_again"), 2)
    check("alive again, one log line each", len(events("media_thread_stalled")) == len(events("media_thread_moves_again")) == 1)

    print("SIGTERM while it hangs")
    os.remove(options)
    os.mkfifo(options)
    time.sleep(3)
    code, seconds = stop(process)
    check(f"143 after {seconds:.1f} s", code == 143 and seconds < 10 and len(events("shutdown_without_media")) == 1, (code, seconds))

    print("liveness " + ("FAIL: " + ", ".join(failed) if failed else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
