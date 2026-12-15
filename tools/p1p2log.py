#!/usr/bin/env python3
# Summarise P1/P2 packets from an `esphome logs` capture (VERY_VERBOSE).
#   p1p2log.py summary FILE          per type: count, lengths, varying bytes
#   p1p2log.py diff FILE_A FILE_B    payload bytes that differ between captures
#   p1p2log.py strip FILE            only the bus lines, for docs/captures/
import re
import sys
from collections import Counter, defaultdict

PKT_RE = re.compile(r"pkt=\[([0-9a-f ]+)\]")
KEEP_RE = re.compile(r"\]\[(homebus|daikin_ducted[^:\]]*):")


def crc_table():
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xD9 if c & 1 else c >> 1
        table.append(c)
    return table


CRC_TABLE = crc_table()


def crc(data):
    c = 0
    for b in data:
        c = CRC_TABLE[c ^ b]
    return c


def packets(path):
    """Yield each packet in the file as a tuple of ints."""
    with open(path, errors="replace") as f:
        for line in f:
            m = PKT_RE.search(line)
            if m:
                yield tuple(int(x, 16) for x in m.group(1).split())


def key(pkt):
    return pkt[:3]


def fmt(data):
    return " ".join(f"{b:02x}" for b in data)


def group(path):
    """Map header -> Counter of payloads (header and CRC removed)."""
    groups = defaultdict(Counter)
    bad = 0
    total = 0
    for pkt in packets(path):
        total += 1
        if len(pkt) < 4 or crc(pkt[:-1]) != pkt[-1]:
            bad += 1
            continue
        groups[key(pkt)][pkt[3:-1]] += 1
    return groups, total, bad


def varying(payloads):
    """Payload indexes that take more than one value, with the values seen."""
    seen = defaultdict(set)
    for p in payloads:
        for i, b in enumerate(p):
            seen[i].add(b)
    return {i: sorted(v) for i, v in sorted(seen.items()) if len(v) > 1}


def summary(path):
    groups, total, bad = group(path)
    print(f"{path}: {total} packets, {bad} CRC errors")
    for hdr in sorted(groups, key=lambda h: (h[2], h[1], h[0])):
        payloads = groups[hdr]
        count = sum(payloads.values())
        lengths = sorted({len(p) for p in payloads})
        print(f"\n{fmt(hdr)}  count={count}  payload_len={lengths}"
              f"  distinct={len(payloads)}")
        for p, n in payloads.most_common(4):
            print(f"  {n:5d}  {fmt(p)}")
        for i, vals in varying(payloads).items():
            print(f"         byte {i}: {fmt(vals)}")


def diff(path_a, path_b):
    a, _, _ = group(path_a)
    b, _, _ = group(path_b)
    for hdr in sorted(set(a) | set(b), key=lambda h: (h[2], h[1], h[0])):
        if hdr not in a or hdr not in b:
            only = path_a if hdr in a else path_b
            print(f"{fmt(hdr)}  only in {only}")
            continue
        sa = defaultdict(set)
        sb = defaultdict(set)
        for p in a[hdr]:
            for i, v in enumerate(p):
                sa[i].add(v)
        for p in b[hdr]:
            for i, v in enumerate(p):
                sb[i].add(v)
        lines = [f"  byte {i}: {fmt(sorted(sa[i])) or '-'}"
                 f"  ->  {fmt(sorted(sb[i])) or '-'}"
                 for i in sorted(set(sa) | set(sb)) if sa[i] != sb[i]]
        if lines:
            print(fmt(hdr))
            print("\n".join(lines))


def strip(path):
    with open(path, errors="replace") as f:
        for line in f:
            if KEEP_RE.search(line):
                sys.stdout.write(line)


def main(argv):
    if len(argv) == 3 and argv[1] == "summary":
        summary(argv[2])
    elif len(argv) == 4 and argv[1] == "diff":
        diff(argv[2], argv[3])
    elif len(argv) == 3 and argv[1] == "strip":
        strip(argv[2])
    else:
        sys.exit(__doc__ or "usage: p1p2log.py summary|diff|strip FILE [FILE]")


if __name__ == "__main__":
    main(sys.argv)
