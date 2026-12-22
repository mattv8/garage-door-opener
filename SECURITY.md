# Security Policy

## Supported versions

Only the latest released firmware and host tools receive security fixes.

## Reporting a vulnerability

Do not open a public issue for a security problem. Report it privately through GitHub's private vulnerability reporting for [mattv8/garage-door-opener](https://github.com/mattv8/garage-door-opener/security/advisories/new), or contact the maintainer, [@mattv8](https://github.com/mattv8), directly.

Include:

- the affected version or commit;
- the steps to reproduce, with synthetic credentials only;
- the impact you expect.

Do not include real Wi-Fi passwords, MQTT credentials, TLS private keys, OTA tokens, or signing keys in a report.

## Scope

In scope:

- USB provisioning and its configuration protocol;
- the HTTPS update endpoint, token authentication, and manifest or image verification;
- the GitHub release check and install, including redirect handling;
- the release workflow and the `OTA_SIGNING_KEY` secret;
- MQTT command handling and TLS certificate checks;
- relay control that could actuate the opener unexpectedly;
- the host tools that handle keys, certificates, and tokens.

Out of scope: the opener's own hardware and safety features, and third-party services such as Home Assistant or an MQTT broker, unless the issue is caused by this project.

## Known security limitations

- **Retained MQTT commands.** MQTT 3.1.1 brokers deliver a newly published retained message to existing subscribers with the retain flag cleared, so the controller cannot tell it from a live command. Before connecting the opener, configure the broker to refuse retained publications to `garage/controller/command/#`. Ordinary topic access rules do not prevent this. See [CONTRIBUTING.md](CONTRIBUTING.md#mqtt-broker-rules).
- **Certificate expiry.** The pinned ESP32 Arduino build verifies the MQTT broker's certificate chain against your CA and the broker hostname, but may not reject an expired certificate. Renew broker certificates on schedule. The uploader checks the controller's certificate, including its expiry.
- **GitHub release updates.** The controller verifies signatures independently of HTTPS. The ESP32 build does not enforce certificate expiry. An attacker could hide releases or replay a signed version newer than the installed firmware. If the built-in CA bundle stops working, use the local uploader or USB.
- **Signing authority.** Only the owner can create release tags. Check the commit before tagging: GitHub runs the workflow from that commit, and environment tag filters do not check ancestry. A compromised owner account or signing pipeline could produce firmware that passes the device's signature check.
- **Target separation.** One release key signs every target. The signed manifest text begins with the target's name, and each device verifies it with its own name, so a device refuses a manifest signed for another target. The signer takes the name from a marker in the image and refuses an image without exactly one valid marker, and the release workflow checks each image's marker against the environment it was built as, so separation rests on the same build and signing pipeline as the signature itself.
- **Physical access.** Anyone with USB access can reprovision the controller. A software lockout does not physically secure the door.

## Handling of secrets

Keep the signing key (`~/.config/garage-door-opener/signing.pem`) and the OTA token on a trusted computer, readable only by your user, and never commit them. Release builds read the signing key from the `OTA_SIGNING_KEY` secret of the protected `firmware-release` environment, in the signing step only. Do not copy it into pull requests, logs, or issues. The provisioning tool saves the device certificate and token under `~/.config/garage-door-opener/`. The device's TLS private key is generated for provisioning and stored only on the device.
