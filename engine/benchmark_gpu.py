"""Compare FluxZip Zstandard CPU, GPU, and automatic compression on the same bytes."""
import argparse
import csv
import os
from pathlib import Path
import shutil
import subprocess

from benchmark import BoardMonitor, generate, pattern, rows_for_pair, same, sha256, write_blocks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fluxzip", type=Path, required=True)
    parser.add_argument("--sevenzip", type=Path, required=True)
    parser.add_argument("--nvcomp", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--csv", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=3)
    args = parser.parse_args()
    flux = str(args.fluxzip.resolve())
    seven = str(args.sevenzip.resolve())
    os.environ["FLUXZIP_NVCOMP_DLL"] = str(args.nvcomp.resolve())
    root = args.scratch.resolve()
    root.mkdir()
    monitor = BoardMonitor()
    with args.csv.open("x", newline="", encoding="utf-8") as stream:
        writer = None
        for case in ("text", "binary", "gpu-mixed"):
            src = root / case
            if case == "gpu-mixed":
                src.mkdir()
                blocks = []
                for i in range(8):
                    # Random 24 KiB dictionary per 64 KiB frame and repetitions within that frame.
                    unit = pattern(i + 71, 24 * 1024)
                    chunk = unit * 2 + unit[:16 * 1024]
                    blocks.append(chunk * 16)
                write_blocks(src / "mixed.bin", blocks, 768)
            else:
                generate(src, case, None, False)
            original = max(src.iterdir(), key=lambda path: path.stat().st_size)
            expected = sha256(original)
            print("%s: %d bytes" % (case, original.stat().st_size), flush=True)
            for repetition in range(1, args.repeats + 1):
                choices = ("cpu", "gpu", "auto")
                for step in range(3):
                    mode = choices[(step + repetition - 1) % 3]
                    archive, decoded = root / "run.zst", root / "decoded.bin"
                    encode = [flux, "pack", "zstd", str(original), str(archive), "--mode", mode]
                    decode = [flux, "unpack", "zstd", str(archive), str(decoded), "--mode", "cpu"]
                    for row in rows_for_pair(case, repetition, "FluxZip " + mode, "zstd",
                                             original.stat().st_size, archive, encode, decode, root,
                                             lambda: same(sha256(decoded), expected), monitor):
                        if writer is None:
                            writer = csv.DictWriter(stream, fieldnames=list(row))
                            writer.writeheader()
                        writer.writerow(row)
                        stream.flush()
                    decoded.unlink()
                    if mode == "gpu":
                        with decoded.open("xb") as output:
                            subprocess.run([seven, "x", "-so", str(archive)], stdout=output, check=True)
                        same(sha256(decoded), expected)
                        decoded.unlink()
                    archive.unlink()
            shutil.rmtree(src)


if __name__ == "__main__":
    main()
