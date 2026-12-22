#!/usr/bin/env python3
"""Sign a firmware image for its target's OTA endpoint."""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import re

CONFIG = Path.home() / ".config" / "garage-door-opener"
VERSION_FILE = Path("include/firmware_version.h")
VERSION_PATTERN = re.compile(r"(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})")
TARGET_PATTERN = re.compile(r"[a-z0-9](?:[a-z0-9_-]{0,29}[a-z0-9])?")
MAX_TARGET_LENGTH = 31
IMAGE_MARKER = b"garage-door-opener:firmware-version:"
TARGET_MARKER = b"garage-door-opener:firmware-target:"


def image_target(image: bytes) -> str:
    if image.count(TARGET_MARKER) != 1:
        raise ValueError("target marker is missing, repeated or malformed")
    start = image.index(TARGET_MARKER) + len(TARGET_MARKER)
    # The name's NUL terminator must fall within the device's 32-byte target buffer.
    end = image.find(b"\0", start, start + MAX_TARGET_LENGTH + 1)
    target = image[start:end].decode("ascii", "replace") if end >= 0 else ""
    if not TARGET_PATTERN.fullmatch(target):
        raise ValueError("target marker is missing, repeated or malformed")
    return target


def manifest(image: bytes, version: str, target: str) -> bytes:
    if not TARGET_PATTERN.fullmatch(target):
        raise ValueError("target must be 1 to 31 characters of a-z, 0-9, '-' or '_'")
    if not VERSION_PATTERN.fullmatch(version):
        raise ValueError("version must be three numeric components")
    return f"{target}\n{version}\n{len(image)}\n{hashlib.sha256(image).hexdigest()}\n".encode("ascii")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--version")
    parser.add_argument("--key", type=Path, default=CONFIG / "signing.pem")
    args = parser.parse_args()
    version = args.version
    if version is None:
        match = re.search(r'^\s*#define\s+FIRMWARE_VERSION\s+"([^"]+)"', VERSION_FILE.read_text(), re.MULTILINE)
        if not match:
            parser.error("FIRMWARE_VERSION not found")
        version = match.group(1)

    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    image = args.image.read_bytes()
    target = image_target(image)
    data = manifest(image, version, target)
    if image.count(IMAGE_MARKER) != 1 or IMAGE_MARKER + version.encode("ascii") + b"\0" not in image:
        parser.error("image firmware version marker is missing, ambiguous, or does not match")
    key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
        parser.error("signing key must be an unencrypted P-256 private key")
    signature = key.sign(data, ec.ECDSA(hashes.SHA256()))
    output = Path(str(args.image) + ".manifest.json")
    output.write_text(json.dumps({
        "target": target, "version": version, "size": len(image),
        "sha256": data.splitlines()[-1].decode("ascii"),
        "signature": base64.b64encode(signature).decode("ascii"),
    }) + "\n")
    print(f"Signed manifest: {output}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError) as error:
        raise SystemExit(f"Signing failed: {error}") from None
