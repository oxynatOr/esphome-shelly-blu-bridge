#!/usr/bin/env python3
"""Turn the "hcilog:" lines of the bridge's log into a btsnoop file that Wireshark opens.

The bridge prints the HCI traffic ESP-IDF recorded after an RPC call when it is built with CONFIG_BT_HCI_LOG_DEBUG_EN
(examples/debug_hci_log.yaml, docs/debugging.md). Save the log to a file and run:

    python tools/hcilog_to_btsnoop.py bridge.log out.btsnoop

Each record in the log is "<index> <type>:<8 bytes timestamp, little endian, microseconds><HCI packet>", with the type
C (command, host to controller), H (ACL data, host to controller), E (event, controller to host) or D (ACL data,
controller to host). A record longer than one log line is continued on the next line after a trailing backslash.
"""

import re
import struct
import sys

BTSNOOP_EPOCH_US = 0x00E03AB44A676000  # btsnoop counts microseconds from the year 0
H4 = {"C": 1, "H": 2, "E": 4, "D": 2}  # H4 packet type per record type
RECEIVED = {"E", "D"}                  # controller to host
RECORD = re.compile(r"^([0-9a-fA-F]{2}) ([CHED]):((?:[0-9a-fA-F]{2} ?)+)$")
LINE = re.compile(r"hcilog[^\]]*\]:\s?(.*)$|^hcilog:\s?(.*)$")


def records(text: str):
    """The record strings of the log: unwrap the log prefix, join continued lines, keep what is between begin and end."""
    inside = False
    pending = ""
    last_seq = None
    for raw in text.splitlines():
        raw = re.sub(r"\x1b\[[0-9;]*m", "", raw).rstrip()
        m = LINE.search(raw)
        if not m:
            continue
        body = m.group(1) if m.group(1) is not None else m.group(2)
        if "HCI log begin" in body:
            inside, pending, last_seq = True, "", None
            continue
        if "HCI log end" in body:
            inside = False
            continue
        seq = re.match(r"s=([0-9a-fA-F]{4}) ", body)
        if seq:  # a numbered line: a gap means the log lost lines on the way
            n = int(seq.group(1), 16)
            if last_seq is not None and n != (last_seq + 1) & 0xFFFF:
                print(f"warning: {(n - last_seq - 1) & 0xFFFF} log line(s) missing before line s={n:04x}",
                      file=sys.stderr)
            last_seq = n
            body = body[seq.end():]
        if not inside:
            continue
        if body.endswith("\\"):
            pending += body[:-1]
            continue
        yield (pending + body).strip()
        pending = ""


def convert(text: str) -> tuple[bytes, int, int]:
    out = bytearray(b"btsnoop\0" + struct.pack(">II", 1, 1002))
    kept = skipped = 0
    for rec in records(text):
        m = RECORD.match(rec)
        if not m:
            skipped += 1  # the oldest record of a full ring buffer is usually cut off
            continue
        kind = m.group(2)
        data = bytes.fromhex(m.group(3).replace(" ", ""))
        if len(data) <= 8:
            skipped += 1
            continue
        ts_us = struct.unpack("<q", data[:8])[0]
        packet = bytes([H4[kind]]) + data[8:]
        flags = (1 if kind in RECEIVED else 0) | (2 if kind in ("C", "E") else 0)
        out += struct.pack(">IIIIq", len(packet), len(packet), flags, 0, BTSNOOP_EPOCH_US + ts_us)
        out += packet
        kept += 1
    return bytes(out), kept, skipped


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(__doc__)
        return 2
    with open(argv[1], encoding="utf-8", errors="replace") as f:
        data, kept, skipped = convert(f.read())
    if not kept:
        print("No HCI records found. Is the firmware built with CONFIG_BT_HCI_LOG_DEBUG_EN, and does the log hold the "
              "lines between 'HCI log begin' and 'HCI log end'?")
        return 1
    with open(argv[2], "wb") as f:
        f.write(data)
    print(f"{kept} packets written to {argv[2]} ({skipped} lines skipped)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
