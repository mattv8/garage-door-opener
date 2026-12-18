import tempfile
import unittest
import hashlib
from pathlib import Path
import zipfile

from tools import package_release


class ReleasePackageTests(unittest.TestCase):
    def test_archive_digest_contents_and_usb_image_are_checked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "artifact.zip"
            firmware = b"firmware"
            usb_name = "garage-controller-1.2.3-usb.bin"

            def make_archive(usb, extra=None):
                with zipfile.ZipFile(archive, "w") as zipped:
                    zipped.writestr("firmware.bin", firmware)
                    zipped.writestr(usb_name, usb)
                    if extra:
                        zipped.writestr(extra, b"bad")
                return "sha256:" + hashlib.sha256(archive.read_bytes()).hexdigest()

            digest = make_archive(b"\0" * 0x10000 + firmware)
            package_release.extract_artifact(archive, digest, root / "valid", "1.2.3")
            with self.assertRaises(ValueError):
                package_release.extract_artifact(archive, "sha256:" + "0" * 64, root / "bad", "1.2.3")
            for usb, extra in ((b"\0" * 0x10000 + b"wrong", None),
                               (b"\0" * 0x10000 + firmware, "../evil")):
                digest = make_archive(usb, extra)
                with self.assertRaises(ValueError):
                    package_release.extract_artifact(archive, digest, root / "invalid", "1.2.3")

    def test_version_must_match_exact_tag_and_header(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "version.h"
            header.write_text('#define FIRMWARE_VERSION "1.2.3"\n')
            self.assertEqual(package_release.release_version("v1.2.3", header), "1.2.3")
            for tag in ("1.2.3", "v01.2.3", "v1.2.3-rc1", "v1.2.4"):
                with self.subTest(tag=tag), self.assertRaises(ValueError):
                    package_release.release_version(tag, header)

    def test_signing_key_must_match_embedded_public_key(self):
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            key = ec.generate_private_key(ec.SECP256R1())
            private = root / "private.pem"
            private.write_bytes(key.private_bytes(serialization.Encoding.PEM,
                serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
            header = root / "public.h"
            header.write_bytes(key.public_key().public_bytes(
                serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
            package_release.verify_key(private, header)
            other = ec.generate_private_key(ec.SECP256R1())
            header.write_bytes(other.public_key().public_bytes(
                serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
            with self.assertRaises(ValueError):
                package_release.verify_key(private, header)

    def test_checksums_cover_only_release_assets(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("firmware.bin", "firmware.bin.manifest.json", "garage-controller-1.2.3-usb.bin"):
                (root / name).write_bytes(name.encode())
            package_release.write_checksums(root, "1.2.3")
            lines = (root / "SHA256SUMS").read_text().splitlines()
            self.assertEqual(len(lines), 3)
            self.assertTrue(all(len(line.split("  ")[0]) == 64 for line in lines))
