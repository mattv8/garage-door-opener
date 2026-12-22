import hashlib
import base64
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from tools import sign_firmware
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import upload_ota

VERSION_MARKER = b"garage-door-opener:firmware-version:"
TARGET_MARKER = b"garage-door-opener:firmware-target:"
ACCEPTED_TARGETS = ["a", "7", "tinypico", "esp32-mini-1", "board_2", "a" * 31]
REJECTED_TARGETS = [
    "", "a" * 32, "TinyPICO", "-tinypico", "tinypico-", "_x", "x_", "tiny pico", "tiny.pico",
    "tiny/pico", "tinypico\n", "tin\u00ffpico",
]


def target_image(target: str, body: bytes = b"image", version: str = "1.2.3") -> bytes:
    return body + VERSION_MARKER + version.encode() + b"\0" + TARGET_MARKER + target.encode() + b"\0"


def private_key_file(directory: Path, key) -> Path:
    path = directory / "key.pem"
    path.write_bytes(key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption()))
    return path


class ManifestTests(unittest.TestCase):
    def test_manifest_binds_target_version_size_and_digest(self):
        image = b"firmware"
        expected = (
            "tinypico\n1.2.3\n8\n"
            + hashlib.sha256(image).hexdigest()
            + "\n"
        ).encode()
        self.assertEqual(sign_firmware.manifest(image, "1.2.3", "tinypico"), expected)
        other = sign_firmware.manifest(image, "1.2.3", "esp32-mini-1")
        self.assertEqual(other.split(b"\n", 1)[1], expected.split(b"\n", 1)[1])
        self.assertTrue(other.startswith(b"esp32-mini-1\n"))

    def test_invalid_version_is_rejected(self):
        for version in ("1.2", "1.2.3\nother", "01.2.3", "1.2.3.4"):
            with self.subTest(version=version), self.assertRaises(ValueError):
                sign_firmware.manifest(b"image", version, "tinypico")

    def test_invalid_target_is_rejected_by_manifest_and_image_marker(self):
        for target in REJECTED_TARGETS:
            with self.subTest(target=target), self.assertRaises(ValueError):
                sign_firmware.manifest(b"image", "1.2.3", target)
            with self.subTest(target=target, reader=True), self.assertRaises(ValueError):
                sign_firmware.image_target(TARGET_MARKER + target.encode("utf-8") + b"\0")

    def test_valid_target_is_accepted_by_manifest_and_image_marker(self):
        for target in ACCEPTED_TARGETS:
            with self.subTest(target=target):
                self.assertTrue(sign_firmware.manifest(b"image", "1.2.3", target).startswith(target.encode() + b"\n"))
                self.assertEqual(sign_firmware.image_target(TARGET_MARKER + target.encode() + b"\0"), target)

    def test_image_target_reads_the_single_marker(self):
        self.assertEqual(sign_firmware.image_target(b"x" + TARGET_MARKER + b"esp32-mini-1\0"), "esp32-mini-1")
        for image in (
            b"no marker here",
            TARGET_MARKER + b"a\0" + TARGET_MARKER + b"a\0",
            TARGET_MARKER + b"a",
        ):
            with self.subTest(image=image[:40]), self.assertRaises(ValueError):
                sign_firmware.image_target(image)

    def test_signer_refuses_each_malformed_marker_for_its_own_reason(self):
        key = ec.generate_private_key(ec.SECP256R1())
        target = TARGET_MARKER + b"tinypico\0"
        good_version = VERSION_MARKER + b"1.2.3\0"
        cases = {
            "firmware version marker": (
                b"image" + target,
                VERSION_MARKER + b"1.2.2\0" + target,
                VERSION_MARKER + b"1.2.3" + target,
                good_version + good_version + target,
            ),
            "target marker": (
                good_version,
                good_version + target + target,
            ),
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            key_path = private_key_file(root, key)
            command = [sys.executable, "tools/sign_firmware.py", str(image),
                       "--version", "1.2.3", "--key", str(key_path)]
            for message, contents_list in cases.items():
                for contents in contents_list:
                    with self.subTest(contents=contents):
                        image.write_bytes(contents)
                        result = subprocess.run(command, capture_output=True, text=True)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn(message, result.stderr)
                        self.assertNotIn("Traceback", result.stderr)
            image.write_bytes(target_image("tinypico"))
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)

    def test_signer_writes_the_images_target_into_the_manifest(self):
        key = ec.generate_private_key(ec.SECP256R1())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            image.write_bytes(target_image("esp32-mini-1"))
            key_path = private_key_file(root, key)
            subprocess.run([sys.executable, "tools/sign_firmware.py", str(image),
                            "--version", "1.2.3", "--key", str(key_path)], check=True, capture_output=True)
            metadata = json.loads(Path(str(image) + ".manifest.json").read_text())
            self.assertEqual(metadata["target"], "esp32-mini-1")

    def test_signature_rejects_tampered_image_and_version(self):
        key = ec.generate_private_key(ec.SECP256R1())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            contents = target_image("tinypico", b"image")
            image.write_bytes(contents)
            key_path = private_key_file(root, key)
            subprocess.run([sys.executable, "tools/sign_firmware.py", str(image),
                            "--version", "1.2.3", "--key", str(key_path)],
                           check=True, capture_output=True)
            metadata = json.loads(Path(str(image) + ".manifest.json").read_text())
            signature = base64.b64decode(metadata["signature"])
            key.public_key().verify(signature, sign_firmware.manifest(contents, "1.2.3", "tinypico"),
                                    ec.ECDSA(hashes.SHA256()))
            for changed_image, changed_version in ((contents + b"x", "1.2.3"), (contents, "1.2.4")):
                with self.subTest(version=changed_version), self.assertRaises(InvalidSignature):
                    key.public_key().verify(signature, sign_firmware.manifest(changed_image, changed_version, "tinypico"),
                                            ec.ECDSA(hashes.SHA256()))

    def test_signature_does_not_verify_for_another_target(self):
        key = ec.generate_private_key(ec.SECP256R1())
        contents = target_image("tinypico")
        signature = key.sign(sign_firmware.manifest(contents, "1.2.3", "tinypico"), ec.ECDSA(hashes.SHA256()))
        key.public_key().verify(signature, sign_firmware.manifest(contents, "1.2.3", "tinypico"),
                                ec.ECDSA(hashes.SHA256()))
        with self.assertRaises(InvalidSignature):
            key.public_key().verify(signature, sign_firmware.manifest(contents, "1.2.3", "esp32-mini-1"),
                                    ec.ECDSA(hashes.SHA256()))

    def test_address_connects_to_ipv4_but_verifies_hostname(self):
        context = Mock()
        raw_socket = Mock()
        context.wrap_socket.return_value = Mock()
        with patch("socket.create_connection", return_value=raw_socket) as create:
            connection = upload_ota.DeviceConnection("garage-controller.local", "192.0.2.3", context)
            connection.connect()
        create.assert_called_once()
        self.assertEqual(create.call_args.args[0], ("192.0.2.3", 443))
        self.assertEqual(context.wrap_socket.call_args.kwargs["server_hostname"], "garage-controller.local")

    def test_uploader_invalid_address_is_rejected_without_traceback(self):
        result = subprocess.run([sys.executable, "tools/upload_ota.py", "--address", "not-an-ip"],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn("Traceback", result.stderr)

    def test_uploader_refuses_manifest_for_another_target_before_credentials(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            contents = target_image("esp32-mini-1")
            image.write_bytes(contents)
            metadata = {
                "target": "tinypico", "version": "1.2.3", "size": len(contents),
                "sha256": hashlib.sha256(contents).hexdigest(), "signature": "AA==",
            }
            manifest_path = root / "firmware.bin.manifest.json"
            manifest_path.write_text(json.dumps(metadata))
            result = subprocess.run([sys.executable, "tools/upload_ota.py", str(image),
                                     "--cert", str(root / "missing.pem"), "--token", str(root / "missing")],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("manifest does not match firmware", result.stderr)
            self.assertNotIn("Traceback", result.stderr)

    def test_cli_missing_image_reports_error_without_traceback(self):
        with tempfile.TemporaryDirectory() as directory:
            missing = str(Path(directory) / "missing.bin")
            for command in ("sign_firmware.py", "upload_ota.py"):
                result = subprocess.run([sys.executable, "tools/" + command, missing],
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("Traceback", result.stderr)
                self.assertIn("missing.bin", result.stderr)

    def test_cli_without_image_argument_is_a_usage_error(self):
        for command in ("sign_firmware.py", "upload_ota.py"):
            with self.subTest(command=command):
                result = subprocess.run([sys.executable, "tools/" + command], capture_output=True, text=True)
                self.assertEqual(result.returncode, 2)
                self.assertIn("usage:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
