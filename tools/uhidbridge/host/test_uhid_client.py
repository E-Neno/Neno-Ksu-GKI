import unittest
from pathlib import Path

from uhid_client import build_mapper, parse_args


class UhidClientTests(unittest.TestCase):
    def test_dpapi_store_mode_and_ncm_source_defaults(self):
        args = parse_args(["--credential-store", "host.mbcred"])
        self.assertEqual(args.credential_store, Path("host.mbcred"))
        self.assertEqual(args.host, "192.168.42.1")
        self.assertEqual(args.port, 27444)
        self.assertEqual(args.source_address, "192.168.42.2")

    def test_manual_tls_requires_complete_arguments(self):
        with self.assertRaises(SystemExit):
            parse_args(["--ca", "ca.pem", "--cert", "client.pem"])

    def test_cli_crop_is_used_by_mapper(self):
        args = parse_args([
            "--credential-store", "host.mbcred",
            "--device-width", "1440",
            "--device-height", "3200",
            "--rotation", "90",
            "--crop-left", "100",
            "--crop-top", "20",
            "--crop-right", "3100",
            "--crop-bottom", "1420",
        ])
        mapper = build_mapper(args, {"max_x": 4095, "max_y": 4095})
        self.assertEqual(mapper.display_size, (3200, 1440))
        self.assertEqual(mapper.map_pixel(100, 20), (0, 4095))
        self.assertEqual(mapper.map_pixel(3099, 1419), (4095, 0))


if __name__ == "__main__":
    unittest.main()
