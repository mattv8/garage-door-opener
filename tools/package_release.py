#!/usr/bin/env python3
"""Prepare and sign the exact assets for a TinyPICO release."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec


VERSION = re.compile(r"(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})")
ROOT = Path(__file__).resolve().parents[1]


def release_version(tag: str, header: Path) -> str:
    version = tag.removeprefix("v")
    matches = re.findall(r'^\s*#define\s+FIRMWARE_VERSION\s+"([^"]+)"\s*$', header.read_text(), re.MULTILINE)
    if not tag.startswith("v") or not VERSION.fullmatch(version) or matches != [version]:
        raise ValueError("tag and firmware version must match exactly")
    return version


def verify_key(private_path: Path, header: Path) -> None:
    private = serialization.load_pem_private_key(private_path.read_bytes(), password=None)
    if not isinstance(private, ec.EllipticCurvePrivateKey) or not isinstance(private.curve, ec.SECP256R1):
        raise ValueError("signing key must be P-256")
    match = re.search(rb"-----BEGIN PUBLIC KEY-----\s+.*?-----END PUBLIC KEY-----", header.read_bytes(), re.DOTALL)
    if not match:
        raise ValueError("embedded public key not found")
    public = serialization.load_pem_public_key(match.group())
    if private.public_key().public_numbers() != public.public_numbers():
        raise ValueError("signing key does not match embedded public key")


def write_checksums(directory: Path, version: str) -> None:
    names = ("firmware.bin", "firmware.bin.manifest.json", f"garage-controller-{version}-usb.bin")
    lines = [f"{hashlib.sha256((directory / name).read_bytes()).hexdigest()}  {name}\n" for name in names]
    (directory / "SHA256SUMS").write_text("".join(lines))


def extract_artifact(archive: Path, digest: str, output: Path, version: str) -> None:
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", digest) or hashlib.sha256(archive.read_bytes()).hexdigest() != digest[7:]:
        raise ValueError("artifact archive digest mismatch")
    names = {"firmware.bin", f"garage-controller-{version}-usb.bin"}
    with zipfile.ZipFile(archive) as zipped:
        entries = zipped.infolist()
        if len(entries) != 2 or {entry.filename for entry in entries} != names:
            raise ValueError("unexpected artifact contents")
        if any(entry.is_dir() or entry.file_size > 4 * 1024 * 1024 for entry in entries):
            raise ValueError("invalid artifact size")
        images = {entry.filename: zipped.read(entry) for entry in entries}
    firmware = images["firmware.bin"]
    usb = images[f"garage-controller-{version}-usb.bin"]
    if not firmware or usb[0x10000:] != firmware:
        raise ValueError("USB image does not contain the OTA image")
    output.mkdir(parents=True, exist_ok=False)
    for name, data in images.items():
        (output / name).write_bytes(data)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=("build", "extract", "sign"))
    parser.add_argument("--tag", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--key", type=Path)
    parser.add_argument("--esptool", type=Path)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--digest")
    args = parser.parse_args()
    version = release_version(args.tag, ROOT / "include/firmware_version.h")
    if args.phase == "build":
        if not args.esptool or not args.sdk:
            parser.error("build requires --esptool and --sdk")
        args.output.mkdir(parents=True, exist_ok=True)
        build = ROOT / ".pio/build/tinypico"
        shutil.copyfile(build / "firmware.bin", args.output / "firmware.bin")
        subprocess.run([sys.executable, str(args.esptool), "--chip", "esp32", "merge_bin",
                        "-o", str(args.output / f"garage-controller-{version}-usb.bin"),
                        "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "4MB",
                        "0x1000", str(build / "bootloader.bin"), "0x8000", str(build / "partitions.bin"),
                        "0xe000", str(args.sdk / "tools/partitions/boot_app0.bin"),
                        "0x10000", str(build / "firmware.bin")], check=True)
    elif args.phase == "extract":
        if not args.archive or not args.digest:
            parser.error("extract requires --archive and --digest")
        extract_artifact(args.archive, args.digest, args.output, version)
    else:
        if not args.key:
            parser.error("sign requires --key")
        verify_key(args.key, ROOT / "include/ota_public_key.h")
        subprocess.run([sys.executable, str(ROOT / "tools/sign_firmware.py"),
                        str(args.output / "firmware.bin"), "--version", version,
                        "--key", str(args.key)], check=True)
        write_checksums(args.output, version)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"Release packaging failed: {error}") from None
