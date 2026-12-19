"""Tests for tools/mergehex.py (combine bootloader + Core0 + raw .bin images for programming)."""

import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import fwupdate  # noqa: E402
import mergehex  # noqa: E402
from test_fwupdate_tool import ihex  # noqa: E402


def tmp(data, suffix):
    mode = "wb" if isinstance(data, bytes) else "w"
    f = tempfile.NamedTemporaryFile(mode, suffix=suffix, delete=False)
    f.write(data)
    f.close()
    return f.name


class MergeHex(unittest.TestCase):
    def setUp(self):
        self.files = []

    def tearDown(self):
        for f in self.files:
            os.unlink(f)

    def mk(self, data, suffix):
        self.files.append(tmp(data, suffix))
        return self.files[-1]

    def test_merge_hex_and_bin(self):
        bl = self.mk(ihex([(0x01000000, b"\x01" * 40)]), ".hex")
        core0 = self.mk(ihex([(0x01008000, b"\x02" * 20), (0x010C0000, b"\x03" * 5)]), ".hex")
        raw = self.mk(b"RAW!" + b"\x04" * 300, ".bin")
        out = self.mk("", ".hex")
        mergehex.merge([bl, core0, raw + "@0x010D0000"], out)
        mem = fwupdate.parse_hex(out)
        self.assertEqual(len(mem), 40 + 20 + 5 + 304)
        self.assertEqual(mem[0x01000000], 1)
        self.assertEqual(mem[0x01008013], 2)
        self.assertEqual(mem[0x010C0004], 3)
        self.assertEqual(bytes(mem[0x010D0000 + i] for i in range(4)), b"RAW!")

    def test_overlap_rejected(self):
        a = self.mk(ihex([(0x01000000, b"\x01" * 16)]), ".hex")
        b = self.mk(ihex([(0x01000008, b"\x02" * 16)]), ".hex")
        with self.assertRaises(ValueError):
            mergehex.merge([a, b], self.mk("", ".hex"))

    def test_ram_content_rejected(self):
        a = self.mk(ihex([(0x01000000, bytes([1]) * 16), (0x20000274, bytes([0x10, 0xB5]))]), ".hex")
        with self.assertRaises(ValueError):
            mergehex.merge([a], self.mk("", ".hex"))

    def test_bin_needs_address(self):
        with self.assertRaises(ValueError):
            mergehex.merge([self.mk(b"\x00", ".bin")], self.mk("", ".hex"))


if __name__ == "__main__":
    unittest.main()
