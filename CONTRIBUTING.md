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
| `src/ota/` | HTTPS update endpoint, GitHub release check and install, manifest verification, flash writes |
| `.github/workflows/` | `ci.yml` (pull requests and `main`), `release.yml` (version tags) |
| `src/boot_health.h`, `src/main.cpp` | Boot sequence, health gating, rollback confirmation |
| `include/` | `firmware_version.h`, `firmware_target.h`, release public key (`ota_public_key.h`) |
| `test/test_*/` | Standalone native tests, one `main` per directory |
| `tools/` | `provision.py`, `sign_firmware.py`, `upload_ota.py`, `package_release.py`, `test_host.sh` |
| `tests/` | Python `unittest` tests for the tools |
| `docs/` | Schematic |

## Targets

Each firmware environment in `platformio.ini` is a target. The environment's name is the target's update identity. Every environment is its own target, so a second environment for the same board, such as a debug build, has a different identity and does not accept the first one's updates. The build passes the name to the firmware as `FIRMWARE_TARGET` (`-DFIRMWARE_TARGET=\"$PIOENV\"`), and the name is compiled into the image. A build without `FIRMWARE_TARGET` does not compile.

The name controls three things:

- the first line of the signed manifest text, so a device accepts only a manifest signed for its own target (see [OTA protocol](#ota-protocol));
- the release asset names that a device downloads, `firmware-<target>.bin` and its manifest (see [GitHub release updates](#github-release-updates));
- the target marker that `tools/sign_firmware.py` and `tools/upload_ota.py` read from the image.

A target name is 1 to 31 characters from `a-z`, `0-9`, `-`, and `_`. The first and last characters are a letter or a digit. As a regular expression, the full name matches `[a-z0-9](?:[a-z0-9_-]{0,29}[a-z0-9])?`. The firmware, the signer, and the release packager all check this rule, and the build fails on a name outside it.

`default_envs` in `platformio.ini` lists the targets that CI builds and a release carries. It must include `tinypico`, because firmware 1.1.0 updates from that target's assets under the old names. The packager refuses a release without it.

To add a target:

1. Add an environment section that extends the TinyPICO environment and sets its own board:

   ```ini
   [env:<name>]
   extends = env:tinypico
   board = <board-id>
   ```

2. Add `<name>` to `default_envs`, separated by a comma and a space: `default_envs = tinypico, <name>`.

CI builds offline from the packages pinned in `tools/platformio-ci.lock`, so a board that needs a package outside that lock needs the lock updated first. The paragraph on the lock under [Releasing firmware](#releasing-firmware) covers its pins.

Test the new target on its board before opening the pull request, and say what you tested there (see [Checks](#checks)).

A target's name is permanent once a device runs it. Renaming an environment orphans its devices: they request assets under the old name and verify manifest text that starts with the old name.

Release packaging assumes the classic ESP32 flash layout, with the four offsets listed in [Build and flash from source](#build-and-flash-from-source), and refuses a bootloader that is not a classic ESP32 image. A board on another chip family therefore fails packaging until packaging supports it.

## Checks

```sh
pio run                      # every target in default_envs
pio run -e <target>          # one target, for example tinypico
bash tools/test_host.sh      # native C++ tests, one program per test/test_*/
python -m unittest discover -s tests
```

Run the Python tests from the repository root. Native tests compile with `-std=c++17 -Wall -Wextra -Werror`, so keep the code warning-free. Native tests include only pure logic. Hardware timing, Wi-Fi, TLS, and flash behaviour need a device; say what you verified on hardware in the pull request.

## Build and flash from source

Build a target's firmware. For example, for the TinyPICO:

```sh
pio run -e tinypico
```

Outputs are in `.pio/build/<target>/`: `firmware.bin` (application), `bootloader.bin`, and `partitions.bin`.

Flash over USB while the opener is disconnected from mains, its backup battery is disconnected, and no external 5 V supply is connected:

```sh
pio run -e tinypico -t upload --upload-port <serial-port>
```

A merged release image is built with `esptool` (`merge_bin`): `bootloader.bin` at `0x1000`, `partitions.bin` at `0x8000`, `boot_app0.bin` from the ESP32 Arduino SDK at `0xe000`, and `firmware.bin` at `0x10000`. The flash mode, frequency, and size are the ones the build wrote into its bootloader. Use the same esptool version as the release notes.

## Signing firmware

`tools/sign_firmware.py` signs an image for the OTA endpoint. Run it from the repository root.

```sh
python tools/sign_firmware.py .pio/build/tinypico/firmware.bin
```

The image path is required.

- The version comes from `include/firmware_version.h` unless `--version` is given.
- The image must contain exactly one version marker, `garage-door-opener:firmware-version:<version>` followed by a NUL byte, matching the version being signed. The signer refuses images with a missing, mismatched, or repeated marker. The marker is compiled into the firmware, so this check catches a wrong-version build before signing.
- The image must also contain exactly one target marker, `garage-door-opener:firmware-target:<target>` followed by a NUL byte. The signer takes the target from this marker, and there is no option to override it. The target must follow the rule in [Targets](#targets).
- Images built before targets existed (1.1.0 and older) carry no target marker. Sign or upload them with the tools from their own release tag.
- The key defaults to `~/.config/garage-door-opener/signing.pem`. It must be an unencrypted P-256 private key. Only sign with the key whose public half is compiled into `include/ota_public_key.h`.
- The output is `<image>.manifest.json` (for example `firmware.bin.manifest.json`), with target, version, size, SHA-256, and a base64 DER ECDSA-SHA256 signature.

Published release files are built and signed by CI; see [Releasing firmware](#releasing-firmware). Do not publish local build output, keys, certificates, or tokens.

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

The signed manifest text is `<target>\n<version>\n<size>\n<sha256>\n`, where `<target>` is the receiving firmware's own target.

The controller:

1. Checks the token. Rejects with `401`.
2. Checks the manifest headers, the signature against the compiled-in public key, that the version is newer, and that the size fits the inactive partition. A manifest signed for another target fails the signature check. Rejects with `400 Invalid manifest`.
3. Refuses with `409` if another update is running, a relay is active, maintenance is locked, or the running image is pending verification. An already confirmed image can receive updates even if the broker is down.
4. Writes the body to the inactive partition, computes SHA-256 while writing, and compares it with the signed digest. A mismatch, a timeout (120 s), or a write error rejects with `400 Firmware verification failed`.
5. Selects the inactive partition for boot only after the digest matches, then restarts.

Relay outputs stay inhibited during the update and are released if it fails.

### GitHub release updates

After Wi-Fi connects and the clock is set, the controller checks `https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-<target>.bin.manifest.json` about every six hours, with backoff after failures. `<target>` is the controller's own target. It follows redirects only to `github.com` and `release-assets.githubusercontent.com`. It validates the manifest's target, version, size, digest, and signature before it advertises the version. The check never installs.

Discovery pairs a version-specific state topic with the command `INSTALL:<version>`. The controller rejects a stale version, a bare `INSTALL`, and requests during a pulse, maintenance or another update. It downloads `https://github.com/mattv8/garage-door-opener/releases/download/v<version>/firmware-<target>.bin` through the same streaming verifier as the local endpoint. USB serial reports failed downloads and verification errors.

Firmware 1.1.0 requests `firmware.bin.manifest.json` and `firmware.bin` instead. Every release keeps those two names as byte-identical copies of the TinyPICO files. A device on 1.1.0 only ever asks for the latest release, so a release without them would strand it.

The HTTP endpoint and the GitHub install share one streaming path (`src/ota/image.h`), which keeps the same checks, lock, timeout, and rollback behaviour.

## MQTT broker rules

Set these before connecting the controller.

Connection:

- TLS on port 8883 (the default). The client ID is `garage_controller`, fixed. One controller per broker.
- The controller verifies the broker against your CA and its hostname. Expiry may not be enforced by the pinned build; see the README limitations.
- Last-will message on `garage/controller/availability`: `offline`.

Topics:

| Direction | Topic | Payload and retain |
| --- | --- | --- |
| Controller subscribes | `garage/controller/command/+` | `PRESS` or `INSTALL:<version>` by topic, QoS 0, never retained |
| Controller subscribes | `homeassistant/status` | Home Assistant online signal, republishes discovery |
| Controller publishes | `garage/controller/event/press` | Accepted press, not retained |
| Controller publishes | `garage/controller/availability` | `online` or `offline`, retained |
| Controller publishes | `garage/controller/diagnostics/{rssi,uptime,firmware,ip,reset_reason}` | Retained |
| Controller publishes | `homeassistant/button/garage_controller_{door,light,lock}/config` | Retained discovery |
| Controller publishes | `homeassistant/sensor/garage_controller_{rssi,uptime,firmware,ip,reset_reason}/config` | Retained discovery |
| Controller publishes | `homeassistant/update/garage_controller_firmware/config` | Retained discovery |
| Controller publishes | `garage/controller/update/<version>/state` | Retained JSON: `installed_version`, `latest_version`, `release_url`, `in_progress` |
| Home Assistant publishes | `garage/controller/command/{door,light,lock}` | `PRESS` |
| Home Assistant publishes | `garage/controller/command/update` | `INSTALL:<version>` |

The controller rejects retained replays, partial messages and unrelated commands. Only `PRESS` on a button topic can trigger a relay pulse. Presses go through the relay controller's inhibit, cooldown, and six-per-minute rules. Accepted presses are published as events.

**Retained command messages.** MQTT 3.1.1 brokers deliver a newly published retained message to existing subscribers with the retain flag cleared. The controller cannot distinguish that from an ordinary live command. Replayed retained messages delivered on subscribe are rejected by the controller. Therefore:

- The broker must refuse retained publications to `garage/controller/command/#` for every client. Configure this on the broker before connecting the opener. Topic access rules alone are not enough: a permitted client can still publish with retain set, unless the broker rejects it.
- Apply the same rule to any bridge or automation that writes to those topics.

**Access rules.** Give the controller its own broker user, with:

- subscribe: `garage/controller/command/+`, `homeassistant/status`;
- publish: `garage/controller/availability`, `garage/controller/event/press`, `garage/controller/update/+/state`, `garage/controller/diagnostics/+` and the nine discovery topics `homeassistant/{button|sensor|update}/garage_controller_<name>/config` (expand the names from the table above; do not grant write access to commands).

Allow only Home Assistant to publish commands, and allow its normal birth message on `homeassistant/status`. It needs read access to discovery, availability, diagnostics and `garage/controller/update/+/state`. Apply the retained-command ban even to authorized publishers.

## Firmware behaviour notes

- Relay pulses: door, light, and lock are 250, 250, and 2200 ms on GPIO 25, 27, and 32. The relay controller starts inhibited, drives outputs low before first use, enforces a global 2-second cooldown after each pulse (measured conservatively from when the hardware starts), and a rolling limit of six accepted presses per 60 seconds. There is no queue. GPIO 26 is unused.
- MQTT starts only after the clock is set. Offline installs need a local `--ntp` server.
- The command and availability gates open 3 seconds after both subscriptions receive successful QoS 0 SUBACKs. Refused or unexpected SUBACK payloads do not count.
- Boot confirmation: a pending image stays inhibited until validated; a 120-second deadline triggers rollback. Test rollback by resetting a candidate before confirmation and checking the previous version over USB.

## Releasing firmware

`.github/workflows/release.yml` builds, signs, and publishes release tags. Do not sign or upload a release from a workstation.

1. Set `FIRMWARE_VERSION` in `include/firmware_version.h` to the new `X.Y.Z` through a pull request to `main`. The same pull request updates the version and the asset names in `README.md`. Merge it after CI passes.
2. When the release changes update code (`src/ota/`, the signer, the packager or the workflows), first prove the update path on a bench device. Sign the candidate locally, upload it to a device running the previous release, then upload a build with a higher version to that device. Prove it first, because a device with a broken update path can be recovered only over USB.
3. Wait for the `main` push run to pass, then create and push an annotated tag `vX.Y.Z` on that exact commit. The tag must match the header. Version tags cannot be moved or deleted.
4. CI packages the build and checks the packaged archive on every run. Only pushes to `main` store it as an artifact. The workflow selects the artifact from the successful `main` CI run and `gate` attempt for that commit. It verifies the archive digest, checks that each target's merged USB image contains that target's OTA bytes, and checks that each OTA image names its own target. If the artifact has expired, rerun all jobs of that main build, then rerun the release workflow.
5. The publish job uses the protected `firmware-release` environment. It accepts only `v*` tags, which only `@mattv8` can create. Only the signing step receives the `OTA_SIGNING_KEY` PEM secret. It verifies that the key matches `include/ota_public_key.h` before signing.
6. The GitHub release has three assets for each target in `default_envs`: `firmware-<target>.bin`, `firmware-<target>.bin.manifest.json`, and `garage-controller-<version>-<target>-usb.bin`. For the `tinypico` target it also has `firmware.bin` and `firmware.bin.manifest.json`, byte-identical copies of `firmware-tinypico.bin` and its manifest, which firmware 1.1.0 requests. `SHA256SUMS` lists every other asset, and the workflow publishes exactly the files it lists. GitHub generates the release notes.
7. After publication, confirm that a device running the previous release finds the new one: Home Assistant shows the update.

Only the maintainer manages the `firmware-release` environment. In addition to `OTA_SIGNING_KEY`, configure `RELEASE_SETTINGS_READ_TOKEN` as a fine-grained GitHub token for this repository alone with **Administration: read**. The standard Actions token cannot read this setting. Publication stops if the token expires, the settings lookup fails or immutable releases are disabled. Pull requests never receive either secret. Publish a new version to correct a release.

The CI locks target CPython 3.12 on Linux x86-64. When changing build dependencies, refresh the wheel versions and SHA-256 hashes in `requirements-ci.txt` and `tools/esptool-ci.txt` using the wheel platforms in `tools/prepare_ci.sh`. `tools/platformio-ci.lock` records the registry ID, SHA-256 and registry URL of each PlatformIO package. Review these pins with any SDK change.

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
