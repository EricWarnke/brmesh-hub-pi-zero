# BRMesh Hub REST API (v1)

A JSON API for controlling lights from scripts, home-automation systems and other tools. It covers
everything the web page's **Home** tab does, plus the mesh settings.

- Base URL: `http://<hub>/api/v1`, where `<hub>` is `brmesh-hub-xxxx.local` or the hub's IP address.
- Request bodies are JSON (`Content-Type: application/json`). Responses are JSON.
- Plain HTTP only, port 80.

## Authentication

If an admin password is set (**Settings → Device Settings**), every request needs HTTP Basic auth
with user `admin`. Without a password the API is open to anyone on the network.

```
curl -u admin:yourpassword http://brmesh-hub-xxxx.local/api/v1/lights
```

Requests without valid credentials get `401 Unauthorized`.

## Errors

Errors return a status and a message:

```json
{"error": "No light with id, name or address \"porch\"."}
```

| Status | Meaning |
| --- | --- |
| 400 | Invalid JSON, an unknown field, or a value out of range |
| 401 | Admin password required |
| 404 | No such light, or an unsupported method on that path |
| 405 | `GET /lights/all/state`: use `PUT` |
| 409 | The address or name (MQTT topic) is already used, or the light is already added |
| 503 | The hub cannot queue the group command right now |

## Endpoints

| Method | Path | Does |
| --- | --- | --- |
| GET | `/api/v1` | Hub info and status |
| GET | `/api/v1/lights` | List lights |
| POST | `/api/v1/lights` | Add a discovered light |
| GET | `/api/v1/lights/{light}` | One light |
| PUT, PATCH | `/api/v1/lights/{light}` | Rename or re-address a light |
| DELETE | `/api/v1/lights/{light}` | Remove a light |
| GET | `/api/v1/lights/{light}/state` | A light's state |
| PUT, POST | `/api/v1/lights/{light}/state` | Change a light's state |
| PUT, POST | `/api/v1/lights/all/state` | Change every light's state |
| POST | `/api/v1/lights/{light}/bind` | Send the bind again |
| PUT | `/api/v1/lights/{id}/group` | Write a native group number to one light |
| POST | `/api/v1/groups/{group}/effect` | Start a native fade/flash or turn that group off |
| POST | `/api/v1/scan` | Scan for lights in pairing mode |
| GET | `/api/v1/discovered` | Lights found by scans |
| GET | `/api/v1/settings` | Mesh settings |
| PUT, PATCH | `/api/v1/settings` | Change mesh settings |
| GET | `/api/v1/log` | Recent activity log |

### Identifying a light

`{light}` can be any of these, tried in this order:

1. The light's `id`, for example `A4C1380B12F0`.
2. Its name, not case-sensitive and URL-encoded: `Porch%20Light`.
3. Its mesh address, for example `3`.

`all` is reserved for `/lights/all/state`.

## Light object

```json
{
  "id": "A4C1380B12F0",
  "name": "Porch Light",
  "address": 3,
  "type": 43050,
  "type_name": "RGBCW",
  "device_id": "A4C1380B12F0",
  "capabilities": ["brightness", "rgb", "color_temp"],
  "state": {
    "on": true,
    "brightness": 200,
    "color_mode": "color_temp",
    "rgb": [255, 180, 90],
    "color_temp": 300,
    "color_temp_kelvin": 3333
  },
  "last_heard_s": 12,
  "bind_pending": false,
  "mqtt_topic": "brmesh/brmesh_xxxxxx/light/porch_light"
}
```

| Field | Notes |
| --- | --- |
| `id` | Stable ID (the device ID). It doesn't change on rename or re-address |
| `address` | Mesh address, 1-255 |
| `capabilities` | Which state fields the light uses. A light with none is on/off only |
| `state` | The hub's **assumed** state. Lights don't report their state, so this is what the hub last sent |
| `state.color_mode` | `onoff`, `brightness`, `rgb`, `white` or `color_temp` |
| `last_heard_s` | Seconds since the light's last heartbeat, or `null` if never heard |
| `bind_pending` | `true` while the hub waits for the light to confirm a bind |
| `mqtt_topic` | The light's MQTT base topic, built from its name. Commands go to `<mqtt_topic>/set` and state is on `<mqtt_topic>/state` |

## Hub info

`GET /api/v1`

```json
{
  "name": "BRMesh Hub",
  "version": "1.2.0",
  "api": 1,
  "chip": "esp32c6",
  "hostname": "brmesh-hub-xxxx",
  "uptime_s": 3605,
  "lights": 4,
  "scanning": false,
  "radio": {"ready": true, "received": 1520, "sent": 87, "dropped": 0, "queued": 0},
  "mqtt": {"enabled": true, "connected": true, "node": "brmesh_xxxxxx"}
}
```

## Controlling lights

`PUT /api/v1/lights/{light}/state` with any of these fields:

| Field | Value |
| --- | --- |
| `on` | `true`, `false` or `"toggle"` |
| `brightness` | 0-255. `0` turns the light off; any other value turns it on |
| `rgb` | `[r, g, b]` (0-255 each) or `"#rrggbb"`. Switches to RGB mode |
| `color_temp` | 153 (cool) to 500 (warm) mireds. Switches to colour temperature mode |
| `color_temp_kelvin` | 2000-6535 K, the same as `color_temp` |
| `color_mode` | `"rgb"`, `"white"` or `"color_temp"`. Switches mode with the stored values |

Setting a brightness, colour or mode turns the light on unless the request also sends `"on": false`.
Fields the light can't use (see `capabilities`) are ignored, so check the state in the response. It
returns the new state:

```json
{"on": true, "brightness": 128, "color_mode": "rgb", "rgb": [255, 0, 0], "color_temp": 300, "color_temp_kelvin": 3333}
```

The command is queued and broadcast for **Broadcast time per command** (300 ms by default). Lights
don't acknowledge commands. If several commands for the same light queue up, only the latest is sent.

`PUT /api/v1/lights/all/state` takes the same fields, except `"toggle"`, and returns
`[{"id": "...", "state": {...}}, ...]`.

## Adding lights

1. Power-cycle the light (off for 5 s, then on) to put it in pairing mode.
2. `POST /api/v1/scan`. It returns `202 {"scanning": true}`. Lights answer within a few seconds.
3. `GET /api/v1/discovered`:

   ```json
   [{"device_id": "A4C1380B12F0", "type": 43050, "type_name": "RGBCW", "is_light": true,
     "address": null, "rssi": -61, "last_seen_s": 3, "added": false}]
   ```

   `address` is the address the light reports, or `null` if it isn't bound.
4. `POST /api/v1/lights` with `{"device_id": "A4C1380B12F0", "name": "Porch Light", "address": 3}`.
   `name` and `address` are optional. The name is also the light's MQTT topic (see below); without
   one the light is called `Light XXXX` after its device ID. Without an address, the hub keeps the light's own address if
   it is free, or else picks the next free one. Returns `201` and the light, with
   `"bind_pending": true` until the light confirms.

If the bind doesn't take, power-cycle the light again, or call `POST /api/v1/lights/{light}/bind`
while it is in pairing mode. That returns `202` and the light.

## Editing and removing

`PUT /api/v1/lights/{light}` with `{"name": "Back Porch"}` and/or `{"address": 7}`. A new address
re-binds the light (`bind_pending` becomes `true`). Returns the light.

**Names and MQTT topics.** A light's MQTT topic comes from its name: lower case, with every run of
other characters turned into `_`. `Back Porch` becomes `brmesh/<node>/light/back_porch`. Renaming a
light moves its topics; the Home Assistant entity stays the same because its unique ID is the device
ID. Two lights can't have names that give the same topic (`Back Porch` and `back-porch`): the request
fails with `409`. A name also needs at least one letter or digit.

`DELETE /api/v1/lights/{light}` returns `{"deleted": "<id>"}`. The light keeps its mesh address
and key, because the protocol has no unbind command.

## Settings

`GET /api/v1/settings`

```json
{"mesh_key": "32323035", "tx_ms": 300, "auto_add": false}
```

`PUT /api/v1/settings` with any of these fields. Returns the settings.

| Field | Value |
| --- | --- |
| `mesh_key` | 8 hex characters. Changing it doesn't re-key lights that are already bound |
| `tx_ms` | 50-3000, how long each command is broadcast |
| `auto_add` | `true` to add and bind every light a scan finds |

MQTT, WiFi and device settings stay on the web page's **Settings** tab.

## Log

`GET /api/v1/log` returns the recent activity log as an array of strings, oldest first.

## Examples

```sh
HUB=http://brmesh-hub-xxxx.local
AUTH="-u admin:yourpassword"   # leave empty if no admin password is set

# List lights
curl $AUTH $HUB/api/v1/lights

# Turn a light on at half brightness
curl $AUTH -X PUT -H 'Content-Type: application/json' \
  -d '{"on": true, "brightness": 128}' "$HUB/api/v1/lights/Porch%20Light/state"

# Red
curl $AUTH -X PUT -H 'Content-Type: application/json' -d '{"rgb": "#ff0000"}' $HUB/api/v1/lights/3/state

# Warm white
curl $AUTH -X PUT -H 'Content-Type: application/json' -d '{"color_temp_kelvin": 2700}' $HUB/api/v1/lights/3/state

# Toggle
curl $AUTH -X POST -H 'Content-Type: application/json' -d '{"on": "toggle"}' $HUB/api/v1/lights/3/state

# Everything off
curl $AUTH -X PUT -H 'Content-Type: application/json' -d '{"on": false}' $HUB/api/v1/lights/all/state
```

Python:

```python
import requests

hub = "http://brmesh-hub-xxxx.local/api/v1"
auth = ("admin", "yourpassword")  # or None

for light in requests.get(f"{hub}/lights", auth=auth).json():
    print(light["name"], light["state"]["on"])

requests.put(f"{hub}/lights/3/state", json={"on": True, "rgb": [0, 0, 255]}, auth=auth)
```

PowerShell:

```powershell
$hub = "http://brmesh-hub-xxxx.local/api/v1"
Invoke-RestMethod "$hub/lights"
Invoke-RestMethod "$hub/lights/3/state" -Method Put -ContentType application/json -Body '{"on": false}'
```

## Notes

- **Browsers on other sites:** the API sends no CORS headers, so web pages on other sites can't call
  it with JSON. Call it from a server, a script or Home Assistant instead.
- **Speed:** one frame is on air at a time. A command takes about `tx_ms` to go out, so changing
  10 lights at once takes about 10 × 300 ms.
- **Web page routes:** the web page uses separate form-encoded routes under `/api/mesh/*`. They
  may change between versions. Use `/api/v1` for integrations.


## Native FastCon groups and effects (experimental)

A native group is stored by the **lights**, not a Home Assistant light helper.
A hub only sends the start command; the bulbs run the cycle themselves.
There is no per-frame MQTT traffic and no new discovery entities. No group
is written or effect started automatically, including after restart.

1. Choose an unused group number from 1–192. To assign a spare light, send
   `PUT /api/v1/lights/{id}/group` with `{"group":42}`. Use the exact stable
   light ID from `GET /api/v1/lights`, not its name or address. This is an
   explicit device-side write and may replace a previous group. Assigning
   `0` clears the light's saved assignment; do not assume it restores an
   unknown previous group. A light may miss the command.
2. Send `POST /api/v1/groups/42/effect` with
   `{"mode":"fade","speed":40,"steps":[2,3,4]}` for red → yellow → green.
   Change `mode` to `flash` for hard cuts. `speed` is 1–100, higher is
   faster, default 50; it isn't a duration in seconds. Send 1–9 colour steps.
3. Send `{"mode":"off"}` to that group's same effect endpoint to **turn the
   group off** (not restore its earlier static colours). The same endpoint
   rejects group 0, out-of-range IDs, and malformed settings.

Each step is an integer bit mask: blue = 1, red = 2, green = 4,
warm white = 8, cold white = 16. Add the bits for combinations; 0 means off.
This is the native palette, not an arbitrary RGB picker. The hub sends
group-on at full brightness first, then the effect; a static colour
command may end the effect. Start once and allow the bulbs to run.

REST returns `202 {"queued":true,"group":42}`. Queued is not an RF
acknowledgment: the hub does not confirm assignments, track the running
effect, or synthesize new per-light state. Test one spare light before
grouping any production lights. Built-in effects may vary by model.

### Home Assistant via MQTT

Once you've assigned the groups, use Home Assistant's MQTT publish action
with the same JSON payload. Find the hub node in `GET /api/v1` under
`mqtt.node`. Substitute that value below:

```yaml
action: mqtt.publish
data:
  topic: brmesh/brmesh_abcdef/group/42/effect/set
  payload: '{"mode":"fade","speed":40,"steps":[2,3,4]}'
  retain: false
```

Use separate group IDs for each tree and stagger the start messages from
a Home Assistant script.

The hub's **Lights → Edit → Assign group** dropdown submits the same REST
request. Every discovered light also gets an **Assign native group** dropdown on its
Home Assistant device page. Enter the same group number for the lights
that should act together, or enter 0 for a light you want to remove from
its native group. This does the same device-side write as the REST endpoint.
Both interfaces show the last assignment the hub transmitted, not verified
readback. The hub remembers that value without replaying it after restart.
Entries assigned before this version, or changed outside the hub, cannot
be read back by the UI. Re-select the known group once to register it.
Standard Home Assistant light-group helpers do not change a light's native group. Simple scripts can also publish a
whole group number to `brmesh/<node>/light/<exact-light-id>/group/set`.

Do not retain commands; the hub ignores retained messages replayed on
subscribe. No change to the Pi's loopback listener is required. If a
custom broker ACL is in use, the relevant group topics must already be
permitted or be explicitly authorized by the operator.

Protocol reference: [dennispg/esphome-fastcon v1.1.1 group/effect implementation](https://github.com/dennispg/esphome-fastcon/blob/v1.1.1/components/fastcon/fastcon_controller.cpp)
(MIT). Host tests verify packet layout and queue behaviour, not physical
bulb compatibility.

### Scenes

Open **Scenes**, choose one or more assigned groups from the **Groups**
dropdown, and select **Native fade** or **Native flash**. The lights run the
effect locally. The hub queues group-on and one effect command per selected
group. Commands are sent in sequence, not frame-synchronized. Choose **Timed** (1–3600 seconds) or
**Until stopped** (API duration 0). Stop sends group-off in either mode;
only timed scenes send group-off automatically. The timer starts after the
queued scene start commands have gone out. It never streams intermediate colours for a scene.
Choose native RGB presets (and Off). Native speed is a device setting from
1–100, not seconds per colour; results can vary by light model.

Save up to 12 scenes, or preview without saving. Older hub-timed scenes are
retained but disabled, including their Home Assistant run buttons. Edit and
save them with a native effect before running them again. The hub does not
auto-start saved scenes, including on restart, and has no RF acknowledgement.
The hub remembers Stop targets for both timed and Until stopped scenes. A
restart does not replay the effect or resume the timer: use **Stop** if the
lights are still running. Stop targets remain saved until the hub finishes
broadcasting the off commands locally. A manual group fade or flash accepted
while Stop is in progress takes over that group: an already-started Off may
finish, but no old Off is queued again, even after a restart. Other groups
keep stopping. Light power-loss behaviour depends on the lights. Replacing the effect directly on the lights is not reported
back to the hub.

GET and POST `/api/v1/scenes` list and create; PUT and DELETE
`/api/v1/scenes/{slot}` edit and delete. POST `/api/v1/scenes/preview` starts an
unsaved draft; POST `/api/v1/scenes/{slot}/run` runs a saved scene and
POST `/api/v1/scenes/stop` stops it. For example:

```json
{"name":"Christmas","groups":[1,2,3,4],"mode":"native_fade","duration":30,"step":4,"speed":65,"colours":["#ff0000","#00ff00","#ffff00"]}
```

`groups` accepts 1–64 distinct, assigned group IDs (1–192); `group` is
still accepted for older single-group clients and returned for single-group
scenes. Existing single-group scenes continue to load. To add groups to a
running scene, update its selection, save, and run it again without pressing
Stop. A run that omits any currently active group requires stopping first.

`step` is optional for native scenes and does not affect their playback.
It remains in responses for compatibility.
MQTT discovery exposes run buttons for native scenes and a Stop scene button.
Button presses use non-retained `PRESS` at `brmesh/<node>/scenes/<slot>/set`
and `brmesh/<node>/scenes/stop/set`.
