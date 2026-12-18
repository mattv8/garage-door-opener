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
    <a href="#updates">Updates</a> ·
    <a href="#home-assistant">Home Assistant</a> ·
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

- Disconnect the mains, backup battery, and any external 5 V supply, as described under [Safety](#safety).
- You need Python 3.12 and the [release files](https://github.com/mattv8/garage-door-opener/releases): `garage-controller-<version>-usb.bin`, `firmware.bin`, `firmware.bin.manifest.json`, and `SHA256SUMS`, all from the same release.

### 1. Verify the release files

Put all four files in one folder, then check them:

```sh
shasum -a 256 -c SHA256SUMS
```

Every line must report `OK`. Do not flash a file that fails.

### 2. Create a Python environment

```sh
python3.12 -m venv .venv
. .venv/bin/activate
pip install esptool==4.9.0 pyserial==3.5 "cryptography>=43"
```

### 3. Flash the USB image

Connect the TinyPICO to your computer over USB. Find its serial port, for example `/dev/cu.usbserial-XXXX` on macOS. Then write the merged image at offset 0:

```sh
python -m esptool --chip esp32 --port <serial-port> write_flash 0x0 garage-controller-<version>-usb.bin
```

Use this only for a fresh install. The merged image overwrites saved Wi-Fi and update settings. Provision the device again afterward.

### 4. Provision over USB

Get the `tools/` folder from the repository at the same release tag. From the folder that contains `tools/`, run:

```sh
python tools/provision.py --port <serial-port> --init-ota
```

`--init-ota` creates the device's update certificate and token. Use it on the first provisioning only. The command asks for your Wi-Fi SSID and password, or reads `WIFI_SSID` and `WIFI_PASSWORD` if they are set. It exits with an error if Wi-Fi does not connect within a minute. It never prints the SSID or password.

Check the device at any time:

```sh
python tools/provision.py --port <serial-port> --status
```

Optional settings:

- **MQTT** (Home Assistant): add `--mqtt <broker-host> --ca <ca.pem>`. The command asks for the MQTT user and password, or reads `MQTT_USER` and `MQTT_PASSWORD`. `MQTT_PORT` defaults to 8883.
- **Local time server**: add `--ntp <server>`. Without internet access, set this to a time server on your network. The MQTT connection starts only after the clock is set, so offline installs need it.

Adding or changing MQTT or NTP settings does not change the update certificate or token. Omit `--init-ota` for those changes.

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

## Home Assistant

Connect Home Assistant's MQTT integration to the same broker. The controller publishes discovery messages, so the buttons and diagnostics appear without manual configuration.

- Buttons: door, light, and lock, each sending a press.
- Diagnostics: signal strength, uptime, firmware version, IP address, and reset reason.
- Availability: the controller reports online or offline.
- Update (1.1.0 and later): the installed and latest version. Installing happens only when you press **Install**. See [Updates](#home-assistant-update-110-and-later).

Use one controller per MQTT broker. Topic names and the client ID are fixed, so a second controller would conflict with the first.

**Before you connect the opener to MQTT, configure your broker to refuse retained messages on `garage/controller/command/#`.** A retained command message can be delivered to the controller later, and a live retained publication arrives without the retain flag, so the controller cannot tell it apart from an ordinary press. A normal topic access rule does not prevent retained writes. Your broker must reject them. Details and the rest of the broker rules are in [CONTRIBUTING.md](CONTRIBUTING.md#mqtt-broker-rules).

## Verified so far

Reported by the maintainer from bench testing. These are not claims about every installation:

- A real TinyPICO (ESP32-PICO-D4, rev 1, 4 MB) was flashed over USB.
- Wi-Fi provisioning and a signed OTA update to 1.0.0 were verified. The board confirmed the image and reconnected after a hardware reset.
- The controller rejected an unauthenticated request and a tampered manifest. An interrupted upload left the running image bootable.
- Resetting a signed test image before confirmation restored the previous version and Wi-Fi connectivity.

Still pending:

- Physical relay operation on the opener's wall-panel pads.
- Home Assistant discovery and button control.
- The Home Assistant update entity and installs from GitHub releases (1.1.0).

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Serial port not found | Use a data-capable USB cable and run `python -m serial.tools.list_ports`. |
| `shasum -c` fails | Download the file again from the same release. Do not flash it. |
| Provisioning says Wi-Fi did not connect | Confirm the SSID and password, and that the network is 2.4 GHz. Run `--status` for the device's state. |
| `garage-controller.local` does not resolve | Find the controller's IPv4 address with `--status`, then run `python tools/upload_ota.py firmware.bin --address <ipv4>`. The connection still verifies the certificate against `garage-controller.local`, so the uploader does not skip the name check. |
| Update entity install refused | A button press or pulse is in progress, or another update is running. Wait, then press **Install** again. |
| Update rejected with 401 | The token file does not match the device. Re-check `~/.config/garage-door-opener/token`. |
| Update rejected with 400 `Invalid manifest` | Use the manifest from the same release as the image. Unsigned images are refused by design. |
| Update rejected with 409 | Wait for the active pulse, maintenance operation or startup verification to finish, then retry. |
| Button press refused | A pulse or cooldown is in progress, or the six-per-minute limit was reached. Wait a few seconds. |
| No Home Assistant buttons | Check the broker address, the CA file, and the MQTT user. See [CONTRIBUTING.md](CONTRIBUTING.md) for the topics. |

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
