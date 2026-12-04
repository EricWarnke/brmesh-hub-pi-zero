"""End-to-end recovery and HA discovery against a local Mosquitto broker.

Pass paths to the test hub, mosquitto, mosquitto_pub, mosquitto_sub and the
DNS fault injector. The radio is simulated; HTTP and MQTT are real.
"""
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlencode

hub, broker, pub, sub, dns = sys.argv[1:]

def reserve_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]

mqtt_port, http_port = reserve_port(), reserve_port()
assert mqtt_port != http_port

def http(path, **params):
    c=HTTPConnection("127.0.0.1", http_port, timeout=2)
    try:
        c.request("POST" if params else "GET", path, urlencode(params) if params else None,
                  {"Content-Type":"application/x-www-form-urlencoded"} if params else {})
        r=c.getresponse()
        assert r.status == 200
        return json.loads(r.read())
    finally:
        c.close()

def eventually(callback, timeout=10):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        try:
            value=callback()
            if value:
                return value
        except OSError:
            pass
        time.sleep(.07)
    raise AssertionError("Timed out")

def command(binary,*args):
    return [binary,"-h","127.0.0.1","-p",str(mqtt_port),*args]

def subscribe(topic):
    return json.loads(subprocess.check_output(command(sub,"-t",topic,"-C","1","-W","5"),timeout=7))

def stop(proc):
    if proc.poll() is None:
        proc.terminate()
    proc.wait(timeout=8)

def broker_ready():
    with socket.create_connection(("127.0.0.1", mqtt_port), timeout=.25):
        return True

def mqtt_connected():
    return http("/api/mesh")["mqtt"]["connected"]

with tempfile.TemporaryDirectory() as state:
    cfg=Path(state)/"mosquitto.conf"
    cfg.write_text(f"listener {mqtt_port} 127.0.0.1\nallow_anonymous true\npersistence false\n")
    with tempfile.TemporaryFile(mode="w+") as logs:
        def start_broker():
            return subprocess.Popen([broker,"-c",str(cfg)],stdout=logs,stderr=logs)

        def start_hub():
            return subprocess.Popen(
                [hub,"--test-radio","--state-dir",state,"--port",str(http_port)],
                stdout=logs,stderr=logs,env={**os.environ,"LD_PRELOAD":dns})

        mosq=start_broker()
        app=start_hub()
        try:
            eventually(broker_ready)
            info=eventually(lambda:http("/api/mesh"))
            node=info["mqtt"]["node"]
            # One Save must be sufficient even if the first DNS lookup fails.
            assert http("/api/mesh/mqtt",enabled=1,host="late-broker.test",port=mqtt_port,
                        prefix="homeassistant")["ok"]
            eventually(mqtt_connected)
            btn=subscribe(f"homeassistant/button/{node}/scan/config")
            subprocess.check_call(command(pub,"-t",btn["command_topic"],"-m","PRESS"))
            candidate=eventually(lambda:next(iter(http("/api/mesh")["discovered"]),None))
            assert http("/api/mesh/add",did=candidate["did"],name="Deck",addr=8)["ok"]
            light=http("/api/mesh")["lights"][0]
            discovery=subscribe(f"homeassistant/light/{node}/{light['uid']}/config")
            assert "rgb" in discovery["supported_color_modes"]
            subprocess.check_call(command(pub,"-t",discovery["command_topic"],
                                          "-m",'{"state":"ON","brightness":77}'))
            eventually(lambda:http("/api/mesh")["lights"][0]["bri"] == 77)
            assert subscribe(discovery["state_topic"])["state"]=="ON"

            def radio_tx():
                return http("/api/mesh")["radio"]["tx"]

            eventually(lambda: radio_tx() == 3)
            effect_topic = f"brmesh/{node}/group/42/effect/set"
            fade = '{"mode":"fade","speed":45,"steps":[2,4,1]}'
            group_cfg_topic = f"homeassistant/select/{node}/{light['uid']}_native_group/config"
            group_cfg = subscribe(group_cfg_topic)
            assert group_cfg["device"] == discovery["device"]
            assert group_cfg["retain"] is False and group_cfg["optimistic"] is False
            assert group_cfg["options"] == [str(n) for n in range(193)]
            for invalid in ("193", "42.5", "-4", "4e1", "true", "42.", "", "0x42"):
                subprocess.check_call(command(pub,"-t",group_cfg["command_topic"],"-m",invalid))
            time.sleep(.45)
            assert radio_tx() == 3, "Invalid group assignments must not be transmitted"
            subprocess.check_call(command(pub,"-t",group_cfg["command_topic"],"-m","42.0"))
            eventually(lambda: radio_tx() == 4)
            assert subscribe(group_cfg["state_topic"]) == 42
            c=HTTPConnection("127.0.0.1", http_port, timeout=2)
            try:
                c.request("PUT", f"/api/v1/lights/{light['uid']}/group", '{"group":43}',
                          {"Content-Type":"application/json"})
                resp=c.getresponse()
                assert resp.status == 202
                resp.read()
            finally:
                c.close()
            eventually(lambda: radio_tx() == 5)
            assert subscribe(group_cfg["state_topic"]) == 43
            subprocess.check_call(command(pub,"-t",effect_topic,"-m",fade))
            eventually(lambda: radio_tx() == 7)
            subprocess.check_call(command(pub,"-t",effect_topic,"-m",'{"mode":"off"}'))
            eventually(lambda: radio_tx() == 8)
            subprocess.check_call(command(pub,"-t",f"brmesh/{node}/group/0/effect/set","-m",fade))
            time.sleep(.45)
            assert radio_tx() == 8, "Group zero must not broadcast"

            c = HTTPConnection("127.0.0.1", http_port, timeout=2)
            try:
                spec = {"name": "Christmas", "group": 43, "mode": "native_fade", "speed": 65,
                        "step": 4, "duration": 0, "colours": ["#ff0000", "#00ff00"]}
                c.request("POST", "/api/v1/scenes", json.dumps(spec), {"Content-Type": "application/json"})
                resp = c.getresponse()
                assert resp.status == 201
                resp.read()
            finally:
                c.close()
            scene = subscribe(f"homeassistant/button/{node}/scene_1/config")
            assert scene["name"] == "Christmas" and scene["retain"] is False
            assert radio_tx() == 8
            subprocess.check_call(command(pub, "-t", scene["command_topic"], "-m", "PRESS"))
            # A native scene sends group on, then the effect.
            eventually(lambda: radio_tx() == 10 and http("/api/v1/scenes")["run"]["active"])
            stop_scene = subscribe(f"homeassistant/button/{node}/scene_stop/config")
            subprocess.check_call(command(pub, "-t", stop_scene["command_topic"], "-m", "PRESS"))
            eventually(lambda: radio_tx() == 11 and not http("/api/v1/scenes")["run"]["active"])

            # A broker restart must restore availability and discovery,
            # including on a broker that didn't retain its previous state.
            stop(mosq)
            eventually(lambda:not mqtt_connected())
            mosq=start_broker()
            eventually(mqtt_connected)
            assert subscribe(f"homeassistant/light/{node}/{light['uid']}/config")==discovery

            # Disconnect the hub before publishing a retained effect. A later
            # subscription must not start that effect on its own.
            stop(app)
            subprocess.check_call(command(pub,"-t",effect_topic,"-r","-m",fade))
            subprocess.check_call(command(pub,"-t",group_cfg["command_topic"],"-r","-m","42"))
            subprocess.check_call(command(pub,"-t",scene["command_topic"],"-r","-m","PRESS"))
            app=start_hub()
            eventually(mqtt_connected)
            assert subscribe(f"homeassistant/light/{node}/{light['uid']}/config")==discovery
            time.sleep(.75)
            assert radio_tx() == 0, "Retained effects and assignments must not replay at startup"
            assert subscribe(group_cfg["state_topic"]) == 43

            # Simulate the Pi starting before the network/broker. Neither the
            # MQTT settings nor the pairing should need to be entered again.
            stop(mosq)
            app.kill()
            app.wait(timeout=8)
            app=start_hub()
            restarted=eventually(lambda:http("/api/mesh"))
            assert restarted["mqtt"]["enabled"] and not restarted["mqtt"]["connected"]
            assert restarted["lights"][0]["uid"]==light["uid"]
            eventually(lambda:any("start failed" in line for line in http("/api/mesh")["log"]))
            mosq=start_broker()
            eventually(mqtt_connected)
            assert subscribe(f"homeassistant/light/{node}/{light['uid']}/config")==discovery
            subprocess.check_call(command(pub,"-t",discovery["command_topic"],"-m",'{"state":"OFF"}'))
            eventually(lambda:not http("/api/mesh")["lights"][0]["on"])
            assert subscribe(discovery["state_topic"])["state"]=="OFF"
        except BaseException:
            logs.seek(0); print(logs.read())
            raise
        finally:
            for proc in (app,mosq):
                stop(proc)
print("Passed one-save MQTT startup, broker restart, and recovery with saved settings.")
