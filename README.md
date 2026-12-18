<div align="center" id="readme-header">
  <h1>Garage Door Opener Controller</h1>
  <p><strong>Wi-Fi and Home Assistant buttons for a garage door opener, built on a TinyPICO.</strong></p>
  <p>
    Presses the door, light, and lock buttons on your wall panel from Home Assistant over your own MQTT broker.<br />
    Updates over your local network, with optional GitHub release checks. No cloud account.
  </p>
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

> **Supervised use only.** Use this controller only where you can see the door and the opener while it moves. It presses wall-panel switch pads. It does not sense the door, obstacles, or whether anyone is nearby.

## What it does

- **Three momentary presses.** Door, light, and lock. Each press is a short relay pulse across the wall-panel switch pads for that button.
- **Home Assistant buttons.** Discovered automatically over MQTT, with diagnostic sensors for Wi-Fi signal, uptime, firmware version, IP address, and reset reason.
- **Local network.** Wi-Fi works without internet access. MQTT uses TLS with a CA you supply.

## Safety

- **Power:** use a continuous, rated 20 V DC accessory output. A voltage reading on the wall-control pair does not establish that it can supply power. Do not use that pair. Set the buck output to 5.0 V before connecting the TinyPICO.
- **Disconnect before working on the board:** turn off the opener's mains, disconnect the backup battery, and unplug any external 5 V supply. Power the TinyPICO only from your computer's USB cable while you flash or provision it.
- **Lockout is not a physical lock.** On a 78LM-style panel it disables handheld remotes. The wall button and this controller can still move the door.
- **Line of sight.** Operate the door, light, and lock buttons only while someone can see the door and the opener.
- **Limits:** a press is refused while a pulse or cooldown is in progress, and no presses are queued. The controller accepts at most six presses per minute across all buttons. Pulse lengths are fixed: door 250 ms, light 250 ms, lock 2200 ms, followed by a 2-second cooldown.
- Check the outputs with the opener disconnected before connecting the wall panel. Preserve the manual buttons and the opener's safety equipment.

## Bill of materials

| Qty | Part | Purpose |
| --- | --- | --- |
| 1 | TinyPICO (ESP32-PICO-D4) | Controller |
| 1 | LM2596 5 V buck module | Steps the 20 V accessory supply down to 5 V |
| 3 | AQY212EH PhotoMOS relay | Switches the wall-panel pads, one per button |
| 3 | 220 Ω resistor | Series resistor, GPIO to relay pin 1 |
| 3 | 10 kΩ resistor | Pull-down, GPIO to GND |
| 1 | Constant 20 V accessory DC supply | Existing opener accessory output, not the wall-control pair |
| — | Wire, connectors, enclosure | As needed for your installation |

## Wiring

![TinyPICO garage controller schematic](docs/schematic.svg)

| Function | GPIO | Notes |
| --- | --- | --- |
| Door button | 25 | 250 ms pulse |
| Light button | 27 | 250 ms pulse |
| Lock button | 32 | 2200 ms pulse |

GPIO 26 is not used. Leave it unconnected.

[Original TinyPICO headers](https://github.com/tinypico/tinypico-hardware/tree/master/TinyPICO%20Release%20P3/Eagle), viewed from the component side with USB on the left:

```text
BAT GND 5V 3V3 4 14 15 27 26 25
23 19 18 5 22 21 32 33 RST GND
```

Connect buck OUT+ to `5V` and OUT− to `GND`. The LM2596 shares input and output ground. For each AQY212EH, the dot marks pin 1. Viewed from above with the dot at top left, the rows are `1 4` and `2 3`. Pin 2 goes to controller GND. Wire pins 3 and 4 across the two distinct contacts of the corresponding wall-panel button. Keep each pair separate and do not add a ground wire to the contacts.

## Install

### Before you start

**Start on the bench.** Leave the wall-panel contacts and buck converter disconnected. Use USB power only. If the board already runs this firmware, skip flashing and go to [Home Assistant](#home-assistant) or [Updates](#updates).

You need Python 3.12, a USB data cable and a 2.4 GHz Wi-Fi network. The commands below use a macOS or Linux shell and [release 1.1.0](https://github.com/mattv8/garage-door-opener/releases/tag/v1.1.0) as an example.

### 1. Verify the release files

Extract **Source code (zip)** from the release. Put `garage-controller-1.1.0-usb.bin`, `firmware.bin`, `firmware.bin.manifest.json` and `SHA256SUMS` from that same release beside the extracted `tools/` directory. Run all commands from that directory's parent:

```sh
shasum -a 256 -c SHA256SUMS
```

Every line must report `OK`. Do not flash a file that fails.

### 2. Create a Python environment

```sh
python3.12 -m venv .venv
. .venv/bin/activate
pip install esptool==4.9.0 pyserial==3.5 "cryptography>=43"
python -m serial.tools.list_ports
```

### 3. Flash the USB image

Connect the TinyPICO and run `python -m serial.tools.list_ports` again. Set `PORT` to the new port in the list. Close any serial monitor first.

**Fresh installs only:** writing the merged USB image at offset 0 overwrites saved Wi-Fi, MQTT and update settings. For a different release, substitute its USB filename.

```sh
PORT=/dev/cu.usbserial-XXXX  # Replace with your port
python -m esptool --chip esp32 --port "$PORT" write_flash 0x0 garage-controller-1.1.0-usb.bin
```

### 4. Connect Wi-Fi and enable local updates

```sh
python tools/provision.py --port "$PORT" --init-ota
python tools/provision.py --port "$PORT" --status
```

`--init-ota` creates the device's update certificate and token. Use it on the first provisioning only. The command asks for your Wi-Fi SSID and password, or reads `WIFI_SSID` and `WIFI_PASSWORD` if they are set. It exits with an error if Wi-Fi does not connect within a minute. It never prints the SSID or password.

Look for `connected: true`, an IP address, the expected `version` and `ota_healthy: true`. At this stage `mqtt: false` is normal. Keep the update certificate and token in `~/.config/garage-door-opener/` private and backed up.

## Home Assistant

Home Assistant and the TinyPICO need accounts on the **same MQTT broker**. The controller connects directly to the broker, not to the Home Assistant web URL. Use one controller per broker because the MQTT topics and client ID are fixed.

### 1. Prepare the broker

If you have a broker, check its TLS listener and [access rules](CONTRIBUTING.md#mqtt-broker-rules) before continuing. If you use Home Assistant OS without a broker, the following setup worked with the [EMQX community app](https://github.com/hassio-addons/app-emqx/blob/main/emqx/DOCS.md).

1. Give the Home Assistant host a stable LAN address. In **Settings → Apps**, install **EMQX**. Before starting it, restrict access to the host to your setup computer and add the [listener settings below](#emqx-startup-settings). Start the app, open its web UI and change the default administrator password.
2. Under **Access Control → Authentication**, enable password authentication with the built-in database and username as the user ID. Create two non-superuser accounts with different passwords: `garage_ha` for Home Assistant and `garage_board` for the controller.
3. Under **Authorization**, set unmatched requests to **Deny** and disable the authorization cache. Apply the file rules below on a dedicated broker. On a shared broker, adapt the rules without replacing other clients' permissions.
4. For the board, create a **new** SSL listener named `garage` on the LAN address, port `8883`, with TLS 1.2 support. Install the broker's server certificate and private key. Prefer a hostname that resolves on your LAN and appears in the certificate's DNS subject alternative names (SANs). The bench setup used a fixed IP listed as **both an IP SAN and a DNS SAN**. An IP SAN alone hasn't been verified with this firmware. Keep the issuing CA's **public PEM certificate** on your provisioning computer. Enable **Start on boot** and verify the settings survive an app restart.

**Block retained commands before connecting the board.** A retained publication can reach a live MQTT 3.1.1 subscriber without the retain flag. A topic-only rule cannot distinguish it from a normal press. Keep retained messages enabled for discovery and availability.

#### EMQX startup settings

In the EMQX app's **Configuration** tab, use the YAML editor for this dedicated broker. These settings keep plain MQTT on the HAOS host and disable the default external listeners. The new `garage` listener is separate. Keep passwords and private keys out of `env_vars`: the app logs these values.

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

<details>
<summary>EMQX file authorization rules for a dedicated garage broker</summary>

Use the account names above or change them throughout. Replace the default allow rules. Order matters: the retained-command denial comes first.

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

Keep the board disconnected from MQTT and the opener unwired. Use an MQTT 5 client that shows PUBACK reason codes. Connect over TLS with each account in turn. Publish only `INERT_POLICY_CHECK` at QoS 1 to each of `garage/controller/command/door`, `garage/controller/command/light`, `garage/controller/command/lock` and `garage/controller/command/update`. Repeat with **Retain** off and on.

| Account | Retain off | Retain on |
| --- | --- | --- |
| `garage_ha` | Success (0) or No matching subscribers (16) | Not authorized (135) |
| `garage_board` | Not authorized (135) | Not authorized (135) |

Check the broker's response, not just the absence of a press. If a result differs, stop, correct the rules and remove any retained command messages in the broker UI before retesting. Connect the board only after all checks pass.

### 2. Connect Home Assistant

In **Settings → Devices & services → Add integration**, choose [MQTT](https://www.home-assistant.io/integrations/mqtt/) and connect to an existing broker. For the HAOS setup above, enter `127.0.0.1`, port `1883` and the `garage_ha` credentials. Leave discovery enabled with the default `homeassistant` prefix. If MQTT is already configured, use its broker rather than adding another.

### 3. Connect the TinyPICO

With the board still on USB, set `PORT` as in the install steps. Replace the example values with the broker name from [the TLS setup](#1-prepare-the-broker) and the path to the CA certificate. Omit the URL scheme and port. **Do not use `127.0.0.1` on the board.**

```sh
BROKER=mqtt.example.org
CA=broker-ca.pem
python tools/provision.py --port "$PORT" --mqtt "$BROKER" --ca "$CA"
python tools/provision.py --port "$PORT" --status
```

Re-enter the Wi-Fi credentials when prompted, then use the `garage_board` account. The tool also accepts `MQTT_USER` and `MQTT_PASSWORD` from the environment. Omit `--init-ota` to preserve the update credentials. For a different TLS port, set `MQTT_PORT` (default `8883`). On an isolated LAN, add `--ntp` followed by your local time server to the provisioning command. MQTT waits for the clock to synchronize.

The provisioning message confirms **Wi-Fi only**. Run `--status` again after startup and check that `connected`, `mqtt`, `ota_healthy` and `relay_ready` are all `true`. In **Settings → Devices & services → MQTT**, open **Garage controller**. Firmware 1.1.0 exposes nine entities: three buttons, five diagnostic sensors and a firmware update.

### Garage dashboard

In **Settings → Dashboards**, create a dashboard named **Garage** and show it in the sidebar. MQTT creates the entities; you choose the cards. Use your actual entity IDs from the device page in place of the examples.

1. Add a **Markdown** card for availability. The firmware sensor becomes unavailable when the broker reports the controller offline. This can take several minutes after power loss. The indicator reports connectivity, not door position.

   ```jinja
   {% if has_value('sensor.garage_controller_garage_firmware') %}
   🟢 **Controller online**
   {% else %}
   🔴 **Controller offline** · Controls unavailable.
   {% endif %}
   ```

2. Add a **Button** card for the door. In the card's code editor, use:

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

3. Duplicate the card for **Toggle light** and **Remote lockout**. Change **both** `entity` and `target.entity_id` on each copy before testing. Keep a confirmation for remote lockout and check the wall panel LED for the result. In each card's **Visibility** settings, hide it when the firmware sensor is `unknown` or `unavailable`.
4. Add a **Tile** for the firmware update entity and an **Entities** card for Wi-Fi signal, uptime, firmware, IP address and last reset code.

### Test before wiring

Leave the opener disconnected. In the MQTT integration, listen to `garage/controller/event/press`. Cancel a door confirmation and check that no event arrives. Then press each button once, waiting at least five seconds between presses. Expect `door`, `light` and `lock` respectively. These events confirm the firmware accepted each command, not that the physical contacts closed.

Verify each isolated output on the bench. Before touching the wall-panel wiring, **disconnect USB, opener mains, the backup battery and any external 5 V supply**. Follow [Safety](#safety) and [Wiring](#wiring). Leave USB disconnected when powering the board from the buck converter. Restore power and confirm the controller reconnects before testing the manual and dashboard buttons with the door in sight.

## Updates

There are two ways to update the controller. Both use the same signed manifest and image checks, described below.

### Local upload

This method always works, with or without internet access. Download `firmware.bin` and `firmware.bin.manifest.json` from the [release](https://github.com/mattv8/garage-door-opener/releases), and check them against `SHA256SUMS`. Then, with the device on your network, run from the folder that contains `tools/`:

```sh
python tools/upload_ota.py firmware.bin --host garage-controller.local
```

The uploader uses `firmware.bin.manifest.json` automatically when it is next to the image. It reads the update certificate and token that provisioning saved in `~/.config/garage-door-opener/`.

The device accepts only images whose signed manifest matches the project's release key. It checks the image's SHA-256 against the signed manifest after writing the image to the inactive partition and before it selects that partition for boot. It then restarts. Unsigned or mismatched images are refused.

An accepted upload still needs to pass startup checks. If the new image resets before confirmation or fails its checks for two minutes, the bootloader restores the previous image. Check `--status` for the installed version and `ota_pending`.

### Home Assistant update (1.1.0 and later)

Firmware 1.1.0 adds a Home Assistant update entity to the controller's device. It shows the installed version and the latest release, with a link to its release notes.

- The controller checks GitHub for a new release after Wi-Fi connects and the clock is set, then about every six hours. A failed check is retried later.
- The controller never installs on its own. Press **Install** on the update entity to start an install.
- An install downloads the release for the version shown, from GitHub over HTTPS. It verifies that download against the signed manifest, installs it, and restarts. The install is refused while a button press or pulse is in progress, or while another update is running. Requests are not queued, so press **Install** again if it is refused.

The GitHub check needs internet access. Without it, the controller keeps working, and you can update it with the local upload.

### Bootstrapping from 1.0.0

Firmware 1.0.0 has no GitHub check and no Home Assistant update entity. Upgrade a 1.0.0 controller once with the local upload above, using the `firmware.bin` and manifest from the 1.1.0 release. Then the Home Assistant update entity is available. Updates still must have a higher version than the installed one.

## Verified so far

Reported by the maintainer from bench testing. These are not claims about every installation:

- A real TinyPICO (ESP32-PICO-D4, rev 1, 4 MB) was flashed over USB.
- Wi-Fi provisioning and a signed OTA update to 1.0.0 were verified. The board confirmed the image and reconnected after a hardware reset.
- The controller rejected an unauthenticated request and a tampered manifest. An interrupted upload left the running image bootable.
- Resetting a signed test image before confirmation restored the previous version and Wi-Fi connectivity.
- The board accepted the CI-signed 1.1.0 release over local HTTPS and reconnected after a reset.
- Home Assistant OS with EMQX discovered all nine entities. The broker rejected retained commands. The unwired board acknowledged all three dashboard buttons, and canceling the door confirmation sent no press.

Still pending:

- Physical relay operation on the opener's wall-panel pads.
- Initiating a newer firmware install from Home Assistant and downloading it directly on the board.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Serial port not found | Use a data-capable USB cable and run `python -m serial.tools.list_ports`. |
| `shasum -c` fails | Download the file again from the same release. Do not flash it. |
| Provisioning says Wi-Fi did not connect | Confirm the SSID and password, and that the network is 2.4 GHz. Run `--status` for the device's state. |
| First OTA setup timed out | Keep any `cert.pending` and `token.pending` files alongside the current pair in `~/.config/garage-door-opener/`. Check which certificate the board serves before retrying `--init-ota`. |
| `garage-controller.local` does not resolve | Find the controller's IPv4 address with `--status`, then run `python tools/upload_ota.py firmware.bin --address <ipv4>`. The connection still verifies the certificate against `garage-controller.local`, so the uploader does not skip the name check. |
| Update entity install refused | A button press or pulse is in progress, or another update is running. Wait, then press **Install** again. |
| Update rejected with 401 | The token file does not match the device. Re-check `~/.config/garage-door-opener/token`. |
| Update rejected with 400 `Invalid manifest` | Use the manifest from the same release as the image. Unsigned images are refused by design. |
| Update rejected with 409 | Wait for the active pulse, maintenance operation or startup verification to finish, then retry. |
| Button press refused | A pulse or cooldown is in progress, or the six-per-minute limit was reached. Wait a few seconds. |
| Wi-Fi connected but `mqtt` is false | Check clock synchronization, the board's broker address, TLS port, certificate name, CA file and board login. |
| `mqtt` is true but no buttons appear | Confirm Home Assistant uses the same broker, discovery is enabled and the broker allows the [discovery topics](CONTRIBUTING.md#mqtt-broker-rules). |

## Limitations

- 2.4 GHz Wi-Fi only.
- No web interface. Configuration uses the USB tool.
- Pulse lengths are fixed in firmware.
- One controller per MQTT broker.
- Updates from GitHub need internet access and are never automatic. Local uploads work without internet access.
- **Certificate expiry may not be enforced on the controller.** The controller's MQTT TLS connection checks the broker certificate against your CA and the broker hostname. The pinned ESP32 Arduino build may not reject an expired broker certificate. Renew broker certificates on schedule regardless. The uploader checks the controller's certificate, including its expiry.
- Retained command messages can only be kept out by the broker. See [Home Assistant](#home-assistant).
- The opener's own safety features and wall control still apply. This controller does not sense the door.

## Contributing and security

Developer setup, checks, firmware build and flashing from source, signing, the USB protocol, and MQTT access rules are in [CONTRIBUTING.md](CONTRIBUTING.md). Report vulnerabilities as described in [SECURITY.md](SECURITY.md).

## License

Released under the [MIT License](LICENSE). Copyright (c) 2026-present mattv8.
