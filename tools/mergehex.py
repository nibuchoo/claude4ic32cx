#!/usr/bin/env python3
"""Combines images into one Intel HEX file for programming, refusing overlaps.

  python mergehex.py -o demo.hex bootloader.hex core0.production.hex

A .bin input needs its load address (file.bin@0xADDRESS).
"""

import argparse
import sys

from fwupdate import parse_hex


def load(spec):
    if "@" in spec:
        path, addr = spec.rsplit("@", 1)
        with open(path, "rb") as f:
            return {int(addr, 0) + i: b for i, b in enumerate(f.read())}
    if spec.lower().endswith(".hex"):
        return parse_hex(spec)
    raise ValueError("%s: binary input needs @address" % spec)


def write_hex(mem, path):
    lines, upper = [], None
    addrs = sorted(mem)
    i = 0
    while i < len(addrs):
        start = addrs[i]
        chunk = [mem[start]]
        while (i + len(chunk) < len(addrs) and len(chunk) < 16 and addrs[i + len(chunk)] == start + len(chunk)
               and (start + len(chunk)) & 0xFFFF):
            chunk.append(mem[start + len(chunk)])
        if start >> 16 != upper:
            upper = start >> 16
            rec = bytes([2, 0, 0, 4, upper >> 8, upper & 0xFF])
            lines.append(":" + (rec + bytes([(-sum(rec)) & 0xFF])).hex().upper())
        rec = bytes([len(chunk), (start >> 8) & 0xFF, start & 0xFF, 0]) + bytes(chunk)
        lines.append(":" + (rec + bytes([(-sum(rec)) & 0xFF])).hex().upper())
        i += len(chunk)
    lines.append(":00000001FF")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def merge(inputs, output):
    mem = {}
    for spec in inputs:
        part = load(spec)
        ram = [x for x in part if 0x20000000 <= x < 0x30000000]
        if ram:
            raise ValueError("%s contains RAM content at 0x%08X (not programmable)" % (spec, min(ram)))
        clash = mem.keys() & part.keys()
        if clash:
            raise ValueError("%s overlaps at 0x%08X" % (spec, min(clash)))
        mem.update(part)
    write_hex(mem, output)
    return mem


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("inputs", nargs="+", help="file.hex or file.bin@0xADDRESS")
    args = ap.parse_args()
    mem = merge(args.inputs, args.output)
    print("%s: %d bytes, 0x%08X-0x%08X" % (args.output, len(mem), min(mem), max(mem)))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as e:
        sys.exit("error: %s" % e)
