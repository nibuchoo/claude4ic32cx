#!/usr/bin/env python3
"""Sends a block image (core0 / core1) to the meter over a serial port.

The meter receives it into the IFLASH1 staging area through the console
command FWU, checks the SHA-256 and writes an update request record; the
bootloader installs it on the next reset. Protocol: apps/metering_demo/src/fwu_proto.h.

Examples:
  python fwupdate.py --port COM5 --block core1 --image ../apps/metering_demo/MTSH_metering_demo_v2_20260630.X/dist/pic32cxmtsh_db/production/MTSH_metering_demo_v2_20260630.X.production.hex
  python fwupdate.py --port COM5 --block core0 --image ../apps/metering_demo/MTC_metering_demo_v2_20260413.X/dist/pic32cxmtc_db/production/MTC_metering_demo_v2_20260413.X.production.hex

core0 covers 0x01008000-0x010BFFFF: Core0 and the DLMS code (app_dlms.o at
0x01070000) are one image and are always updated together.

Needs pyserial (pip install pyserial).
"""

import argparse
import hashlib
import queue
import struct
import sys
import threading
import time

SOF = 0xA5
T_START, T_DATA, T_END, T_ABORT, T_RESP, T_READY = 0x01, 0x02, 0x03, 0x04, 0x80, 0x81
PAGE = 512
STATUS = {0: "OK", 2: "BAD_STATE", 3: "BAD_PARAM", 4: "BAD_OFFSET", 5: "FLASH", 6: "HASH"}

# name: (block id, start address, size) -- must match src/fw_update_if.h
BLOCKS = {
    "core0": (0, 0x01008000, 0xB8000),     # Core0 416 KB + DLMS 320 KB
    "core1": (2, 0x010C0000, 0x10000),
}


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def encode(ftype, payload):
    body = bytes([ftype]) + struct.pack("<H", len(payload)) + payload
    return bytes([SOF]) + body + struct.pack("<H", crc16(body))


class Decoder:
    """Byte-wise frame decoder; skips console text and bad frames."""

    def __init__(self):
        self.buf = None

    def feed(self, b):
        if self.buf is None:
            if b == SOF:
                self.buf = bytearray()
            return None
        self.buf.append(b)
        if len(self.buf) < 3:
            return None
        length = self.buf[1] | (self.buf[2] << 8)
        if length > 4 + PAGE:
            self.buf = None
            return None
        if len(self.buf) < 3 + length + 2:
            return None
        body, crc = bytes(self.buf[:3 + length]), self.buf[3 + length] | (self.buf[4 + length] << 8)
        self.buf = None
        return (body[0], body[3:]) if crc16(body) == crc else None


def parse_hex(path):
    """Intel HEX -> {address: byte}."""
    mem, upper = {}, 0
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith(":"):
                continue
            rec = bytes.fromhex(line[1:])
            if sum(rec) & 0xFF:
                raise ValueError("bad checksum: " + line)
            n, addr, rtype, data = rec[0], (rec[1] << 8) | rec[2], rec[3], rec[4:4 + rec[0]]
            if rtype == 0:
                for i in range(n):
                    mem[upper + addr + i] = data[i]
            elif rtype == 4:
                upper = ((data[0] << 8) | data[1]) << 16
            elif rtype == 2:
                upper = ((data[0] << 8) | data[1]) << 4
    return mem


def load_image(path, block):
    """.bin: used as is. .hex: bytes of the block's address range, up to the
    last programmed byte, gaps filled with 0xFF."""
    _, start, size = BLOCKS[block]
    if path.lower().endswith(".hex"):
        mem = parse_hex(path)
        used = [a for a in mem if start <= a < start + size]
        if not used:
            raise ValueError("no data for %s in %s" % (block, path))
        image = bytes(mem.get(a, 0xFF) for a in range(start, max(used) + 1))
    else:
        with open(path, "rb") as f:
            image = f.read()
    if not image or len(image) > size:
        raise ValueError("%s image size %d not in 1..%d" % (block, len(image), size))
    return image


class SerialLink:
    def __init__(self, port, baud):
        import serial
        # Timeout is set once: changing ser.timeout reconfigures the whole port
        # (SetCommState) and, done per byte, corrupted data from the MCP2200.
        self.ser = serial.Serial(port, baud, timeout=0.01)
        self.rx_tail = bytearray()      # last bytes received (diagnostics)

    def write(self, data):
        self.ser.write(data)

    def read_byte(self, timeout):
        deadline = time.monotonic() + timeout
        while True:
            b = self.ser.read(1)
            if b:
                self.rx_tail += b
                del self.rx_tail[:-64]
                return b[0]
            if time.monotonic() >= deadline:
                return None


class ProcessLink:
    """Link to a simulator process over stdin/stdout (tests)."""

    def __init__(self, proc):
        self.proc, self.q = proc, queue.Queue()
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        while True:
            b = self.proc.stdout.read(1)
            if not b:
                return
            self.q.put(b[0])

    def write(self, data):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def read_byte(self, timeout):
        try:
            return self.q.get(timeout=timeout)
        except queue.Empty:
            return None


def wait_frame(link, timeout):
    dec, deadline = Decoder(), time.monotonic() + timeout
    while time.monotonic() < deadline:
        b = link.read_byte(max(0.0, deadline - time.monotonic()))
        if b is not None:
            frame = dec.feed(b)
            if frame:
                return frame
    return None


def request(link, ftype, payload, timeout, retries=3):
    """Sends a request until a matching response arrives -> (status, expected)."""
    for _ in range(retries + 1):
        link.write(encode(ftype, payload))
        deadline = time.monotonic() + timeout
        while True:
            frame = wait_frame(link, max(0.0, deadline - time.monotonic()))
            if frame is None:
                break   # timeout: resend
            rtype, data = frame
            if rtype == T_RESP and len(data) == 6 and data[0] == ftype:
                return data[1], struct.unpack("<I", data[2:6])[0]
    raise TimeoutError("no response to request 0x%02X" % ftype)


def update(link, block, image, timeout=2.0, log=print):
    block_id = BLOCKS[block][0]
    digest = hashlib.sha256(image).digest()
    log("%s: %d bytes, SHA-256 %s" % (block, len(image), digest.hex()))

    link.write(b"FWU\r")
    while True:
        frame = wait_frame(link, 5.0)
        if frame is None:
            raise TimeoutError("meter did not enter FWU mode")
        if frame[0] == T_READY:
            break

    status, _ = request(link, T_START, struct.pack("<BI", block_id, len(image)) + digest, timeout=30.0)
    if status:
        raise RuntimeError("START rejected: " + STATUS.get(status, str(status)))

    offset, t0 = 0, time.monotonic()
    while offset < len(image):
        chunk = image[offset:offset + PAGE]
        status, expected = request(link, T_DATA, struct.pack("<I", offset) + chunk, timeout)
        if status == 4:             # BAD_OFFSET: continue where the meter is
            offset = expected
            continue
        if status:
            raise RuntimeError("DATA @0x%X rejected: %s" % (offset, STATUS.get(status, str(status))))
        offset += len(chunk)
        log("\r  %6d / %d bytes" % (offset, len(image)), end="") if log is print else None
    if log is print:
        print(" (%.1f s)" % (time.monotonic() - t0))

    status, _ = request(link, T_END, b"", timeout=30.0)
    if status:
        raise RuntimeError("END rejected: " + STATUS.get(status, str(status)))
    log("staged and verified; reset the meter to install (bootloader)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port, e.g. COM5")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--block", required=True, choices=sorted(BLOCKS))
    ap.add_argument("--image", required=True, help=".hex (sliced to the block) or .bin")
    args = ap.parse_args()

    image = load_image(args.image, args.block)
    link = SerialLink(args.port, args.baud)
    try:
        update(link, args.block, image)
    except (TimeoutError, RuntimeError):
        print("\nlast bytes from the meter before the failure: %s" % (link.rx_tail.hex(" ") or "(none)"))
        # Show what the meter prints next: a boot log means it was reset,
        # "FWU diag" / "FWU: no image staged" (after its 10 s idle timeout) means it is alive.
        print("no response; meter output for the next 12 s:")
        end, text = time.monotonic() + 12.0, bytearray()
        while time.monotonic() < end:
            b = link.read_byte(0.2)
            if b is not None:
                text.append(b)
        print(text.decode("ascii", "replace") or "(nothing)")
        raise


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, TimeoutError, ValueError) as e:
        sys.exit("error: %s" % e)
