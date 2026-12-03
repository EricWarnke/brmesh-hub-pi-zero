"""Exercise unmodified upstream route handlers over HTTP and fake the BLE radio."""
import argparse
from http.client import HTTPConnection
import json
import os
import socket
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.parse import urlencode
from contextlib import contextmanager

parser = argparse.ArgumentParser()
parser.add_argument("hub")
args = parser.parse_args()
with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]

def request(path, method="GET", data=None, headers=None):
    conn = HTTPConnection("127.0.0.1", port, timeout=2)
    try:
        conn.request(method, path, data, headers or {})
        response = conn.getresponse()
        return response.status, response.read().decode()
    finally:
        conn.close()

def form(path, **values):
    return request(path, "POST", urlencode(values),
                   {"Content-Type": "application/x-www-form-urlencoded"})

def wait_for(fn, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        outcome = fn()
        if outcome:
            return outcome
        time.sleep(.05)
    raise AssertionError("Timed out waiting for hub")

@contextmanager
def running(state):
    with tempfile.TemporaryFile(mode="w+") as log:
        p = subprocess.Popen([args.hub, "--test-radio", "--state-dir", state,
                              "--port", str(port)], stdout=log, stderr=log)
        def ready():
            if p.poll() is not None:
                log.seek(0)
                raise RuntimeError(log.read())
            try:
                return request("/api/v1")[0] == 200
            except OSError:
                return False
        try:
            wait_for(ready)
            yield
        finally:
            if p.poll() is None:
                p.terminate()
            p.wait(timeout=8)
            if p.returncode:
                log.seek(0)
                print(log.read())

with tempfile.TemporaryDirectory() as state:
    def info():
        return json.loads(request("/api/mesh")[1])

    with running(state):
        title= request("/")[1]
        assert "BRMesh Hub" in title and "scanLights" in title and "Firmware Update" not in title
        assert "lt-group-assign" in title and "Assign group" in title and '<select class="lt-group-number">' in title
        assert 'id="hubTheme"' in title and 'brmesh-hub-theme-v1' in title
        assert all(f'<option value="{mode}"' in title for mode in ("light", "dim", "dark", "system"))
        assert request("/api/mesh", headers={"Host": "nonlocal.example"})[0] == 403
        assert request("/api/mesh/scan", "POST", "", {"Origin":"http://different.example"})[0] == 403
        assert info()["autoAdd"] is False and not info()["lights"]
        key = info()["meshKey"]
        assert form("/api/mesh/scan")[0] == 200
        candidate = wait_for(lambda: next(iter(info()["discovered"]), None))
        assert candidate["typeName"] == "RGBW" and candidate["rssi"] == -55
        assert form("/api/mesh/add", did=candidate["did"], name="Deck", addr=7)[0] == 200
        light = info()["lights"][0]
        assert light["name"] == "Deck" and light["addr"] == 7 and light["pending"]
        uid = light["uid"]
        url = "/api/v1/lights/" + uid
        assert request(url)[0] == 200 and request(url+"/state")[0] == 200
        assert request(url+"/state", "PUT", '{"on":true,"brightness":70}',
                       {"Content-Type":"application/json"})[0] == 200
        wait_for(lambda: info()["radio"]["tx"] >= 3, timeout=8)
        assert info()["lights"][0]["on"] and info()["lights"][0]["bri"] == 70
        def send_json(path, method, data):
            code, payload = request(path, method, json.dumps(data), {"Content-Type": "application/json"})
            return code, json.loads(payload)

        effect_url = "/api/v1/groups/42/effect"
        fade = {"mode": "fade", "speed": 40, "steps": [2, 3, 4, 0]}
        for group in ("0", "-1", "193", "x", "9999"):
            assert send_json("/api/v1/groups/" + group + "/effect", "POST", fade)[0] == 400
        for spec in ({"mode": "fade", "steps": [True]}, {"mode": "fade", "steps": [32]},
                     {"mode": "flash", "steps": [2] * 10}, {"mode": "fade", "steps": []},
                     {"mode": "flash", "steps": [2], "speed": 0}, {"mode": "flash", "steps": [2], "speed": None},
                     {"mode": "off", "steps": [2]}, {"mode": "blink", "steps": [2]}):
            assert send_json(effect_url, "POST", spec)[0] == 400
        assert send_json(url + "/group", "PUT", {"group": 193})[0] == 400
        assert send_json("/api/v1/lights/7/group", "PUT", {"group": 42})[0] == 404
        assert info()["lights"][0]["native_group_sent"] is None
        before = info()["radio"]["tx"]
        assert send_json(url + "/group", "PUT", {"group": 42}) == (202, {"queued": True, "group": 42})
        wait_for(lambda: info()["radio"]["tx"] == before + 1)
        assert info()["lights"][0]["native_group_sent"] == 42
        assert send_json(effect_url, "POST", fade) == (202, {"queued": True, "group": 42})
        wait_for(lambda: info()["radio"]["tx"] == before + 3)
        assert send_json(effect_url, "POST", {"mode": "flash", "steps": [2, 0]})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == before + 5)
        assert send_json(effect_url, "POST", {"mode": "off"})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == before + 6)
        assert info()["lights"][0]["on"] and info()["lights"][0]["bri"] == 70, "Group state is not reported"
        # State-only saves are debounced by the upstream core.
        time.sleep(3.1)
    assert os.stat(Path(state) / "brmesh.json").st_mode & 0o777 == 0o600
    with running(state):
        result = info()
        assert result["meshKey"] == key and result["lights"][0]["name"] == "Deck"
        assert result["lights"][0]["on"] and result["lights"][0]["bri"] == 70
        assert result["lights"][0]["native_group_sent"] == 42
        assert result["radio"]["tx"] == 0, "Must not turn on lights after a restart"
        assert request("/api/v1/lights/missing")[0] == 404
print("Passed upstream page and HTTP routes, Scan → Add → Control, private storage and restart.")
