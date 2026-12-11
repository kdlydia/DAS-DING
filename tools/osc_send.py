#!/usr/bin/env python3
"""Send one OSC message over UDP, with no packages needed.

    python3 tools/osc_send.py /nonsense/jump 0.1
    python3 tools/osc_send.py /nonsense/glottis breathy
    python3 tools/osc_send.py --to 192.168.1.20:9000 /ring/1/accel 0.1 -0.4 0.9

Numbers are sent as 32-bit floats, anything else as a string.
"""

import argparse
import socket
import struct


def pad(b: bytes) -> bytes:
    return b + b"\0" * (4 - len(b) % 4)


def message(address: str, args: list[str]) -> bytes:
    tags, body = ",", b""
    for a in args:
        try:
            body += struct.pack(">f", float(a))
            tags += "f"
        except ValueError:
            body += pad(a.encode())
            tags += "s"
    return pad(address.encode()) + pad(tags.encode()) + body


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--to", default="127.0.0.1:9000", help="host:port (default 127.0.0.1:9000)")
    p.add_argument("address")
    p.add_argument("args", nargs="*")
    o = p.parse_args()
    host, port = o.to.rsplit(":", 1)
    socket.socket(socket.AF_INET, socket.SOCK_DGRAM).sendto(message(o.address, o.args), (host, int(port)))


if __name__ == "__main__":
    main()
