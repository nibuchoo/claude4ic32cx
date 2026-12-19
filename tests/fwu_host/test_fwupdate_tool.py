"""Tests for tools/fwupdate.py, including end-to-end transfers against the
device simulator (build/fwu_sim = the real fwu_proto.c on a fake flash).
Run via run.sh (needs build/fwu_sim)."""

import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import fwupdate  # noqa: E402

SIM = os.path.join(HERE, "build", "fwu_sim")


def ihex(records):
    """records: list of (address, bytes) -> Intel HEX text with type-04 records."""
    lines, upper = [], None
    for addr, data in records:
        for i in range(0, len(data), 16):
            a = addr + i
            if a >> 16 != upper:
                upper = a >> 16
                body = bytes([2, 0, 0, 4]) + struct.pack(">H", upper)
                lines.append(":" + (body + bytes([(-sum(body)) & 0xFF])).hex().upper())
            chunk = data[i:i + 16]
            body = bytes([len(chunk)]) + struct.pack(">H", a & 0xFFFF) + b"\x00" + chunk
            lines.append(":" + (body + bytes([(-sum(body)) & 0xFF])).hex().upper())
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"


class Framing(unittest.TestCase):
    def test_crc_check_value(self):
        self.assertEqual(fwupdate.crc16(b"123456789"), 0x29B1)

    def test_roundtrip_with_noise(self):
        frame = fwupdate.encode(fwupdate.T_DATA, b"\x01\x02\x03")
        dec = fwupdate.Decoder()
        frames = [f for b in b"FWU\r\n> " + frame for f in [dec.feed(b)] if f]
        self.assertEqual(frames, [(fwupdate.T_DATA, b"\x01\x02\x03")])

    def test_bad_crc_dropped(self):
        frame = bytearray(fwupdate.encode(fwupdate.T_END, b""))
        frame[-1] ^= 0xFF
        dec = fwupdate.Decoder()
        self.assertEqual([f for b in frame for f in [dec.feed(b)] if f], [])


class ImageLoading(unittest.TestCase):
    def test_hex_slices_block_and_fills_gaps(self):
        core1 = bytes(range(40)) + b"\x11" * 8
        text = ihex([
            (0x01000000, b"\xAA" * 8),            # boot stub: not part of any block image
            (0x01008000, b"\xBB" * 32),           # core0
            (0x010C0000, core1[:40]),             # core1 with a gap
            (0x010C0000 + 64, core1[40:]),
        ])
        with tempfile.NamedTemporaryFile("w", suffix=".hex", delete=False) as f:
            f.write(text)
        try:
            img = fwupdate.load_image(f.name, "core1")
            self.assertEqual(img, core1[:40] + b"\xFF" * 24 + core1[40:])
            self.assertEqual(fwupdate.load_image(f.name, "core0"), b"\xBB" * 32)
        finally:
            os.unlink(f.name)

    def test_bin_used_as_is(self):
        with tempfile.NamedTemporaryFile("wb", suffix=".bin", delete=False) as f:
            f.write(b"MET1" + b"\x00" * 10)
        try:
            self.assertEqual(fwupdate.load_image(f.name, "core1"), b"MET1" + b"\x00" * 10)
        finally:
            os.unlink(f.name)

    def test_core0_includes_dlms_block(self):
        # DLMS code (app_dlms.o) is linked at 0x01070000 inside the core0 image
        self.assertEqual(sorted(fwupdate.BLOCKS), ["core0", "core1"])
        self.assertEqual(fwupdate.BLOCKS["core0"], (0, 0x01008000, 0xB8000))
        text = ihex([(0x01008000, b"\xAA" * 16), (0x01070000, b"DLMS")])
        with tempfile.NamedTemporaryFile("w", suffix=".hex", delete=False) as f:
            f.write(text)
        try:
            img = fwupdate.load_image(f.name, "core0")
            self.assertEqual(len(img), 0x68000 + 4)
            self.assertEqual(img[:16], b"\xAA" * 16)
            self.assertEqual(img[0x68000:], b"DLMS")
        finally:
            os.unlink(f.name)

    def test_image_too_large_rejected(self):
        with tempfile.NamedTemporaryFile("wb", suffix=".bin", delete=False) as f:
            f.write(b"\x00" * (fwupdate.BLOCKS["core1"][2] + 1))
        try:
            with self.assertRaises(ValueError):
                fwupdate.load_image(f.name, "core1")
        finally:
            os.unlink(f.name)


class CorruptOnce:
    """Wraps a link and flips one byte in the n-th DATA frame written."""

    def __init__(self, link, nth):
        self.link, self.nth, self.count = link, nth, 0

    def write(self, data):
        if len(data) > 4 and data[1] == fwupdate.T_DATA:
            self.count += 1
            if self.count == self.nth:
                data = bytearray(data)
                data[10] ^= 0x55
        self.link.write(bytes(data))

    def read_byte(self, timeout):
        return self.link.read_byte(timeout)


class DropEndResponse:
    """Wraps a link and swallows the response frame (12 bytes) to END."""

    def __init__(self, link):
        self.link, self.drop = link, 0

    def write(self, data):
        if len(data) > 1 and data[1] == fwupdate.T_END:
            self.drop = 12
        self.link.write(data)

    def read_byte(self, timeout):
        while True:
            b = self.link.read_byte(timeout)
            if b is None or self.drop == 0:
                return b
            self.drop -= 1


@unittest.skipUnless(os.path.exists(SIM), "build/fwu_sim not built")
class EndToEnd(unittest.TestCase):
    def run_update(self, block, image, wrap=None, hot=False, with_core0=False):
        dump = tempfile.mktemp()
        proc = subprocess.Popen([SIM, dump], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        link = fwupdate.ProcessLink(proc)
        if wrap:
            link = wrap(link)
        try:
            fwupdate.update(link, block, image, timeout=1.0, log=lambda *a: None, hot=hot, hot_timeout=5.0)
        finally:
            proc.stdin.close()
            proc.wait(timeout=5)
            proc.stdout.close()
        with open(dump, "rb") as f:
            record, staging, core0 = f.read(512), f.read(0xB8000), f.read()
        os.unlink(dump)
        return (record, staging, core0) if with_core0 else (record, staging)

    def check_record(self, record, block, image):
        magic, version, block_id, dest, size, staging = struct.unpack("<6I", record[:24])
        self.assertEqual((magic, version), (0x52555746, 1))
        self.assertEqual(block_id, fwupdate.BLOCKS[block][0])
        self.assertEqual(dest, fwupdate.BLOCKS[block][1])
        self.assertEqual(size, len(image))
        self.assertEqual(staging, 0x01100000)
        self.assertEqual(record[24:56], hashlib.sha256(image).digest())

    def test_core0_update(self):
        image = os.urandom(1500)
        record, staging = self.run_update("core0", image)
        self.check_record(record, "core0", image)
        self.assertEqual(staging[:len(image)], image)

    def test_core1_update_page_aligned(self):
        image = os.urandom(2048)
        record, staging = self.run_update("core1", image)
        self.check_record(record, "core1", image)
        self.assertEqual(staging[:len(image)], image)

    def test_corrupted_frame_is_resent(self):
        image = os.urandom(3000)
        record, staging = self.run_update("core0", image, wrap=lambda l: CorruptOnce(l, 3))
        self.check_record(record, "core0", image)
        self.assertEqual(staging[:len(image)], image)

    def test_core0_hot_update_installs_without_reset(self):
        # END with the hot flag: the meter jumps to the bootloader, which installs
        # the image; the tool returns once the new Core0 reports the hot start
        image = os.urandom(5000)
        record, _, core0 = self.run_update("core0", image, hot=True, with_core0=True)
        self.assertEqual(record, b"\xFF" * 512)          # request done and cleared
        self.assertEqual(core0[:len(image)], image)
        self.assertEqual(core0[len(image):len(image) + 64], b"\xFF" * 64)

    def test_hot_update_lost_end_response(self):
        # The meter has already jumped: END is not resent, the hot start line decides
        image = os.urandom(1200)
        record, _, core0 = self.run_update("core0", image, hot=True, with_core0=True, wrap=DropEndResponse)
        self.assertEqual(record, b"\xFF" * 512)
        self.assertEqual(core0[:len(image)], image)

    def test_core0_staged_only_without_hot(self):
        image = os.urandom(1000)
        record, staging, core0 = self.run_update("core0", image, hot=False, with_core0=True)
        self.check_record(record, "core0", image)
        self.assertEqual(core0[:16], b"\x3C" * 16)        # old firmware (fake flash fill): nothing installed yet

    def test_hot_update_not_for_core1(self):
        with self.assertRaises(ValueError):
            fwupdate.update(None, "core1", b"\x00" * 16, hot=True, log=lambda *a: None)


class HotStartLine(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(fwupdate.parse_hot_start("FWU hot start: BL result 1, Core1 kept running"), 1)
        self.assertEqual(fwupdate.parse_hot_start("FWU hot start: BL result 2, Core1 kept running"), 2)
        self.assertIsNone(fwupdate.parse_hot_start("Time: 12:00:00"))


if __name__ == "__main__":
    unittest.main()
