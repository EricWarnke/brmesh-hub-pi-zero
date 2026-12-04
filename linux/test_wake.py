"""The event-driven main loop must send a light command at once when the
radio is idle, whether the command arrives over HTTP or MQTT.

The housekeeping interval is stretched to 5 s, so a command that waits for
it instead of a wake-up stalls for seconds rather than a random 0-250 ms.
Pass paths to the test hub, mosquitto, mosquitto_pub and mosquitto_sub.
"""
from http.client import HTTPConnection
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlencode

hub, broker, pub, sub = sys.argv[1:]
LIMIT = 1.0  # seconds; far below the 5 s idle interval

def reserve_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]

mqtt_port, http_port = reserve_port(), reserve_port()

def http(path, **params):
    c = HTTPConnection("127.0.0.1", http_port, timeout=2)
    try:
        c.request("POST" if params else "GET", path, urlencode(params) if params else None,
                  {"Content-Type": "application/x-www-form-urlencoded"} if params else {})
        r = c.getresponse()
        assert r.status == 200
        return json.loads(r.read())
    finally:
        c.close()

def eventually(callback, timeout=10, step=.02):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            value = callback()
            if value:
                return value
        except OSError:
            pass
        time.sleep(step)
    raise AssertionError("Timed out")

def radio():
    return http("/api/mesh")["radio"]

def settle():
    # Let the bind or previous command finish broadcasting (bind lasts 1.5 s).
    eventually(lambda: radio()["queue"] == 0)
    time.sleep(1.8)
    return radio()["tx"]

def sent_within(before, label):
    # Don't poll while waiting: every HTTP request wakes the hub too, which
    # would hide a missed wake-up. Look once, after the limit.
    time.sleep(LIMIT)
    after = radio()["tx"]
    assert after > before, f"{label}: not sent within {LIMIT} s (tx {before} -> {after})"
    print(f"{label}: sent within {LIMIT} s")

with tempfile.TemporaryDirectory() as state:
    cfg = Path(state) / "mosquitto.conf"
    cfg.write_text(f"listener {mqtt_port} 127.0.0.1\nallow_anonymous true\npersistence false\n")
    with tempfile.TemporaryFile(mode="w+") as logs:
        mosq = subprocess.Popen([broker, "-c", str(cfg)], stdout=logs, stderr=logs)
        app = subprocess.Popen([hub, "--test-radio", "--idle-wait-ms", "5000", "--state-dir", state,
                                "--port", str(http_port)], stdout=logs, stderr=logs)
        try:
            node = eventually(lambda: http("/api/mesh"))["mqtt"]["node"]
            assert http("/api/mesh/mqtt", enabled=1, host="127.0.0.1", port=mqtt_port,
                        prefix="homeassistant")["ok"]
            eventually(lambda: http("/api/mesh")["mqtt"]["connected"])
            assert http("/api/mesh/scan", start=1)["ok"]
            candidate = eventually(lambda: next(iter(http("/api/mesh")["discovered"]), None))
            assert http("/api/mesh/add", did=candidate["did"], name="Deck", addr=9)["ok"]
            uid = http("/api/mesh")["lights"][0]["uid"]

            before = settle()
            assert http("/api/mesh/control", uid=uid, on=1, bri=40)["ok"]
            sent_within(before, "HTTP command")

            before = settle()
            config = subprocess.check_output(
                [sub, "-h", "127.0.0.1", "-p", str(mqtt_port), "-C", "1", "-W", "5",
                 "-t", f"homeassistant/light/{node}/{uid}/config"], timeout=7)
            topic = json.loads(config)["command_topic"]
            subprocess.check_call([pub, "-h", "127.0.0.1", "-p", str(mqtt_port), "-t", topic,
                                   "-m", '{"state":"ON","brightness":90}'])
            sent_within(before, "MQTT command")
        except BaseException:
            logs.seek(0); print(logs.read())
            raise
        finally:
            for proc in (app, mosq):
                if proc.poll() is None:
                    proc.terminate()
                proc.wait(timeout=8)
print("Passed: idle HTTP and MQTT commands are sent without waiting for housekeeping.")
