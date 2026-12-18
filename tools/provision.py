#!/usr/bin/env python3
"""Provision a controller over its USB serial connection."""

import argparse
import datetime
import getpass
import ipaddress
import json
import os
from pathlib import Path
import secrets
import sys
import tempfile
import time


CONFIG_DIR = Path.home() / ".config" / "garage-door-opener"
WAIT_SECONDS = 60


def generate_identity():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID

    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "garage-controller.local")])
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(minutes=5))
            .not_valid_after(now + datetime.timedelta(days=3650))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("garage-controller.local")]), False)
            .sign(key, hashes.SHA256()))
    return (cert.public_bytes(serialization.Encoding.PEM).decode(),
            key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                              serialization.NoEncryption()).decode(),
            secrets.token_hex(32))


def connected(status):
    return status.get("connected") is True and status.get("ip") not in (None, "", "0.0.0.0")


def request(port, message, timeout=5):
    port.reset_input_buffer()
    port.write((json.dumps(message, separators=(",", ":")) + "\n").encode())
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        raw = port.readline()
        try:
            result = json.loads(raw)
        except (ValueError, UnicodeDecodeError):
            continue
        if not isinstance(result, dict):
            continue
        if message["command"] == "status":
            try:
                ip = str(ipaddress.ip_address(result.get("ip", "")))
            except ValueError:
                continue
            if (type(result.get("connected")) is bool and type(result.get("mqtt")) is bool
                    and isinstance(result.get("version"), str)
                    and 0 < len(result["version"]) <= 64
                    and all(c.isascii() and (c.isalnum() or c in ".-_+") for c in result["version"])):
                status = {"connected": result["connected"], "ip": ip,
                          "version": result["version"], "mqtt": result["mqtt"]}
                for name in ("ota_pending", "ota_healthy", "relay_ready"):
                    if name in result and (type(result[name]) is bool or
                                           (name == "ota_pending" and result[name] is None)):
                        status[name] = result[name]
                return status
        elif result.get("ok") is True:
            return {"ok": True}
        elif result.get("error") in ("invalid", "busy", "storage", "too_large"):
            return {"error": result["error"]}
    raise TimeoutError("controller did not respond")


def persist_identity(cert, token):
    CONFIG_DIR.mkdir(mode=0o700, parents=True, exist_ok=True)
    os.chmod(CONFIG_DIR, 0o700)
    for name, value in (("cert.pem", cert), ("token", token + "\n")):
        path = CONFIG_DIR / name
        fd, temporary = tempfile.mkstemp(prefix=".identity-", dir=CONFIG_DIR)
        try:
            with os.fdopen(fd, "w") as output:
                output.write(value)
                output.flush()
                os.fsync(output.fileno())
            os.replace(temporary, path)
        finally:
            Path(temporary).unlink(missing_ok=True)


def stage_identity(cert, token):
    CONFIG_DIR.mkdir(mode=0o700, parents=True, exist_ok=True)
    os.chmod(CONFIG_DIR, 0o700)
    paths = [CONFIG_DIR / "cert.pending", CONFIG_DIR / "token.pending"]
    if any(path.exists() for path in paths):
        raise RuntimeError("pending OTA identity exists; recover or remove it before rotation")
    created = []
    try:
        for path, value in zip(paths, (cert, token + "\n")):
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            created.append(path)
            with os.fdopen(fd, "w") as output:
                output.write(value)
                output.flush()
                os.fsync(output.fileno())
    except Exception:
        for path in created:
            path.unlink(missing_ok=True)
        raise


def discard_pending_identity():
    for name in ("cert.pending", "token.pending"):
        (CONFIG_DIR / name).unlink(missing_ok=True)


def promote_pending_identity():
    cert = (CONFIG_DIR / "cert.pending").read_text()
    token = (CONFIG_DIR / "token.pending").read_text().strip()
    persist_identity(cert, token)
    discard_pending_identity()


def wait_for_ready(port):
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        try:
            return request(port, {"command": "status"}, timeout=2)
        except TimeoutError:
            pass
    raise TimeoutError("controller did not become ready over USB")


def credential(name, prompt):
    return os.environ.get(name) or getpass.getpass(prompt)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--status", action="store_true")
    parser.add_argument("--mqtt", metavar="HOST")
    parser.add_argument("--ca", type=Path)
    parser.add_argument("--ntp")
    parser.add_argument("--init-ota", action="store_true")
    args = parser.parse_args(argv)
    if bool(args.mqtt) != bool(args.ca):
        parser.error("--mqtt and --ca must be supplied together")

    import serial

    try:
        with serial.Serial(args.port, 115200, timeout=1) as port:
            status = wait_for_ready(port)
            if args.status:
                print(json.dumps(status))
                return 0
            message = {"command": "configure", "wifi": {
                "ssid": credential("WIFI_SSID", "Wi-Fi SSID: "),
                "password": credential("WIFI_PASSWORD", "Wi-Fi password: ")}}
            if args.mqtt:
                message["mqtt"] = {
                    "host": args.mqtt,
                    "port": int(os.environ.get("MQTT_PORT", "8883")),
                    "user": credential("MQTT_USER", "MQTT user: "),
                    "password": credential("MQTT_PASSWORD", "MQTT password: "),
                    "ca": args.ca.read_text(),
                }
            if args.ntp is not None:
                message["ntp"] = args.ntp
            identity = generate_identity() if args.init_ota else None
            if identity:
                message["ota"] = dict(zip(("cert", "key", "token"), identity))
            if len(json.dumps(message, separators=(",", ":")).encode()) > 16384:
                raise ValueError("configuration exceeds controller limit")
            if identity:
                stage_identity(identity[0], identity[2])
            response = request(port, message, timeout=10)
            if not response.get("ok"):
                if identity:
                    discard_pending_identity()
                raise RuntimeError("controller rejected configuration")
            if identity:
                promote_pending_identity()
            deadline = time.monotonic() + WAIT_SECONDS
            while time.monotonic() < deadline:
                try:
                    status = request(port, {"command": "status"}, timeout=3)
                    if connected(status):
                        print("Wi-Fi connected; IP:", status["ip"])
                        return 0
                except TimeoutError:
                    pass
                time.sleep(1)
            raise TimeoutError("Wi-Fi did not connect within the timeout")
    except (OSError, ValueError, TimeoutError, RuntimeError) as error:
        print(f"Provisioning failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
