import base64
import configparser
import inspect
import tempfile
import unittest
import hashlib
import json
from pathlib import Path
import sys
import zipfile
from unittest.mock import patch

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.exceptions import InvalidSignature

from tools import package_release
from tools import sign_firmware

VERSION_MARKER = b"garage-door-opener:firmware-version:"
TARGET_MARKER = b"garage-door-opener:firmware-target:"
CLASSIC_BOOTLOADER = bytes.fromhex("e9 03 02 2f f0 05 08 40 ee 00 00 00 00 00 00 00")


def target_image(target: str, body: bytes = b"firmware") -> bytes:
    return body + VERSION_MARKER + b"1.2.3\0" + TARGET_MARKER + target.encode() + b"\0"


def signing_key(root: Path):
    key = ec.generate_private_key(ec.SECP256R1())
    private = root / "private.pem"
    private.write_bytes(key.private_bytes(serialization.Encoding.PEM,
        serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    header = root / "public.h"
    header.write_bytes(key.public_key().public_bytes(
        serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    return key, private, header


def platformio_ini(default_envs: str, envs=("tinypico", "esp32-mini-1")) -> str:
    text = f"[platformio]\n{default_envs}\n"
    return text + "".join(f"\n[env:{name}]\nboard = x\n" for name in envs)


class ReleasePackageTests(unittest.TestCase):
    def test_archive_digest_contents_and_usb_image_are_checked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "artifact.zip"
            firmware = target_image("tinypico")
            usb_name = "garage-controller-1.2.3-tinypico-usb.bin"

            def make_archive(usb, extra=None):
                with zipfile.ZipFile(archive, "w") as zipped:
                    zipped.writestr("firmware-tinypico.bin", firmware)
                    zipped.writestr(usb_name, usb)
                    if extra:
                        zipped.writestr(extra, b"bad")
                return "sha256:" + hashlib.sha256(archive.read_bytes()).hexdigest()

            digest = make_archive(b"\0" * 0x10000 + firmware)
            package_release.extract_artifact(archive, digest, root / "valid", "1.2.3", ["tinypico"])
            with self.assertRaises(ValueError):
                package_release.extract_artifact(archive, "sha256:" + "0" * 64, root / "bad", "1.2.3", ["tinypico"])
            for usb, extra in ((b"\0" * 0x10000 + b"wrong", None),
                               (b"\0" * 0x10000 + firmware, "../evil")):
                digest = make_archive(usb, extra)
                with self.assertRaises(ValueError):
                    package_release.extract_artifact(archive, digest, root / "invalid", "1.2.3", ["tinypico"])

    def test_version_must_match_exact_tag_and_header(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "version.h"
            header.write_text('#define FIRMWARE_VERSION "1.2.3"\n')
            self.assertEqual(package_release.release_version("v1.2.3", header), "1.2.3")
            for tag in ("1.2.3", "v01.2.3", "v1.2.3-rc1", "v1.2.4"):
                with self.subTest(tag=tag), self.assertRaises(ValueError):
                    package_release.release_version(tag, header)

    def test_signing_key_must_match_embedded_public_key(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            _, private, header = signing_key(root)
            package_release.verify_key(private, header)
            other = ec.generate_private_key(ec.SECP256R1())
            header.write_bytes(other.public_key().public_bytes(
                serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
            with self.assertRaises(ValueError):
                package_release.verify_key(private, header)

    def test_checksums_cover_listed_names_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            names = ["firmware-tinypico.bin", "firmware-tinypico.bin.manifest.json", "garage-controller-1.2.3-tinypico-usb.bin"]
            for name in names:
                (root / name).write_bytes(name.encode())
            (root / "unlisted.txt").write_bytes(b"x")
            package_release.write_checksums(root, names)
            lines = (root / "SHA256SUMS").read_text().splitlines()
            self.assertEqual(len(lines), 3)
            self.assertTrue(all(len(line.split("  ")[0]) == 64 for line in lines))
            self.assertEqual([line.split("  ")[1] for line in lines], names)

    def test_release_targets_accepts_the_forms_platformio_accepts(self):
        cases = {
            "default_envs = tinypico": ["tinypico"],
            "default_envs = tinypico, esp32-mini-1": ["tinypico", "esp32-mini-1"],
            "default_envs =\n    tinypico\n    esp32-mini-1": ["tinypico", "esp32-mini-1"],
        }
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "platformio.ini"
            for option, expected in cases.items():
                with self.subTest(option=option):
                    config.write_text(platformio_ini(option))
                    self.assertEqual(package_release.release_targets(config), expected)

    def test_release_targets_refuses_the_forms_platformio_does_not_agree_on(self):
        cases = {
            "missing option": "[platformio]\nsrc_dir = src\n[env:tinypico]\nboard = x\n",
            "empty value": "default_envs =",
            "space-separated list": "default_envs = tinypico esp32-mini-1",
            "comma without space": "default_envs = tinypico,esp32-mini-1",
            "inline comment": "default_envs = tinypico ; release targets",
            "inline comment on a line of a list": "default_envs =\n    tinypico ; release\n    esp32-mini-1",
            "uppercase name": "default_envs = TinyPICO, esp32-mini-1",
            "comma list on a continuation line": "default_envs =\n    tinypico, esp32-mini-1",
            "two names separated by U+2028": "default_envs = tinypico\u2028esp32-mini-1",
            "repeated name": "default_envs = tinypico, tinypico",
            "no legacy target": "default_envs = esp32-mini-1",
            "section missing for a listed name": "default_envs = tinypico, esp32-mini-1",
            "section missing for the legacy target": "default_envs = tinypico",
        }
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "platformio.ini"
            for name, text in cases.items():
                with self.subTest(case=name):
                    if name == "section missing for a listed name":
                        config.write_text(platformio_ini(text, envs=("tinypico",)))
                    elif name == "section missing for the legacy target":
                        config.write_text(platformio_ini(text, envs=()))
                    elif name == "no legacy target":
                        config.write_text(platformio_ini(text, envs=("esp32-mini-1",)))
                    elif name == "missing option":
                        config.write_text(text)
                    else:
                        config.write_text(platformio_ini(text))
                    with self.assertRaises(ValueError):
                        package_release.release_targets(config)

    def test_build_images_requires_the_build_tree_to_be_passed(self):
        parameter = inspect.signature(package_release.build_images).parameters["build_root"]
        self.assertIs(parameter.default, inspect.Parameter.empty)

    def test_release_targets_refusal_names_the_legacy_reason(self):
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "platformio.ini"
            config.write_text(platformio_ini("default_envs = esp32-mini-1", envs=("esp32-mini-1",)))
            with self.assertRaisesRegex(ValueError, "firmware 1.1.0"):
                package_release.release_targets(config)

    def test_repository_platformio_ini_has_tinypico_and_its_firmware_target_flag(self):
        root = Path(__file__).resolve().parents[1]
        config = root / "platformio.ini"
        targets = package_release.release_targets(config)
        self.assertIn(package_release.LEGACY_TARGET, targets)
        parser = configparser.ConfigParser(interpolation=None)
        parser.read(config)
        for target in targets:
            self.assertTrue(parser.has_section(f"env:{target}"))
        flags = parser.get("env:tinypico", "build_flags")
        self.assertIn(r'-DFIRMWARE_TARGET=\"$PIOENV\"', flags.splitlines())

    def test_release_assets_lists_names_per_target_and_legacy_last(self):
        self.assertEqual(package_release.release_assets("1.2.3", ["tinypico"]), [
            "firmware-tinypico.bin",
            "firmware-tinypico.bin.manifest.json",
            "garage-controller-1.2.3-tinypico-usb.bin",
            "firmware.bin",
            "firmware.bin.manifest.json",
        ])
        self.assertEqual(package_release.release_assets("1.2.3", ["tinypico", "esp32-mini-1"]), [
            "firmware-tinypico.bin",
            "firmware-tinypico.bin.manifest.json",
            "garage-controller-1.2.3-tinypico-usb.bin",
            "firmware-esp32-mini-1.bin",
            "firmware-esp32-mini-1.bin.manifest.json",
            "garage-controller-1.2.3-esp32-mini-1-usb.bin",
            "firmware.bin",
            "firmware.bin.manifest.json",
        ])

    def test_extract_accepts_complete_multi_target_artifact_and_refuses_bad_ones(self):
        targets = ["tinypico", "esp32-mini-1"]
        images = {
            "tinypico": target_image("tinypico"),
            "esp32-mini-1": target_image("esp32-mini-1"),
        }

        def usb_for(target):
            return b"\0" * 0x10000 + images[target]

        def archive_with(entries, directory):
            archive = directory / "artifact.zip"
            with zipfile.ZipFile(archive, "w") as zipped:
                for name, data in entries:
                    zipped.writestr(name, data)
            return archive, "sha256:" + hashlib.sha256(archive.read_bytes()).hexdigest()

        def complete():
            return [
                ("firmware-tinypico.bin", images["tinypico"]),
                ("garage-controller-1.2.3-tinypico-usb.bin", usb_for("tinypico")),
                ("firmware-esp32-mini-1.bin", images["esp32-mini-1"]),
                ("garage-controller-1.2.3-esp32-mini-1-usb.bin", usb_for("esp32-mini-1")),
            ]

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive, digest = archive_with(complete(), root)
            package_release.extract_artifact(archive, digest, root / "valid", "1.2.3", targets)
            self.assertEqual(
                (root / "valid" / "firmware-esp32-mini-1.bin").read_bytes(), images["esp32-mini-1"])
            cases = {
                "missing file": [e for e in complete() if e[0] != "firmware-esp32-mini-1.bin"],
                "extra entry": complete() + [("../evil", b"bad")],
                "usb without its image": [
                    ("firmware-tinypico.bin", images["tinypico"]),
                    ("garage-controller-1.2.3-tinypico-usb.bin", b"\0" * 0x10000 + b"wrong"),
                    ("firmware-esp32-mini-1.bin", images["esp32-mini-1"]),
                    ("garage-controller-1.2.3-esp32-mini-1-usb.bin", usb_for("esp32-mini-1")),
                ],
                "ota without marker": [
                    ("firmware-tinypico.bin", b"plain"),
                    ("garage-controller-1.2.3-tinypico-usb.bin", b"\0" * 0x10000 + b"plain"),
                    ("firmware-esp32-mini-1.bin", images["esp32-mini-1"]),
                    ("garage-controller-1.2.3-esp32-mini-1-usb.bin", usb_for("esp32-mini-1")),
                ],
                "swapped images": [
                    ("firmware-tinypico.bin", images["esp32-mini-1"]),
                    ("garage-controller-1.2.3-tinypico-usb.bin", b"\0" * 0x10000 + images["esp32-mini-1"]),
                    ("firmware-esp32-mini-1.bin", images["tinypico"]),
                    ("garage-controller-1.2.3-esp32-mini-1-usb.bin", b"\0" * 0x10000 + images["tinypico"]),
                ],
            }
            for name, entries in cases.items():
                with self.subTest(case=name):
                    archive, digest = archive_with(entries, root)
                    with self.assertRaises(ValueError):
                        package_release.extract_artifact(archive, digest, root / "invalid", "1.2.3", targets)

    def make_build(self, root: Path, target: str, firmware: bytes, bootloader: bytes) -> Path:
        build_root = root / "build"
        build = build_root / target
        build.mkdir(parents=True)
        (build / "firmware.bin").write_bytes(firmware)
        (build / "bootloader.bin").write_bytes(bootloader)
        (build / "partitions.bin").write_bytes(b"partitions")
        return build_root

    def test_build_merges_with_kept_flash_settings_and_classic_offsets(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build_root = self.make_build(root, "tinypico", target_image("tinypico"), CLASSIC_BOOTLOADER + b"\0" * 64)
            output, esptool, sdk = root / "out", Path("esptool.py"), root / "sdk"
            with patch.object(package_release.subprocess, "run") as run:
                package_release.build_images(output, "1.2.3", ["tinypico"], esptool, sdk, build_root)
            build = build_root / "tinypico"
            run.assert_called_once_with([
                sys.executable, str(esptool), "--chip", "esp32", "merge_bin",
                "-o", str(output / "garage-controller-1.2.3-tinypico-usb.bin"),
                "--flash_mode", "keep", "--flash_freq", "keep", "--flash_size", "keep",
                "0x1000", str(build / "bootloader.bin"),
                "0x8000", str(build / "partitions.bin"),
                "0xe000", str(sdk / "tools/partitions/boot_app0.bin"),
                "0x10000", str(build / "firmware.bin"),
            ], check=True)
            self.assertEqual((output / "firmware-tinypico.bin").read_bytes(), target_image("tinypico"))

    def test_build_accepts_the_generic_classic_esp32_bootloader_header(self):
        generic = bytearray(CLASSIC_BOOTLOADER)
        generic[3] = 0x1F
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build_root = self.make_build(root, "tinypico", target_image("tinypico"), bytes(generic) + b"\0" * 64)
            with patch.object(package_release.subprocess, "run") as run:
                package_release.build_images(root / "out", "1.2.3", ["tinypico"], Path("e.py"), root, build_root)
            run.assert_called_once()

    def test_build_refuses_before_esptool_when_marker_is_not_the_target(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build_root = self.make_build(root, "esp32-mini-1", target_image("tinypico"), CLASSIC_BOOTLOADER + b"\0" * 64)
            with patch.object(package_release.subprocess, "run") as run, self.assertRaises(ValueError):
                package_release.build_images(root / "out", "1.2.3", ["esp32-mini-1"], Path("e.py"), root, build_root)
            run.assert_not_called()

    def test_build_refuses_before_esptool_when_bootloader_is_not_classic_esp32(self):
        cases = {
            "not an ESP32 header": b"\x00" + CLASSIC_BOOTLOADER[1:],
            "chip id set": CLASSIC_BOOTLOADER[:12] + b"\x09\x00" + CLASSIC_BOOTLOADER[14:],
            "too short": CLASSIC_BOOTLOADER[:10],
        }
        for name, bootloader in cases.items():
            with self.subTest(case=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                build_root = self.make_build(root, "tinypico", target_image("tinypico"), bootloader)
                with patch.object(package_release.subprocess, "run") as run, \
                        self.assertRaisesRegex(ValueError, "tinypico.*classic ESP32"):
                    package_release.build_images(root / "out", "1.2.3", ["tinypico"], Path("e.py"), root, build_root)
                run.assert_not_called()

    def test_sign_phase_signs_each_target_and_writes_exact_checksums(self):
        targets = ["tinypico", "esp32-mini-1"]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            key, private, header = signing_key(root)
            output = root / "firmware"
            output.mkdir()
            for target in targets:
                (output / f"firmware-{target}.bin").write_bytes(target_image(target, b"ota " + target.encode()))
                (output / f"garage-controller-1.2.3-{target}-usb.bin").write_bytes(b"usb " + target.encode())
            package_release.sign_release(output, "1.2.3", targets, private, header)

            for target in targets:
                image = (output / f"firmware-{target}.bin").read_bytes()
                metadata = json.loads((output / f"firmware-{target}.bin.manifest.json").read_text())
                self.assertEqual(metadata["target"], target)
                signature = base64.b64decode(metadata["signature"])
                key.public_key().verify(signature, sign_firmware.manifest(image, "1.2.3", target),
                                        ec.ECDSA(hashes.SHA256()))
                other = "esp32-mini-1" if target == "tinypico" else "tinypico"
                with self.assertRaises(InvalidSignature):
                    key.public_key().verify(signature, sign_firmware.manifest(image, "1.2.3", other),
                                            ec.ECDSA(hashes.SHA256()))
            self.assertEqual((output / "firmware.bin").read_bytes(), (output / "firmware-tinypico.bin").read_bytes())
            self.assertEqual((output / "firmware.bin.manifest.json").read_bytes(),
                             (output / "firmware-tinypico.bin.manifest.json").read_bytes())

            names = package_release.release_assets("1.2.3", targets)
            lines = (output / "SHA256SUMS").read_text().splitlines()
            self.assertEqual([line.split("  ")[1] for line in lines], names)
            for line, name in zip(lines, names):
                self.assertEqual(line.split("  ")[0], hashlib.sha256((output / name).read_bytes()).hexdigest())
            self.assertEqual({path.name for path in output.iterdir()}, set(names) | {"SHA256SUMS"})

    def test_sign_phase_refuses_firmware_that_carries_another_targets_marker(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            _, private, header = signing_key(root)
            output = root / "firmware"
            output.mkdir()
            (output / "firmware-tinypico.bin").write_bytes(target_image("esp32-mini-1"))
            (output / "garage-controller-1.2.3-tinypico-usb.bin").write_bytes(b"usb")
            with self.assertRaisesRegex(ValueError, "does not identify as target tinypico"):
                package_release.sign_release(output, "1.2.3", ["tinypico"], private, header)
            self.assertEqual({path.name for path in output.iterdir()}, {
                "firmware-tinypico.bin", "garage-controller-1.2.3-tinypico-usb.bin"})

    def test_sign_phase_checks_every_image_before_signing_any(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            _, private, header = signing_key(root)
            output = root / "firmware"
            output.mkdir()
            (output / "firmware-tinypico.bin").write_bytes(target_image("tinypico"))
            (output / "firmware-esp32-mini-1.bin").write_bytes(target_image("tinypico"))
            for target in ("tinypico", "esp32-mini-1"):
                (output / f"garage-controller-1.2.3-{target}-usb.bin").write_bytes(b"usb")
            with self.assertRaisesRegex(ValueError, "firmware-esp32-mini-1.bin does not identify as target esp32-mini-1"):
                package_release.sign_release(output, "1.2.3", ["tinypico", "esp32-mini-1"], private, header)
            self.assertFalse(any(path.name.endswith(".manifest.json") for path in output.iterdir()))

    def test_sign_phase_refuses_a_target_list_without_the_legacy_target(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            _, private, header = signing_key(root)
            output = root / "firmware"
            output.mkdir()
            (output / "firmware-esp32-mini-1.bin").write_bytes(target_image("esp32-mini-1"))
            (output / "garage-controller-1.2.3-esp32-mini-1-usb.bin").write_bytes(b"usb")
            with self.assertRaisesRegex(ValueError, "firmware 1.1.0"):
                package_release.sign_release(output, "1.2.3", ["esp32-mini-1"], private, header)
            self.assertEqual({path.name for path in output.iterdir()}, {
                "firmware-esp32-mini-1.bin", "garage-controller-1.2.3-esp32-mini-1-usb.bin"})


if __name__ == "__main__":
    unittest.main()
