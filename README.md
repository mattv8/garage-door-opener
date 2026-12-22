<div align="center" id="readme-header">
  <h1>Garage Door Opener Controller</h1>
  <p>Control the door, light and remote lockout from Home Assistant.<br />
    A TinyPICO pulses three isolated switches over local MQTT. No cloud account required.</p>
  <p>
    <a href="https://github.com/mattv8/garage-door-opener/actions/workflows/ci.yml"><img src="https://github.com/mattv8/garage-door-opener/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI" /></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="License: MIT" /></a>
  </p>
  <p>
    <a href="#safety">Safety</a> ·
    <a href="#bill-of-materials">Parts</a> ·
    <a href="docs/schematic.svg">Schematic</a> ·
    <a href="#install">Install</a> ·
    <a href="#home-assistant">Home Assistant</a> ·
    <a href="#garage-dashboard">Dashboard</a> ·
    <a href="#updates">Updates</a> ·
    <a href="#troubleshooting">Troubleshooting</a> ·
    <a href="CONTRIBUTING.md">Contributing</a>
  </p>
</div>

> **Line of sight only.** The controller presses wall buttons. It can't detect door position, people or obstacles.

## Safety

- Use a rated, continuous **20 V DC accessory output**, never the wall-control pair. Set the buck to **5.0 V** before connecting the TinyPICO.
- Disconnect mains, backup battery, external 5 V and USB before wiring. Preserve manual controls and all opener safety devices.
- **Remote lockout doesn't lock the door.** On a 78LM-style panel it disables handheld remotes. The wall button and controller still work.

## Bill of materials

- 1× TinyPICO (ESP32-PICO-D4) and 1× LM2596 buck converter
- 3× each: Panasonic AQY212EH PhotoMOS, 220 Ω series resistor, 10 kΩ pull-down

## Wiring

![TinyPICO garage controller schematic](docs/schematic.svg)

| Function | GPIO | Notes |
| --- | --- | --- |
| Door button | 25 | 250 ms pulse |
| Light button | 27 | 250 ms pulse |
| Lock button | 32 | 2200 ms pulse |

Leave GPIO 26 disconnected. Pulses are fixed, with a 2 s cooldown and a shared limit of six presses per minute. Busy presses are dropped.

[Original TinyPICO headers](https://github.com/tinypico/tinypico-hardware/tree/master/TinyPICO%20Release%20P3/Eagle), viewed from the component side with USB on the left:

```text
BAT GND 5V 3V3 4 14 15 27 26 25
23 19 18 5 22 21 32 33 RST GND
```

- **LM2596:** OUT+ → `5V`, OUT− → `GND`. Input and output share ground.
- **AQY212EH:** top view, dot at upper left: `1 4` / `2 3`. GPIO → 220 Ω → pin 1, GPIO → 10 kΩ → GND, pin 2 → GND.
- **Wall panel:** pins 3 and 4 across each button's two distinct contacts. Keep the three pairs separate, with no connection to controller ground.

## Install

**Fresh install only.** The merged USB image overwrites saved settings. For an existing controller, see [Home Assistant](#home-assistant) or [Updates](#updates).

Use USB power only, with the buck and wall panel disconnected. Extract the [v1.1.0 source archive](https://github.com/mattv8/garage-door-opener/releases/tag/v1.1.0) and put all four release assets beside `tools/`. From that directory on macOS or Linux:

```sh
python3.12 -m venv .venv
. .venv/bin/activate
pip install esptool==4.9.0 pyserial==3.5 "cryptography>=43"

PORT=/dev/cu.usbserial-XXXX  # Replace with your port
shasum -a 256 -c SHA256SUMS &&
  python -m esptool --chip esp32 --port "$PORT" write_flash 0x0 garage-controller-1.1.0-usb.bin &&
  python tools/provision.py --port "$PORT" --init-ota &&
  python tools/provision.py --port "$PORT" --status
```

Enter 2.4 GHz Wi-Fi credentials when prompted. Expect `connected: true`, `ota_healthy: true` and `mqtt: false`. Use `--init-ota` only once. Back up the certificate and token in `~/.config/garage-door-opener/` securely.

## Home Assistant

Use **one TinyPICO per broker** (fixed client ID and topics). Home Assistant and the board use separate accounts on that broker.

### 1. Prepare the broker

Existing broker? Check its TLS listener and [access rules](CONTRIBUTING.md#mqtt-broker-rules), then [verify permissions](#verify-broker-permissions-after-restart). **Reject retained commands at the broker** but allow retained discovery and availability. MQTT 3.1.1 strips the retain flag on live delivery, so topic-only ACLs aren't enough.

Use a LAN hostname matching the broker certificate's DNS SAN. The tested fixed IP appeared in **both IP and DNS SANs**. IP-only SANs are unverified. Keep the issuing CA's public PEM file for provisioning.

<details>
<summary>New broker: EMQX on Home Assistant OS (settings and ACL)</summary>

1. Install the [EMQX app](https://github.com/hassio-addons/app-emqx/blob/main/emqx/DOCS.md) under **Settings → Apps**. Restrict host access to your setup computer. Apply the YAML below **before starting**, then start EMQX and change the admin password.
2. **Access Control → Authentication:** built-in database, username/password. Create `garage_ha` and `garage_board` with distinct passwords and no superuser rights.
3. **Authorization:** replace the dedicated broker's default file rules with the ACL below. Keep the retained-command denial first.
4. Add a separate SSL listener named `garage` on the host's stable LAN address, port `8883`, with TLS 1.2, server certificate and private key. Enable **Start on boot**, restart and verify settings.

**App configuration YAML** (loopback TCP only until you add `garage`). Keep secrets out of `env_vars`; the app logs them.

```yaml
env_vars:
  - name: EMQX_LISTENERS__TCP__DEFAULT__BIND
    value: '"127.0.0.1:1883"'
  - name: EMQX_LISTENERS__SSL__DEFAULT__ENABLE
    value: "false"
  - name: EMQX_LISTENERS__WS__DEFAULT__ENABLE
    value: "false"
  - name: EMQX_LISTENERS__WSS__DEFAULT__ENABLE
    value: "false"
  - name: EMQX_AUTHORIZATION__NO_MATCH
    value: deny
  - name: EMQX_AUTHORIZATION__CACHE__ENABLE
    value: "false"
```

**EMQX file ACL**

```erlang
{deny, all, {publish, [{retain, true}]}, ["garage/controller/command/#"]}.
{allow, {username, "garage_board"}, subscribe, [{eq, "garage/controller/command/+"}, "homeassistant/status"]}.
{allow, {username, "garage_board"}, publish, [
  "garage/controller/availability", "garage/controller/diagnostics/+",
  "garage/controller/event/press", "garage/controller/update/+/state",
  "homeassistant/button/garage_controller_door/config",
  "homeassistant/button/garage_controller_light/config",
  "homeassistant/button/garage_controller_lock/config",
  "homeassistant/sensor/garage_controller_rssi/config",
  "homeassistant/sensor/garage_controller_ip/config",
  "homeassistant/sensor/garage_controller_uptime/config",
  "homeassistant/sensor/garage_controller_firmware/config",
  "homeassistant/sensor/garage_controller_reset_reason/config",
  "homeassistant/update/garage_controller_firmware/config"]}.
{allow, {username, "garage_ha"}, subscribe, ["homeassistant/#", "garage/controller/diagnostics/+",
  "garage/controller/availability", "garage/controller/update/+/state", "garage/controller/event/press"]}.
{allow, {username, "garage_ha"}, publish, ["homeassistant/status"]}.
{allow, {username, "garage_ha"}, {publish, [{retain, false}]}, ["garage/controller/command/door",
  "garage/controller/command/light", "garage/controller/command/lock", "garage/controller/command/update"]}.
{deny, all}.
```

</details>

#### Verify broker permissions after restart

With the board offline and unwired, use an MQTT 5 client over TLS. Publish `INERT_POLICY_CHECK` at QoS 1 to `garage/controller/command/` plus each suffix: `door`, `light`, `lock`, `update`. For each topic, check PUBACK with both accounts and Retain off and on:

| Account | Retain off | Retain on |
| --- | --- | --- |
| `garage_ha` | Success (0) or No matching subscribers (16) | Not authorized (135) |
| `garage_board` | Not authorized (135) | Not authorized (135) |

If any result differs, fix the ACL, clear retained commands and retest before connecting the board.

### 2. Connect Home Assistant

**Settings → Devices & services → Add integration → [MQTT](https://www.home-assistant.io/integrations/mqtt/) → Existing broker**. For EMQX on the same HAOS host use `127.0.0.1:1883`, account `garage_ha`, discovery prefix `homeassistant`.

### 3. Connect the TinyPICO

Over USB, use the broker's LAN hostname, not `127.0.0.1` or the Home Assistant URL:

```sh
BROKER=mqtt.example.org
CA=broker-ca.pem
python tools/provision.py --port "$PORT" --mqtt "$BROKER" --ca "$CA"
python tools/provision.py --port "$PORT" --status
```

Re-enter Wi-Fi credentials, then the `garage_board` login. Omit `--init-ota` to preserve update credentials. `MQTT_PORT` defaults to `8883`. MQTT requires clock sync; on an isolated LAN add `--ntp <local-server>`.

Provisioning confirms Wi-Fi only. After startup, `--status` should show `connected`, `mqtt`, `ota_healthy` and `relay_ready` all `true`. Look for nine entities under **MQTT → Garage controller**.

### Garage dashboard

Create **Garage** under **Settings → Dashboards**. Substitute your discovered entity IDs below.

1. **Markdown** card for MQTT availability. Power loss can take several minutes to register.

   ```jinja
   {% if has_value('sensor.garage_controller_garage_firmware') %}
   🟢 **Controller online**
   {% else %}
   🔴 **Controller offline** · Controls unavailable.
   {% endif %}
   ```

2. **Door button** card:

   ```yaml
   type: button
   name: Press door button
   entity: button.garage_controller_garage_door
   show_state: false
   tap_action:
     action: perform-action
     perform_action: button.press
     target:
       entity_id: button.garage_controller_garage_door
     confirmation:
       text: The door may move or stop. Is the doorway clear and in sight?
   hold_action:
     action: none
   double_tap_action:
     action: none
   ```

3. Duplicate for **Light** and **Remote lockout**, changing **both** `entity` and `target.entity_id`. Keep confirmation for lockout and check the panel LED. Hide all buttons when the firmware sensor is `unknown` or `unavailable`.
4. Add a firmware update **Tile** and an **Entities** card for RSSI, uptime, firmware, IP and reset code.

### Test before wiring

Listen to `garage/controller/event/press`. Cancel a door press (no event), then press each button 5 s apart. Expect `door`, `light`, `lock`. These confirm firmware acceptance only. Verify each output with the opener disconnected.

**Disconnect USB, mains, backup battery and external 5 V** before [wiring](#wiring). Leave USB disconnected on buck power. After reconnecting, test manual and dashboard buttons with the door in sight.

## Updates

Both methods require a newer version and verify the signed manifest and image SHA-256 before rebooting.

### Local upload

Verify `firmware.bin` and `firmware.bin.manifest.json` against the [release](https://github.com/mattv8/garage-door-opener/releases) `SHA256SUMS`. Keep both files together. Use the `tools/` from the same release's source archive as the image, not the one on `main`. The board needs no internet access.

```sh
python tools/upload_ota.py firmware.bin --host garage-controller.local
```

**On 1.0.0?** Upload 1.1.0 this way to enable Home Assistant updates.

### Home Assistant update (1.1.0 and later)

With internet access, the board checks GitHub about every six hours. Downloads start only when you press **Install**. Busy requests aren't queued.

### Rollback

If a new image resets before confirmation or fails its startup checks for two minutes, the bootloader restores the previous image. Check `--status` for `version` and `ota_pending`.

## Verified so far

- **TinyPICO rev 1, 4 MB:** USB flash, Wi-Fi reconnect, signed local OTA through 1.1.0, auth and tamper rejection, interrupted upload recovery and rollback.
- **HAOS + EMQX:** nine entities, retained-command rejection, three button acknowledgments and door cancellation.
- **Untested:** physical wall-panel operation and installs initiated from Home Assistant.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Serial port not found | Use a data-capable USB cable. Run `python -m serial.tools.list_ports`. |
| `shasum -c` fails | Download the file again from the same release. Do not flash it. |
| Wi-Fi did not connect | Check the SSID, password and 2.4 GHz band. Run `--status`. |
| First OTA setup timed out | Keep `cert.pending` and `token.pending` beside the current pair in `~/.config/garage-door-opener/`. Check which certificate the board serves before retrying `--init-ota`. |
| `garage-controller.local` does not resolve | Find the IPv4 address with `--status`, then run `python tools/upload_ota.py firmware.bin --address <ipv4>`. The certificate is still checked against `garage-controller.local`. |
| Update install refused | A press or pulse is in progress, or another update is running. Wait, then press **Install** again. |
| Update rejected with 401 | The token does not match the device. Check `~/.config/garage-door-opener/token`. |
| Update rejected with 400 `Invalid manifest` | Use the manifest from the same release as the image. |
| Update rejected with 409 | Wait for the pulse, maintenance or startup verification to finish, then retry. |
| Button press refused | A pulse or cooldown is active, or the six-per-minute limit was reached. Wait a few seconds. |
| Wi-Fi connected, `mqtt` is false | Check clock sync, broker address, TLS port, certificate name, CA file and board login. |
| `mqtt` is true, no buttons | Confirm Home Assistant uses the same broker, discovery is enabled and the broker allows the [discovery topics](CONTRIBUTING.md#mqtt-broker-rules). |

## Limitations

- **Certificate expiry may not be enforced on the controller.** The pinned ESP32 Arduino build may accept an expired broker certificate, so renew broker certificates on schedule. The uploader checks the controller's certificate, including its expiry.

## Contributing and security

Developer setup, checks, firmware build and flashing from source, signing, the USB protocol, and MQTT access rules are in [CONTRIBUTING.md](CONTRIBUTING.md). Report vulnerabilities as described in [SECURITY.md](SECURITY.md).

## License

Released under the [MIT License](LICENSE). Copyright (c) 2026-present mattv8.
