#!/usr/bin/env python3
"""ring_replay: play a recorded ring back as if the ring were on your hand.

    python3 tools/ring_replay.py [recording.csv] [--to host:port ...] [--loop]

reads a csv written by ring_bridge.py (recordings/ring-*.csv) and sends the same osc
the ring sends, /ring/1/acc x y z and /ring/1/touch 1|0, at the times they were recorded.
with no file it plays the longest recording. with --loop it starts again at the end.
--to can be given more than once or as a comma-separated list. without it the osc goes
to das-ding (127.0.0.1:9000) and the ding window (127.0.0.1:9001).
"""
import argparse, csv, socket, struct, sys, time
from pathlib import Path


def osc(address, *args):
    pad = lambda b: b + b"\0" * (4 - len(b) % 4)
    tags = "," + "".join("f" if isinstance(a, float) else "i" for a in args)
    data = b"".join(struct.pack(">f", a) if isinstance(a, float) else struct.pack(">i", a) for a in args)
    return pad(address.encode()) + pad(tags.encode()) + data


def main():
    here = Path(__file__).resolve().parent.parent
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("file", nargs="?")
    p.add_argument("--to", action="append")
    p.add_argument("--loop", action="store_true")
    a = p.parse_args()
    files = sorted((here / "recordings").glob("ring-*.csv"), key=lambda f: f.stat().st_size)
    path = Path(a.file) if a.file else (files[-1] if files else None)
    if path is None or not path.exists():
        sys.exit("no recording found in recordings/")
    rows = list(csv.DictReader(open(path)))
    to = [t.strip() for arg in (a.to or ["127.0.0.1:9000,127.0.0.1:9001"]) for t in arg.split(",") if t.strip()]
    targets = [(host, int(port)) for host, _, port in (t.rpartition(":") for t in to)]
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    send = lambda packet: [sock.sendto(packet, target) for target in targets]
    print(f"playing {path.name}: {len(rows)} readings to {', '.join(to)}. ctrl-c stops.", flush=True)
    while True:
        start, t0 = time.monotonic(), float(rows[0]["t"])
        for r in rows:
            wait = (float(r["t"]) - t0) - (time.monotonic() - start)
            if wait > 1.0:  # the ring dropped out while recording: skip the silence
                start -= wait - 0.1
                wait = 0.1
            if wait > 0:
                time.sleep(wait)
            if r["kind"] == "acc":
                send(osc("/ring/1/acc", float(r["x_g"]), float(r["y_g"]), float(r["z_g"])))
            elif r["kind"] == "touch":
                send(osc("/ring/1/touch", int(r["touch"])))
        if not a.loop:
            break


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
