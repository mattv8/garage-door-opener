#!/usr/bin/env python3
"""Prepare and sign the exact assets for each firmware target in a release."""

import argparse
import configparser
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

try:
    # This file runs as a script, with tools/ on sys.path; the tests import it as tools.package_release.
    from tools.sign_firmware import TARGET_PATTERN, image_target
except ModuleNotFoundError:
    from sign_firmware import TARGET_PATTERN, image_target


VERSION = re.compile(r"(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})")
ROOT = Path(__file__).resolve().parents[1]
# Firmware 1.1.0 downloads firmware.bin and its manifest. A release keeps those two names as
# copies of LEGACY_TARGET's assets. This is compatibility, not identity logic.
LEGACY_TARGET = "tinypico"
LEGACY_IMAGE = "firmware.bin"
LEGACY_MANIFEST = "firmware.bin.manifest.json"


def release_version(tag: str, header: Path) -> str:
    version = tag.removeprefix("v")
    matches = re.findall(r'^\s*#define\s+FIRMWARE_VERSION\s+"([^"]+)"\s*$', header.read_text(), re.MULTILINE)
    if not tag.startswith("v") or not VERSION.fullmatch(version) or matches != [version]:
        raise ValueError("tag and firmware version must match exactly")
    return version


def _default_envs(value: str) -> list[str]:
    # PlatformIO: one value per line when the value has a newline, otherwise comma and space.
    if "\n" in value:
        return [line.strip() for line in value.split("\n") if line.strip()]
    return [item.strip() for item in value.split(", ")]


def release_targets(config: Path) -> list[str]:
    parser = configparser.ConfigParser(interpolation=None)
    parser.read(config)
    targets = _default_envs(parser.get("platformio", "default_envs", fallback=""))
    if not targets:
        raise ValueError("platformio.ini default_envs lists no targets")
    for target in targets:
        if not TARGET_PATTERN.fullmatch(target):
            raise ValueError(f"invalid target name in default_envs: {target!r}")
        if not parser.has_section(f"env:{target}"):
            raise ValueError(f"platformio.ini has no [env:{target}] section")
    if len(set(targets)) != len(targets):
        raise ValueError("platformio.ini default_envs repeats a target")
    if LEGACY_TARGET not in targets:
        raise ValueError(
            f"default_envs must list {LEGACY_TARGET}: firmware 1.1.0 updates from that target's assets; "
            "removing them means removing the LEGACY_TARGET constant on purpose")
    return targets


def image_names(version: str, target: str) -> tuple[str, str]:
    return f"firmware-{target}.bin", f"garage-controller-{version}-{target}-usb.bin"


def release_assets(version: str, targets: list[str]) -> list[str]:
    names = []
    for target in targets:
        ota, usb = image_names(version, target)
        names += [ota, f"{ota}.manifest.json", usb]
    return names + [LEGACY_IMAGE, LEGACY_MANIFEST]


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


def write_checksums(directory: Path, names: list[str]) -> None:
    lines = [f"{hashlib.sha256((directory / name).read_bytes()).hexdigest()}  {name}\n" for name in names]
    (directory / "SHA256SUMS").write_text("".join(lines))


def _is_classic_esp32(bootloader: bytes) -> bool:
    # Image magic byte, and the chip id field (bytes 12-13) that is zero on the ESP32.
    return len(bootloader) >= 14 and bootloader[0] == 0xE9 and bootloader[12:14] == b"\0\0"


def build_images(output: Path, version: str, targets: list[str], esptool: Path, sdk: Path,
                 build_root: Path) -> None:
    images = {}
    for target in targets:
        build = build_root / target
        image = (build / "firmware.bin").read_bytes()
        if image_target(image) != target:
            raise ValueError(f"built image does not identify as target {target}")
        if not _is_classic_esp32((build / "bootloader.bin").read_bytes()):
            raise ValueError(f"{target}: bootloader is not a classic ESP32 image; "
                             "packaging supports the classic ESP32 layout only")
        images[target] = image
    output.mkdir(parents=True, exist_ok=True)
    for target, image in images.items():
        build = build_root / target
        ota, usb = image_names(version, target)
        (output / ota).write_bytes(image)
        # Classic ESP32 layout. Flash mode, frequency and size are kept from the bootloader the build wrote.
        subprocess.run([sys.executable, str(esptool), "--chip", "esp32", "merge_bin",
                        "-o", str(output / usb),
                        "--flash_mode", "keep", "--flash_freq", "keep", "--flash_size", "keep",
                        "0x1000", str(build / "bootloader.bin"), "0x8000", str(build / "partitions.bin"),
                        "0xe000", str(sdk / "tools/partitions/boot_app0.bin"),
                        "0x10000", str(build / "firmware.bin")], check=True)


def extract_artifact(archive: Path, digest: str, output: Path, version: str, targets: list[str]) -> None:
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", digest) or hashlib.sha256(archive.read_bytes()).hexdigest() != digest[7:]:
        raise ValueError("artifact archive digest mismatch")
    names = {name for target in targets for name in image_names(version, target)}
    with zipfile.ZipFile(archive) as zipped:
        entries = zipped.infolist()
        if len(entries) != len(names) or {entry.filename for entry in entries} != names:
            raise ValueError("unexpected artifact contents")
        if any(entry.is_dir() or entry.file_size > 4 * 1024 * 1024 for entry in entries):
            raise ValueError("invalid artifact size")
        images = {entry.filename: zipped.read(entry) for entry in entries}
    for target in targets:
        ota, usb = image_names(version, target)
        if image_target(images[ota]) != target:
            raise ValueError(f"OTA image does not identify as target {target}")
        if images[usb][0x10000:] != images[ota]:
            raise ValueError("USB image does not contain the OTA image")
    output.mkdir(parents=True, exist_ok=False)
    for name, data in images.items():
        (output / name).write_bytes(data)


def sign_release(output: Path, version: str, targets: list[str], key: Path, header: Path) -> None:
    if LEGACY_TARGET not in targets:
        raise ValueError(f"release targets must include {LEGACY_TARGET}: firmware 1.1.0 updates from its assets")
    verify_key(key, header)
    for target in targets:
        ota, _ = image_names(version, target)
        if image_target((output / ota).read_bytes()) != target:
            raise ValueError(f"{ota} does not identify as target {target}")
    for target in targets:
        ota, _ = image_names(version, target)
        subprocess.run([sys.executable, str(ROOT / "tools/sign_firmware.py"), str(output / ota),
                        "--version", version, "--key", str(key)], check=True)
        metadata = json.loads((output / f"{ota}.manifest.json").read_text())
        if metadata["target"] != target:
            raise ValueError(f"signed manifest does not identify as target {target}")
    ota, _ = image_names(version, LEGACY_TARGET)
    shutil.copyfile(output / ota, output / LEGACY_IMAGE)
    shutil.copyfile(output / f"{ota}.manifest.json", output / LEGACY_MANIFEST)
    write_checksums(output, release_assets(version, targets))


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
    targets = release_targets(ROOT / "platformio.ini")
    if args.phase == "build":
        if not args.esptool or not args.sdk:
            parser.error("build requires --esptool and --sdk")
        build_images(args.output, version, targets, args.esptool, args.sdk, ROOT / ".pio/build")
    elif args.phase == "extract":
        if not args.archive or not args.digest:
            parser.error("extract requires --archive and --digest")
        extract_artifact(args.archive, args.digest, args.output, version, targets)
    else:
        if not args.key:
            parser.error("sign requires --key")
        sign_release(args.output, version, targets, args.key, ROOT / "include/ota_public_key.h")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, configparser.Error, subprocess.CalledProcessError) as error:
        raise SystemExit(f"Release packaging failed: {error}") from None
