# Contributing

Developer notes for the controller firmware and host tools. User setup is in [README.md](README.md).

## Setup

Requirements: Python 3.12, a C++17 compiler (`clang++` or `g++`), and PlatformIO 6.1.18 for target builds.

```sh
python3.12 -m venv .venv
. .venv/bin/activate
pip install -r requirements.txt
```

## Layout

| Path | Contents |
| --- | --- |
| `src/control/` | Relay pulse timing, inhibition, cooldown, rate limit |
| `src/config/` | Device configuration and the USB provisioning protocol |
| `src/network/` | Wi-Fi, mDNS, NTP, MQTT, Home Assistant discovery |
| `src/ota/` | HTTPS update endpoint, manifest verification, flash writes |
| `src/boot_health.h`, `src/main.cpp` | Boot sequence, health gating, rollback confirmation |
| `include/` | `firmware_version.h`, release public key (`ota_public_key.h`) |
| `test/test_*/` | Standalone native tests, one `main` per directory |
| `tools/` | `provision.py`, `sign_firmware.py`, `upload_ota.py`, `test_host.sh` |
| `tests/` | Python `unittest` tests for the tools |
| `docs/` | Schematic |

## Checks

```sh
pio run -e tinypico          # target firmware build
bash tools/test_host.sh      # native C++ tests, one program per test/test_*/
python -m unittest discover -s tests
```

Run the Python tests from the repository root. Native tests compile with `-std=c++17 -Wall -Wextra -Werror`, so keep the code warning-free. Native tests include only pure logic. Hardware timing, Wi-Fi, TLS, and flash behaviour need a device; say what you verified on hardware in the pull request.

## Build and flash from source

Build the target firmware:

```sh
pio run -e tinypico
```

Outputs are in `.pio/build/tinypico/`: `firmware.bin` (application), `bootloader.bin`, and `partitions.bin`.

Flash over USB while the opener is disconnected from mains, its backup battery is disconnected, and no external 5 V supply is connected:

```sh
pio run -e tinypico -t upload --upload-port <serial-port>
```

A merged release image is built with `esptool` (`merge_bin`): `bootloader.bin` at `0x1000`, `partitions.bin` at `0x8000`, `boot_app0.bin` from the ESP32 Arduino SDK at `0xe000`, and `firmware.bin` at `0x10000`. Use the same esptool version as the release notes.

## Signing firmware

`tools/sign_firmware.py` signs an image for the OTA endpoint. Run it from the repository root.

```sh
python tools/sign_firmware.py .pio/build/tinypico/firmware.bin
```

- The version comes from `include/firmware_version.h` unless `--version` is given.
- The image must contain exactly one marker, `garage-door-opener:firmware-version:<version>` followed by a NUL byte, matching the version being signed. The signer refuses images with a missing, mismatched, or repeated marker. The marker is compiled into the firmware, so this check catches a wrong-version build before signing.
- The key defaults to `~/.config/garage-door-opener/signing.pem`. It must be an unencrypted P-256 private key. Only sign with the key whose public half is compiled into `include/ota_public_key.h`.
- The output is `<image>.manifest.json` (for example `firmware.bin.manifest.json`), with target, version, size, SHA-256, and a base64 DER ECDSA-SHA256 signature.

Release files are the merged image, `firmware.bin`, `firmware.bin.manifest.json`, and `SHA256SUMS` (`shasum -a 256 *.bin *.json`). Do not publish local build output, keys, certificates, or tokens.

## USB provisioning protocol

`tools/provision.py` talks to the controller over its USB serial port at 115200 baud, using one JSON object per line.

- `{"command":"status"}` returns `connected`, `ip`, `version`, `mqtt`, `ota_pending`, `ota_healthy` and `relay_ready`.
- `{"command":"configure", ...}` applies groups that are present and preserves the others. Groups:
  - `wifi`: `ssid`, `password`
  - `mqtt`: `host`, `port`, `user`, `password`, `ca` (PEM)
  - `ntp`: server name
  - `ota`: `cert`, `key`, `token`. Sent only with `--init-ota`.

The device replies `ok` on success. Configuration is written only while relay outputs are inhibited, and the tool never prints secrets. Wi-Fi-only configuration is supported. The MQTT group is all-or-nothing.

`--init-ota` stages a new certificate and token and promotes them after the device acknowledges the write. A timeout leaves `cert.pending` and `token.pending` for recovery. Preserve both pairs until you identify which certificate the device serves. Run this only for first enrollment or deliberate rotation.

## OTA protocol

The controller serves `POST /update` over HTTPS on port 443.

Headers:

- `Authorization: Bearer <token>` (compared in constant time)
- `X-Version`, `X-SHA256`, `X-Signature` (base64 DER ECDSA over the manifest)
- `Content-Type: application/octet-stream`

Body: the raw `firmware.bin`.

The signed manifest text is `tinypico\n<version>\n<size>\n<sha256>\n`.

The controller:

1. Checks the token. Rejects with `401`.
2. Checks the manifest headers, the signature against the compiled-in public key, that the version is newer, and that the size fits the inactive partition. Rejects with `400 Invalid manifest`.
3. Refuses with `409` if another update is running, a relay is active, maintenance is locked, or the running image is pending verification. An already confirmed image can receive updates even if the broker is down.
4. Writes the body to the inactive partition, computes SHA-256 while writing, and compares it with the signed digest. A mismatch, a timeout (120 s), or a write error rejects with `400 Firmware verification failed`.
5. Selects the inactive partition for boot only after the digest matches, then restarts.

Relay outputs stay inhibited during the update and are released if it fails.

## MQTT broker rules

Set these before connecting the controller.

Connection:

- TLS on port 8883 (the default). The client ID is `garage_controller`, fixed. One controller per broker.
- The controller verifies the broker against your CA and its hostname. Expiry may not be enforced by the pinned build; see the README limitations.
- Last-will message on `garage/controller/availability`: `offline`.

Topics:

| Direction | Topic | Payload and retain |
| --- | --- | --- |
| Controller subscribes | `garage/controller/command/+` | `PRESS` only, QoS 0, never retained |
| Controller subscribes | `homeassistant/status` | Home Assistant online signal, republishes discovery |
| Controller publishes | `garage/controller/event/press` | Accepted press, not retained |
| Controller publishes | `garage/controller/availability` | `online` or `offline`, retained |
| Controller publishes | `garage/controller/diagnostics/{rssi,uptime,firmware,ip,reset_reason}` | Retained |
| Controller publishes | `homeassistant/button/garage_controller_{door,light,lock}/config` | Retained discovery |
| Controller publishes | `homeassistant/sensor/garage_controller_{rssi,uptime,firmware,ip,reset_reason}/config` | Retained discovery |
| Home Assistant publishes | `garage/controller/command/{door,light,lock}` | `PRESS` |

Command handling: the controller accepts only `PRESS` on the three command topics. It rejects retained, partial, or unrelated messages. Presses go through the relay controller's inhibit, cooldown, and six-per-minute rules. Accepted presses are published as events.

**Retained command messages.** MQTT 3.1.1 brokers deliver a newly published retained message to existing subscribers with the retain flag cleared. The controller cannot distinguish that from an ordinary live command. Replayed retained messages delivered on subscribe are rejected by the controller. Therefore:

- The broker must refuse retained publications to `garage/controller/command/#` for every client. Configure this on the broker before connecting the opener. Topic access rules alone are not enough: a permitted client can still publish with retain set, unless the broker rejects it.
- Apply the same rule to any bridge or automation that writes to those topics.

**Access rules.** Give the controller its own broker user, with:

- subscribe: `garage/controller/command/+`, `homeassistant/status`;
- publish: `garage/controller/availability`, `garage/controller/event/press`, `garage/controller/diagnostics/+` and the eight discovery topics `homeassistant/{button|sensor}/garage_controller_<name>/config` (expand the names from the table above; do not grant write access to commands).

Allow only Home Assistant to publish commands, and allow its normal birth message on `homeassistant/status`. It needs read access to discovery, availability and diagnostics. Apply the retained-command ban even to authorized publishers.

## Firmware behaviour notes

- Relay pulses: door, light, and lock are 250, 250, and 2200 ms on GPIO 25, 27, and 32. The relay controller starts inhibited, drives outputs low before first use, enforces a global 2-second cooldown after each pulse (measured conservatively from when the hardware starts), and a rolling limit of six accepted presses per 60 seconds. There is no queue. GPIO 26 is unused.
- MQTT starts only after the clock is set. Offline installs need a local `--ntp` server.
- The command and availability gates open 3 seconds after both subscriptions receive successful QoS 0 SUBACKs. Refused or unexpected SUBACK payloads do not count.
- Boot confirmation: a pending image stays inhibited until validated; a 120-second deadline triggers rollback. Test rollback by resetting a candidate before confirmation and checking the previous version over USB.

## Guidelines

- Follow the existing style in each directory. Keep changes small and scoped to one concern.
- Keep the relay outputs safe: start inhibited, drive low before use, fail closed.
- Never log, print, or commit Wi-Fi passwords, MQTT credentials, TLS private keys, OTA tokens, or signing keys.
- Keep generated artifacts out of git: `.pio/`, `*.bin`, certificates, tokens, and keys are ignored by `.gitignore`.

## Pull requests

- Open pull requests against `main`. Describe the change, the checks you ran, and any hardware you tested on.
- CI must pass. The required `gate` job reports the build and test result.
- Pull requests from forks do not receive secrets. Do not add steps that need signing keys or credentials to the pull request workflow.
- `.github/CODEOWNERS` assigns every path to `@mattv8`.

Security reports follow [SECURITY.md](SECURITY.md).
