"""Paired A/B timing for the same BloodZip binary with and without telemetry."""
import argparse
import csv
import hashlib
import random
import shutil
import statistics
import subprocess
import time
from pathlib import Path

from test_progress import packets, verify

MIB = 1024 ** 2


def run(exe, args, report):
    start = time.perf_counter()
    result = subprocess.run([exe, *map(str, args), *(["--progress"] if report else [])],
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=240)
    elapsed = time.perf_counter() - start
    assert result.returncode == 0, result.stderr.decode(errors="replace")
    return elapsed, packets(result.stderr)


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bloodzip", type=Path)
    parser.add_argument("--scratch", required=True, type=Path)
    parser.add_argument("--csv", required=True, type=Path)
    parser.add_argument("--pairs", type=int, default=6)
    parser.add_argument("--mib", type=int, default=1536)
    args = parser.parse_args()
    if args.mib < 3 or args.pairs < 1:
        parser.error("Use at least 3 MiB and one pair.")
    exe = str(args.bloodzip.resolve())
    scratch = args.scratch.resolve()
    scratch.mkdir()
    source = scratch / "input"
    source.mkdir()
    # A mix of random bytes and short repeated runs, deliberately compressible.
    blocks = []
    for i in range(8):
        rng = random.Random(i + 17)
        literal = rng.getrandbits(512 * 1024 * 8).to_bytes(512 * 1024, "little")
        repeat = literal[:8192]
        blocks.append(literal + repeat * 64)
    per_file = args.mib // 3
    size = per_file * 3 * MIB
    for index in range(3):
        with (source / f"sample-{index}.bin").open("wb") as file:
            for number in range(per_file):
                file.write(blocks[(number + index) % len(blocks)])
    canonical, trial, restored = (scratch / n for n in ("warm.zip", "trial.zip", "restored"))
    pack = lambda out: ["pack", "zip", source, out, "--threads", "2", "--level", "5", "--no-store-heuristic"]
    unpack = ["unpack", "zip", canonical, restored, "--threads", "2"]
    run(exe, pack(canonical), False)
    run(exe, unpack, False)
    for file in source.iterdir():
        assert sha(file) == sha(restored / file.name)
    shutil.rmtree(restored)
    rows = []
    with args.csv.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("operation", "pair", "progress", "seconds", "snapshots", "source_bytes"))
        for operation in ("pack", "extract"):
            for pair in range(args.pairs):
                for report in ((False, True) if pair % 2 == 0 else (True, False)):
                    elapsed, points = run(exe, pack(trial) if operation == "pack" else unpack, report)
                    if report:
                        verify(points, size, 3)
                    else:
                        assert not points
                    if operation == "pack":
                        assert trial.stat().st_size == canonical.stat().st_size
                        trial.unlink()
                    else:
                        shutil.rmtree(restored)
                    row = (operation, pair + 1, int(report), elapsed, len(points), size)
                    rows.append(row)
                    writer.writerow(row)
                    stream.flush()
                    print(operation, pair + 1, "on" if report else "off", round(elapsed, 4),
                          "seconds,", len(points), "snapshots", flush=True)
    for operation in ("pack", "extract"):
        off = [v[3] for v in rows if v[:1] == (operation,) and not v[2]]
        on = [v[3] for v in rows if v[:1] == (operation,) and v[2]]
        ratios = [100 * (active / inactive - 1) for active, inactive in zip(on, off)]
        print(operation, "off/on seconds", statistics.median(off), statistics.median(on),
              "median paired overhead %", statistics.median(ratios), "range", min(ratios), max(ratios))
    shutil.rmtree(source)
    canonical.unlink()


if __name__ == "__main__":
    main()
