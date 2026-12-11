#!/usr/bin/env python3
"""LibRing ring -> CSV log + OSC.

Connects to a ring running LibRing (https://github.com/mitmedialab/LibRing), logs every
accelerometer and touch notification to a CSV file, and sends them as OSC:

    /ring/<id>/acc   x y z   (g, float)
    /ring/<id>/touch 0|1     (int)

Needs bleak (pip install bleak). Run:

    python3 tools/ring_bridge.py                     # nearest LibRing ring, OSC to 127.0.0.1:9000
    python3 tools/ring_bridge.py --name LibRing_SR08_157 --id 2 --to 192.168.1.20:9000

Ctrl-C stops. The CSV goes to recordings/ring-<date>-<time>.csv unless --log is given.
"""

import argparse
import asyncio
import csv
import socket
import struct
import time
from datetime import datetime
from pathlib import Path

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError

ACC = "f2909165-4ce5-8da2-4c10-8b38c19f65cc"
TOUCH = "368d553d-154a-1aa8-3f46-2e87b5e5cd54"
RANGE_MG = {0: 1, 1: 2, 2: 4, 3: 8}  # byte 6 of an accelerometer packet -> mg per step


def osc(address: str, *args) -> bytes:
    def pad(b: bytes) -> bytes:
        return b + b"\0" * (4 - len(b) % 4)

    tags = "," + "".join("f" if isinstance(a, float) else "i" for a in args)
    data = b"".join(struct.pack(">f", a) if isinstance(a, float) else struct.pack(">i", a) for a in args)
    return pad(address.encode()) + pad(tags.encode()) + data


def decode_acc(data: bytearray) -> tuple[float, float, float]:
    mg = RANGE_MG.get(data[6], 8) if len(data) > 6 else 1
    return tuple((struct.unpack_from(">h", data, i)[0] >> 4) * mg * 0.001 for i in (0, 2, 4))


async def find(name: str | None, address: str | None, wait: float):
    print(f"looking for {address or name or 'a LibRing ring'} (touch the ring to wake it)...")
    end = time.monotonic() + wait
    while time.monotonic() < end:
        found = await BleakScanner.discover(timeout=4.0, return_adv=True)
        rings = []
        for addr, (dev, adv) in found.items():
            label = adv.local_name or dev.name or ""
            if address and addr.upper() == address.upper():
                return dev, label
            if not address and label.startswith(name or "LibRing"):
                rings.append((adv.rssi, dev, label))
        if rings:
            rssi, dev, label = max(rings, key=lambda r: r[0])
            print(f"found {label} ({dev.address}, {rssi} dBm)")
            return dev, label
    return None, None


async def run(args):
    dev, label = await find(args.name, args.address, args.wait)
    if dev is None:
        print("no ring found. Is it charged, awake, and not connected to another app?")
        return

    host, port = args.to.split(":")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    target = (host, int(port))

    log_path = Path(args.log) if args.log else Path("recordings") / f"ring-{datetime.now():%Y-%m-%d-%H%M%S}.csv"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_file = open(log_path, "w", newline="")
    log = csv.writer(log_file)
    log.writerow(["t", "unix_time", "kind", "x_g", "y_g", "z_g", "touch"])

    t0 = time.monotonic()
    state = {"touch": 0, "n": 0, "last": (0.0, 0.0, 0.0), "seen": 0.0}

    def on_acc(_, data: bytearray):
        x, y, z = decode_acc(data)
        now = time.monotonic()
        state.update(n=state["n"] + 1, last=(x, y, z), seen=now)
        log.writerow([f"{now - t0:.4f}", f"{time.time():.4f}", "acc", f"{x:.4f}", f"{y:.4f}", f"{z:.4f}", state["touch"]])
        sock.sendto(osc(f"/ring/{args.id}/acc", x, y, z), target)

    def on_touch(_, data: bytearray):
        state["touch"] = 1 if data and data[0] else 0
        now = time.monotonic()
        log.writerow([f"{now - t0:.4f}", f"{time.time():.4f}", "touch", "", "", "", state["touch"]])
        sock.sendto(osc(f"/ring/{args.id}/touch", state["touch"]), target)
        print("touch", state["touch"])

    print(f"logging to {log_path}, OSC to {args.to}. Ctrl-C stops.")
    try:
        while dev is not None:
            try:
                async with BleakClient(dev, timeout=15.0) as client:
                    print(f"connected to {label}")
                    await client.start_notify(ACC, on_acc)
                    await client.start_notify(TOUCH, on_touch)
                    state["seen"] = time.monotonic()
                    last_n = state["n"]
                    while client.is_connected:
                        await asyncio.sleep(2.0)
                        if time.monotonic() - state["seen"] > 2.0:
                            # Notifications can stall: read the value instead, as LibRing's web apps do.
                            on_acc(None, await client.read_gatt_char(ACC))
                        x, y, z = state["last"]
                        print(f"{(state['n'] - last_n) / 2.0:5.1f}/s  x {x:+.3f}  y {y:+.3f}  z {z:+.3f}  touch {state['touch']}")
                        last_n = state["n"]
                        log_file.flush()
            except (BleakError, asyncio.TimeoutError, OSError) as e:
                print(f"lost the ring ({e.__class__.__name__}: {e})")
            log_file.flush()
            # The ring went to sleep, out of range or flat: look for it again with the same log.
            dev, label = await find(args.name, args.address or dev.address, args.wait)
        print("ring not found again; stopping")
    finally:
        log_file.close()
        print(f"saved {state['n']} readings to {log_path}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--name", help="advertised name or its start (default: LibRing)")
    p.add_argument("--address", help="ring's Bluetooth address, in place of --name")
    p.add_argument("--id", type=int, default=1, help="ring number in the OSC address (default 1)")
    p.add_argument("--to", default="127.0.0.1:9000", help="OSC host:port (default 127.0.0.1:9000)")
    p.add_argument("--log", help="CSV path (default recordings/ring-<date>-<time>.csv)")
    p.add_argument("--wait", type=float, default=120.0, help="seconds to look for the ring (default 120)")
    try:
        asyncio.run(run(p.parse_args()))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
