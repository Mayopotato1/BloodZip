"""Measure Phase 1 worker sensitivity and the elapsed cost of its DEFLATE path."""
import argparse
import json
from pathlib import Path

from benchmark import BoardMonitor, generate, pattern, timed, write_blocks, MIB


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phase1", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--jsonl", type=Path, required=True)
    args = parser.parse_args()
    root = args.scratch.resolve()
    root.mkdir()
    game = root / "game"
    generate(game, "game", None, False)
    mixed = root / "single"
    mixed.mkdir()
    blocks = [pattern(90 + i, 128 * 1024) * 4 + bytes(256 * 1024)
              + pattern(105 + i, 256 * 1024) for i in range(8)]
    write_blocks(mixed / "mixed.bin", blocks, 256)
    exe = str(args.phase1.resolve())
    out = root / "profile.zip"
    monitor = BoardMonitor()
    with args.jsonl.open("x", encoding="utf-8") as stream:
        for corpus in (game, mixed):
            for level, workers in ((3, 1), (3, 8), (3, 16), (0, 8)):
                stats = timed([exe, "pack", "zip", str(corpus), str(out), "--level", str(level),
                               "--threads", str(workers)], root, monitor)
                result = dict(corpus=corpus.name, level=level, threads=workers,
                              archive_bytes=out.stat().st_size, **stats)
                stream.write(json.dumps(result) + "\n")
                stream.flush()
                print(result, flush=True)
                out.unlink()
        for _ in range(7):
            stats = timed([exe, "--help"], root, monitor)
            stream.write(json.dumps(dict(corpus="startup", **stats)) + "\n")


if __name__ == "__main__":
    main()
