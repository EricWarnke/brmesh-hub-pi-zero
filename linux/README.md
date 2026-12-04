# Raspberry Pi Zero W Linux port

This fork was built specifically for the **original Raspberry Pi Zero W**
running Raspberry Pi OS Lite (32-bit). Physical testing was limited to the
Pi Zero W's built-in Bluetooth adapter and **BLFL-LFCA LED floodlights**.
Other lights, adapters, and Raspberry Pi models have not been verified.
Host tests use simulated Bluetooth and do not establish hardware compatibility.

The port uses the upstream FastCon codec, device model, web UI, REST API,
and Home Assistant MQTT integration. Linux supplies the raw Bluetooth HCI,
local settings, HTTP, and Mosquitto transports. It does not include the
ESP32 Wi-Fi setup or firmware update screens.

## Build

From the checkout root on Raspberry Pi OS:

```sh
sudo apt install build-essential cmake git libmosquitto-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_TESTING=OFF
cmake --build build --parallel 1
```

The first command installs the compiler and build dependencies.
`-S .` selects the source directory, `-B build` selects the build directory,
`MinSizeRel` optimizes for size, and `BUILD_TESTING=OFF` omits test fixtures.
`--parallel 1` limits memory use on the original Pi Zero W. CMake fetches
the pinned ArduinoJson and cpp-httplib dependencies. For offline builds,
set `FETCHCONTENT_SOURCE_DIR_ARDUINOJSON` and
`FETCHCONTENT_SOURCE_DIR_HTTPLIB` to local copies of those pins.

## Install the service and pair one light

```sh
sudo useradd --system --user-group --shell /usr/sbin/nologin brmesh-hub
sudo install -s -m 0755 build/brmesh-hub-linux /usr/local/bin/brmesh-hub-linux
sudo install -m 0644 linux/brmesh-hub.service /etc/systemd/system/brmesh-hub.service
sudo systemctl daemon-reload
sudo systemctl enable --now brmesh-hub.service
```

Create the service account only if it does not already exist. `install -s`
strips debug symbols, which roughly halves the installed binary. The unit
creates its private state directory under `/var/lib/brmesh-hub` and grants
the service the Bluetooth capabilities it needs. A state directory from
an earlier manual installation must be owned by the service account and
remain private. The hub generates and saves a mesh key on first launch.

The hub powers the Bluetooth adapter up itself, so `bluetoothd` is
optional. If nothing else on the Pi uses Bluetooth, disabling it saves a
few MB of RAM and removes a second scanner that can change the adapter's
scan settings: `sudo systemctl disable --now bluetooth`. Leave
`hciuart.service` enabled; it attaches the Zero W's built-in adapter.

If the Bluetooth adapter is not ready, use `hciconfig` or, with bluetoothd
running, `bluetoothctl show` to check whether it is powered on. Fix any
radio software block on the Pi before pairing. Do not run a second Bluetooth scanner or advertiser on the same
adapter while the hub is running. Use `journalctl -u brmesh-hub.service`
for service and Bluetooth diagnostics.

Experimental: `--hci-filter` in `ExecStart` attaches a small filter to the
Bluetooth socket so the kernel drops advertisements from other devices
(phones, TVs, beacons) before they wake the hub, which saves CPU in a busy
radio environment. It only passes BRMesh frames whose manufacturer data
comes first or right after the flags, so it is off by default until it has
been checked on a Zero W with scan, pairing and normal commands. If you try
it, check the journal for `kernel filter not attached`, and remove the
option if a light stops showing up.

The management page listens on Pi loopback only by design. For example, from
a client with SSH access, open a local tunnel:

```sh
ssh -N -L 127.0.0.1:8765:127.0.0.1:8765 pi-user@192.0.2.10
```

Replace the example login and address with the Pi's actual SSH details.
`-N` opens no remote shell and `-L` forwards local port 8765 to the Pi's
loopback port 8765. Open <http://127.0.0.1:8765> on the client. Do not expose
the hub port to an untrusted network; there is no application login.

Use **Scan for lights**, power on one test light while scanning, and then
use **Add** to pair it. Verify that on and off work and that the light
remains listed after a service restart. Leave Auto Add off during this
first test. Pairing and control do not require a phone app.

## Home Assistant MQTT

Use the hub's **Settings → MQTT** card with a dedicated login on a private
broker. The MQTT transport uses plain MQTT, not MQTT over TLS. Keep the
broker on a trusted network and configure the discovery prefix to match
Home Assistant. Verify a test entity against the physical light; the
hub UI reports the last requested state, not lamp telemetry.

## Development tests

Build with `-DBUILD_TESTING=ON` and run:

```sh
ctest --test-dir build --output-on-failure
```

The suite covers the upstream FastCon vectors, Bluetooth command deadline
arithmetic, and the hub HTTP routes with a simulated radio. With Python 3,
Mosquitto, `mosquitto_pub`, and `mosquitto_sub` installed and found by CMake,
it also exercises discovery, one-save startup recovery, broker restart, and
reconnection using the saved settings.
