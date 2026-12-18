#!/usr/bin/env python3
"""Upload an already signed firmware image over pinned HTTPS."""

import argparse
import base64
import http.client
import ipaddress
import json
from pathlib import Path
import ssl
import socket

from sign_firmware import CONFIG, manifest


class DeviceConnection(http.client.HTTPSConnection):
    def __init__(self, host: str, address: str, context: ssl.SSLContext):
        super().__init__(host, 443, context=context, timeout=60)
        if address:
            self._create_connection = lambda endpoint, timeout, source_address: socket.create_connection(
                (address, endpoint[1]), timeout, source_address)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", nargs="?", type=Path, default=Path(".pio/build/tinypico/firmware.bin"))
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--host", default="garage-controller.local")
    parser.add_argument("--address", type=ipaddress.IPv4Address, help="IPv4 address; TLS still verifies --host")
    parser.add_argument("--cert", type=Path, default=CONFIG / "cert.pem")
    parser.add_argument("--token", type=Path, default=CONFIG / "token")
    args = parser.parse_args()
    image = args.image.read_bytes()
    metadata = json.loads((args.manifest or Path(str(args.image) + ".manifest.json")).read_text())
    digest = manifest(image, metadata["version"]).splitlines()[-1].decode("ascii")
    if (metadata["target"] != "tinypico" or metadata["size"] != len(image)
            or metadata["sha256"] != digest):
        parser.error("manifest does not match firmware")
    signature = metadata["signature"]
    base64.b64decode(signature, validate=True)
    token = args.token.read_text().strip()
    if not token or any(c not in "0123456789abcdef" for c in token):
        parser.error("invalid token file")
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.load_verify_locations(cafile=str(args.cert))
    connection = DeviceConnection(args.host, str(args.address) if args.address else "", context)
    try:
        connection.request("POST", "/update", image, headers={
            "Authorization": "Bearer " + token,
            "X-Version": metadata["version"], "X-SHA256": metadata["sha256"],
            "X-Signature": signature, "Content-Type": "application/octet-stream",
        })
        response = connection.getresponse()
        response.read()
        if response.status != 200:
            raise SystemExit(f"Update rejected (HTTP {response.status})")
        print("Update accepted")
    finally:
        connection.close()


if __name__ == "__main__":
    try:
        main()
    except http.client.HTTPException:
        raise SystemExit("Upload failed: invalid HTTP response") from None
    except (OSError, ValueError, KeyError, TypeError) as error:
        raise SystemExit(f"Upload failed: {error}") from None
