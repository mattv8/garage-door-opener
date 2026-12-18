import importlib.util
import pathlib
import json
import tempfile
import types
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location(
    "provision", pathlib.Path(__file__).parents[1] / "tools" / "provision.py"
)
provision = importlib.util.module_from_spec(spec)
spec.loader.exec_module(provision)


class ProvisionTests(unittest.TestCase):
    def test_status_response_requires_connected_wifi(self):
        self.assertTrue(provision.connected({"connected": True, "ip": "192.168.1.2"}))
        self.assertFalse(provision.connected({"connected": True, "ip": "0.0.0.0"}))
        self.assertFalse(provision.connected({"connected": False, "ip": "192.168.1.2"}))

    def test_certificate_has_expected_san(self):
        from cryptography import x509
        cert, key, token = provision.generate_identity()
        parsed = x509.load_pem_x509_certificate(cert.encode())
        san = parsed.extensions.get_extension_for_class(x509.SubjectAlternativeName)
        self.assertIn("garage-controller.local", san.value.get_values_for_type(x509.DNSName))
        self.assertIn("PRIVATE KEY", key)
        self.assertEqual(len(token), 64)

    def test_status_command_reads_serial_without_credentials(self):
        class Port:
            def __enter__(self):
                return self

            def __exit__(self, *args):
                pass

            def reset_input_buffer(self):
                pass

            def write(self, data):
                self.message = json.loads(data)

            def readline(self):
                return b'{"connected":true,"ip":"192.168.1.2","version":"1","mqtt":false}\n'

        port = Port()
        with mock.patch.dict("sys.modules", {"serial": types.SimpleNamespace(Serial=lambda *a, **k: port)}):
            with mock.patch("builtins.print") as output:
                self.assertEqual(provision.main(["--port", "test", "--status"]), 0)
        self.assertEqual(port.message, {"command": "status"})
        self.assertEqual(json.loads(output.call_args.args[0])["ip"], "192.168.1.2")

    def test_persist_identity_is_private(self):
        with tempfile.TemporaryDirectory() as directory:
            with mock.patch.object(provision, "CONFIG_DIR", pathlib.Path(directory) / "config"):
                provision.persist_identity("certificate", "token")
                self.assertEqual((provision.CONFIG_DIR / "token").read_text(), "token\n")
                self.assertEqual((provision.CONFIG_DIR / "cert.pem").stat().st_mode & 0o777, 0o600)
                self.assertEqual(provision.CONFIG_DIR.stat().st_mode & 0o777, 0o700)

    def test_rejected_configuration_returns_failure(self):
        port = mock.MagicMock()
        port.__enter__.return_value = port
        serial = types.SimpleNamespace(Serial=lambda *a, **k: port)
        with mock.patch.dict("sys.modules", {"serial": serial}), \
             mock.patch.dict("os.environ", {"WIFI_SSID": "secret-ssid", "WIFI_PASSWORD": "secret-password"}), \
             mock.patch.object(provision, "wait_for_ready"), \
             mock.patch.object(provision, "request", return_value={"error": "busy"}), \
             mock.patch("builtins.print") as output:
            self.assertEqual(provision.main(["--port", "test"]), 1)
        self.assertNotIn("secret", str(output.call_args_list))

    def test_request_ignores_echo_and_unrelated_json(self):
        port = mock.Mock()
        port.readline.side_effect = [b'{"command":"status","secret":"hidden"}\n',
                                     b'{"connected":true,"ip":"10.0.0.2","version":"1","mqtt":false}\n']
        response = provision.request(port, {"command": "status"})
        self.assertEqual(set(response), {"connected", "ip", "version", "mqtt"})

    def test_status_preserves_optional_boot_and_readiness_fields(self):
        port = mock.Mock()
        port.readline.return_value = (
            b'{"connected":false,"ip":"0.0.0.0","version":"1",'
            b'"mqtt":false,"ota_pending":true,"ota_healthy":true,"relay_ready":false,'
            b'"untrusted":"do not print"}\n'
        )
        response = provision.request(port, {"command": "status"})
        self.assertTrue(response["ota_pending"])
        self.assertTrue(response["ota_healthy"])
        self.assertFalse(response["relay_ready"])
        self.assertNotIn("untrusted", response)

    def test_status_preserves_unknown_ota_state(self):
        port = mock.Mock()
        port.readline.return_value = (
            b'{"connected":false,"ip":"0.0.0.0","version":"1","mqtt":false,'
            b'"ota_pending":null}\n'
        )
        self.assertIsNone(provision.request(port, {"command": "status"})["ota_pending"])

    def test_rotation_rejection_preserves_existing_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            with mock.patch.object(provision, "CONFIG_DIR", pathlib.Path(directory)):
                provision.persist_identity("old cert", "old token")
                provision.stage_identity("new cert", "new token")
                provision.discard_pending_identity()
                self.assertEqual((pathlib.Path(directory) / "cert.pem").read_text(), "old cert")
                self.assertEqual((pathlib.Path(directory) / "token").read_text(), "old token\n")

    def test_pending_identity_remains_until_promotion(self):
        with tempfile.TemporaryDirectory() as directory:
            with mock.patch.object(provision, "CONFIG_DIR", pathlib.Path(directory)):
                provision.persist_identity("old", "old")
                provision.stage_identity("new", "new")
                self.assertEqual((pathlib.Path(directory) / "cert.pending").read_text(), "new")
                self.assertEqual((pathlib.Path(directory) / "cert.pem").read_text(), "old")
                provision.promote_pending_identity()
                self.assertEqual((pathlib.Path(directory) / "cert.pem").read_text(), "new")

    def test_rotation_timeout_keeps_pending_and_old_pair(self):
        port = mock.MagicMock()
        port.__enter__.return_value = port
        serial = types.SimpleNamespace(Serial=lambda *a, **k: port)
        with tempfile.TemporaryDirectory() as directory, \
             mock.patch.object(provision, "CONFIG_DIR", pathlib.Path(directory)), \
             mock.patch.dict("sys.modules", {"serial": serial}), \
             mock.patch.dict("os.environ", {"WIFI_SSID": "ssid", "WIFI_PASSWORD": "password"}), \
             mock.patch.object(provision, "wait_for_ready"), \
             mock.patch.object(provision, "generate_identity", return_value=("new cert", "private", "new token")), \
             mock.patch.object(provision, "request", side_effect=TimeoutError("timeout")), \
             mock.patch("builtins.print"):
            provision.persist_identity("old cert", "old token")
            self.assertEqual(provision.main(["--port", "test", "--init-ota"]), 1)
            self.assertEqual((pathlib.Path(directory) / "cert.pem").read_text(), "old cert")
            self.assertEqual((pathlib.Path(directory) / "token.pending").read_text(), "new token\n")

    def test_readiness_retries_status(self):
        with mock.patch.object(provision, "request", side_effect=[TimeoutError(), {"connected": False}]) as call:
            self.assertEqual(provision.wait_for_ready(mock.Mock()), {"connected": False})
        self.assertEqual(call.call_count, 2)


if __name__ == "__main__":
    unittest.main()
