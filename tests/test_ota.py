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


class ManifestTests(unittest.TestCase):
    def test_manifest_binds_target_version_size_and_digest(self):
        image = b"firmware"
        expected = (
            "tinypico\n1.2.3\n8\n"
            + hashlib.sha256(image).hexdigest()
            + "\n"
        ).encode()
        self.assertEqual(sign_firmware.manifest(image, "1.2.3"), expected)

    def test_invalid_version_is_rejected(self):
        for version in ("1.2", "1.2.3\nother", "01.2.3", "1.2.3.4"):
            with self.subTest(version=version), self.assertRaises(ValueError):
                sign_firmware.manifest(b"image", version)

    def test_signer_refuses_missing_mismatched_or_multiple_image_markers(self):
        key = ec.generate_private_key(ec.SECP256R1())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            key_path = root / "key.pem"
            key_path.write_bytes(key.private_bytes(
                serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                serialization.NoEncryption()))
            marker = b"garage-door-opener:firmware-version:"
            command = [sys.executable, "tools/sign_firmware.py", str(image),
                       "--version", "1.2.3", "--key", str(key_path)]
            for contents in (b"image", marker + b"1.2.2\0",
                             marker + b"1.2.3", marker + b"1.2.3\0" + marker + b"1.2.3\0"):
                image.write_bytes(contents)
                self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            image.write_bytes(b"image" + marker + b"1.2.3\0")
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)

    def test_signature_rejects_tampered_image_and_version(self):
        key = ec.generate_private_key(ec.SECP256R1())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            image = root / "firmware.bin"
            key_path = root / "key.pem"
            contents = b"imagegarage-door-opener:firmware-version:1.2.3\0"
            image.write_bytes(contents)
            key_path.write_bytes(key.private_bytes(
                serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                serialization.NoEncryption()))
            subprocess.run([sys.executable, "tools/sign_firmware.py", str(image),
                            "--version", "1.2.3", "--key", str(key_path)],
                           check=True, capture_output=True)
            metadata = json.loads(Path(str(image) + ".manifest.json").read_text())
            signature = base64.b64decode(metadata["signature"])
            key.public_key().verify(signature, sign_firmware.manifest(contents, "1.2.3"),
                                    ec.ECDSA(hashes.SHA256()))
            for changed_image, changed_version in ((contents + b"x", "1.2.3"), (contents, "1.2.4")):
                with self.subTest(version=changed_version), self.assertRaises(InvalidSignature):
                    key.public_key().verify(signature, sign_firmware.manifest(changed_image, changed_version),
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

    def test_cli_missing_image_reports_error_without_traceback(self):
        with tempfile.TemporaryDirectory() as directory:
            missing = str(Path(directory) / "missing.bin")
            for command in ("sign_firmware.py", "upload_ota.py"):
                result = subprocess.run([sys.executable, "tools/" + command, missing],
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("Traceback", result.stderr)
                self.assertIn("missing.bin", result.stderr)


if __name__ == "__main__":
    unittest.main()
