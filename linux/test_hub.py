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
        assert 'id="scenePalette"' in title and 'id="sceneStop"' in title
        assert '<details id="sceneGroupPicker">' in title and 'id="sceneGroupChoices"' in title
        assert 'value="until_stopped">Until stopped' in title
        scene = {"name": "Christmas", "group": 42, "mode": "native_fade",
                 "step": 4, "speed": 65, "duration": 2, "colours": ["#ff0000", "#00ff00", "#ffff00"]}
        for invalid in ({"group": 0}, {"group": 43}, {"duration": 3601}, {"step": 0},
                        {"duration": -1}, {"mode": "fade"}, {"speed": 0}, {"colours": ["yellow"]}):
            assert send_json("/api/v1/scenes", "POST", {**scene, **invalid})[0] == 400
        assert request("/api/v1/scenes/preview", "POST", json.dumps(scene),
                       {"Origin": "http://different.example", "Content-Type":"application/json"})[0] == 403
        tx = info()["radio"]["tx"]
        default_step = {k: v for k, v in scene.items() if k != "step"}
        assert send_json("/api/v1/scenes", "POST", {**default_step, "groups": None})[0] == 400
        assert send_json("/api/v1/scenes", "POST", default_step)[0] == 201
        assert request("/api/v1/scenes/1", "DELETE")[0] == 200
        assert request("/api/v1/scenes/1", "DELETE")[0] == 404
        assert send_json("/api/v1/scenes", "POST", scene)[0] == 201
        assert send_json("/api/v1/scenes/1", "PUT", {**scene, "name": "Christmas Fade"})[0] == 200
        assert info()["radio"]["tx"] == tx, "Saving and editing must not turn lights on"
        def scene_data():
            return json.loads(request("/api/v1/scenes")[1])
        assert scene_data()["scenes"][0]["name"] == "Christmas Fade"
        assert scene_data()["scenes"][0]["group"] == 42 and scene_data()["scenes"][0]["groups"] == [42]
        assert send_json("/api/v1/scenes/1/run", "POST", {})[0] == 202
        assert scene_data()["run"]["active"]
        wait_for(lambda: info()["radio"]["tx"] >= tx + 2)
        wait_for(lambda: not scene_data()["run"]["active"])
        wait_for(lambda: info()["radio"]["queue"] == 0)
        assert send_json("/api/v1/scenes/preview", "POST", {**scene, "duration": 60})[0] == 202
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: not scene_data()["run"]["active"])
        # State-only saves are debounced by the upstream core.
        time.sleep(3.1)
        indefinite = {**scene, "duration": 0, "name": "Until stopped"}
        assert send_json("/api/v1/scenes", "POST", indefinite)[0] == 201
        tx = info()["radio"]["tx"]
        assert send_json("/api/v1/scenes/2/run", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == tx + 2)
        time.sleep(2.2)
        assert scene_data()["run"]["until_stopped"]
        assert info()["radio"]["tx"] == tx + 2, "While running, must not retransmit colour changes"

    assert os.stat(Path(state) / "brmesh.json").st_mode & 0o777 == 0o600
    with running(state):
        result = info()
        assert result["meshKey"] == key and result["lights"][0]["name"] == "Deck"
        assert result["lights"][0]["on"] and result["lights"][0]["bri"] == 70
        assert result["lights"][0]["native_group_sent"] == 42
        assert scene_data()["scenes"][0]["name"] == "Christmas Fade"
        assert scene_data()["scenes"][0]["group"] == 42 and scene_data()["scenes"][0]["groups"] == [42]
        assert scene_data()["scenes"][1]["duration"] == 0 and scene_data()["run"]["until_stopped"]
        assert result["radio"]["tx"] == 0, "Must not turn on lights after a restart"
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 1 and not scene_data()["run"]["active"])
    with running(state):
        assert not scene_data()["run"]["active"] and info()["radio"]["tx"] == 0
        assert request("/api/v1/lights/missing")[0] == 404
    # Reuse the simulator's saved light to create a second test-only target.
    settings = Path(state) / "brmesh.json"
    records = json.loads(settings.read_text())
    second = bytearray.fromhex(records["lights"])
    assert len(second) == 72, "Update the test fixture if StoredLight changes"
    second[:17] = b"test-deck-two\x00".ljust(17, b"\x00")
    second[17:50] = b"Second deck\x00".ljust(33, b"\x00")
    second[63] = 8  # address, distinct from the existing address 7
    second[57] ^= 1  # distinct simulated discovery identifier
    records["lights"] += second.hex()
    records["groups"] += (second[:17] + bytes([43])).hex()
    # Exercise migration of the original numeric stop key independently.
    records.pop("scActiveGroups", None)
    records["scActiveGroup"] = bytes([42]).hex()
    settings.write_text(json.dumps(records))

    with running(state):
        assert {light["native_group_sent"] for light in info()["lights"]} == {42, 43}
        assert scene_data()["run"]["groups"] == [42] and info()["radio"]["tx"] == 0
        timed = {**scene, "name": "Both decks", "groups": [43, 42], "duration": 1}
        del timed["group"]
        for invalid in ([], [42, 42], [42, 44], [42, 193], [42, True], [42, "43"], None):
            assert send_json("/api/v1/scenes", "POST", {**timed, "groups": invalid})[0] == 400
            assert send_json("/api/v1/scenes/preview", "POST", {**timed, "groups": invalid})[0] == 400
        assert info()["radio"]["tx"] == 0
        assert send_json("/api/v1/scenes", "POST", timed)[0] == 201
        assert scene_data()["scenes"][2]["groups"] == [42, 43]
        assert "group" not in scene_data()["scenes"][2]
        # Expand the active Group 42 scene without first turning Group 42 off.
        assert send_json("/api/v1/scenes/3/run", "POST", {})[0] == 202
        assert scene_data()["run"]["groups"] == [42, 43]
        wait_for(lambda: info()["radio"]["tx"] == 4)
        wait_for(lambda: not scene_data()["run"]["active"] and info()["radio"]["tx"] == 6)

        multi = {**timed, "duration": 0}
        assert send_json("/api/v1/scenes/3", "PUT", multi)[0] == 200
        assert send_json("/api/v1/scenes/3/run", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 10)
        assert send_json("/api/v1/scenes/1/run", "POST", {})[0] == 400
        assert scene_data()["run"]["groups"] == [42, 43] and info()["radio"]["tx"] == 10

    with running(state):
        data = scene_data()
        assert data["run"]["groups"] == [42, 43] and data["run"]["until_stopped"]
        assert data["scenes"][2]["groups"] == [42, 43]
        assert info()["radio"]["tx"] == 0, "Restart keeps stop targets, not running commands"
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 2 and not scene_data()["run"]["active"])

    with running(state):
        assert not scene_data()["run"]["active"] and info()["radio"]["tx"] == 0
        # A timer is intentionally not resumed after restart; its Stop targets are.
        assert send_json("/api/v1/scenes/preview", "POST", {**multi, "duration": 120})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 4)
    with running(state):
        assert scene_data()["run"]["groups"] == [42, 43] and info()["radio"]["tx"] == 0
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 1)
        assert scene_data()["run"]["stopping"]  # Die while the first off is still broadcasting.
    with running(state):
        assert scene_data()["run"]["groups"] == [42, 43] and info()["radio"]["tx"] == 0
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 2 and not scene_data()["run"]["active"])
    with running(state):
        assert not scene_data()["run"]["active"] and info()["radio"]["tx"] == 0

    def stop_with_manual_takeover():
        # Give the simulated first Off a long enough transmit window to
        # exercise replacement before the second group's queued Off can run.
        assert send_json("/api/v1/settings", "PATCH", {"tx_ms": 700})[0] == 200
        assert send_json("/api/v1/scenes/3/run", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 4)
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 5)
        manual = "/api/v1/groups/43/effect"
        assert send_json(manual, "POST", {"mode": "fade", "steps": []})[0] == 400
        assert scene_data()["run"]["groups"] == [42, 43]
        assert send_json(manual, "POST", fade) == (202, {"queued": True, "group": 43})
        assert scene_data()["run"]["groups"] == [42] and scene_data()["run"]["stopping"]

    with running(state):
        stop_with_manual_takeover()
        # Exactly four starts, one Off for Group 42, and one manual on/effect pair.
        wait_for(lambda: info()["radio"]["tx"] == 7 and not scene_data()["run"]["active"])
        time.sleep(1.1)
        assert info()["radio"]["tx"] == 7, "An old Stop must not supersede the manual effect"

    with running(state):
        stop_with_manual_takeover()
        # Restart before the original Stop is done: Group 43 must stay released.
        assert info()["radio"]["tx"] == 5
    with running(state):
        assert scene_data()["run"]["groups"] == [42] and info()["radio"]["tx"] == 0
        assert send_json("/api/v1/scenes/stop", "POST", {})[0] == 202
        wait_for(lambda: info()["radio"]["tx"] == 1 and not scene_data()["run"]["active"])
print("Passed upstream page and HTTP routes, Scan → Add → Control, and multi-group scene timing and restart.")
