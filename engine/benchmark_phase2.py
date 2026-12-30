"""Windows ZIP comparison, worker sweep and startup measurement for BloodZip Phase 2."""
import argparse
import csv
from pathlib import Path
import shutil
import zipfile

from benchmark import (
    BoardMonitor, CASES, generate, manifest, pattern, rows_for_pair, same, sha256,
    timed, write_blocks, MIB,
)


def compare(args, root, csv_out, monitor):
    tools = {"BloodZip P1": str(args.phase1.resolve()), "BloodZip P2": str(args.phase2.resolve()),
             "7-Zip": str(args.sevenzip.resolve())}
    for case in args.cases:
        source = root / case
        generate(source, case, str(args.ffmpeg.resolve()) if args.ffmpeg else None, args.quick)
        expected = manifest(source)
        size = sum(length for length, _ in expected.values())
        print("%s: %d files, %d bytes" % (case, len(expected), size), flush=True)
        labels = list(tools)
        for run in range(1, args.repeats + 1):
            for label in labels[run % 3:] + labels[:run % 3]:
                if case == "multi-gib" and label != "BloodZip P2" and run > args.large_reference_repeats:
                    continue
                archive = root / "run.zip"
                extracted = root / "decoded"
                exe = tools[label]
                if label == "7-Zip":
                    pack = [exe, "a", "-tzip", "-mm=Deflate", "-mx=3", "-mmt=8", "-bso0", "-bsp0",
                            str(archive), ".\\*"]
                    unpack = [exe, "x", "-mmt=8", "-bso0", "-bsp0", "-o" + str(extracted), str(archive)]
                else:
                    pack = [exe, "pack", "zip", str(source), str(archive), "--mode", "cpu"]
                    unpack = [exe, "unpack", "zip", str(archive), str(extracted), "--mode", "cpu"]
                for row in rows_for_pair(case, run, label, "ZIP/Deflate", size, archive, pack, unpack,
                                         source, lambda: same(manifest(extracted), expected), monitor):
                    csv_out(row)
                if label == "BloodZip P2":
                    timed([tools["7-Zip"], "t", "-bso0", "-bsp0", str(archive)], root, monitor)
                shutil.rmtree(extracted)
                archive.unlink()
            if args.standalone and case in ("text", "binary"):
                original = max(source.iterdir(), key=lambda path: path.stat().st_size)
                expected_hash = sha256(original)
                for codec in ("zstd", "lz4"):
                    for label in ("BloodZip P1", "BloodZip P2"):
                        archive, rest = root / ("run." + codec), root / "raw-decoded"
                        exe = tools[label]
                        pack = [exe, "pack", codec, str(original), str(archive), "--mode", "cpu"]
                        unpack = [exe, "unpack", codec, str(archive), str(rest), "--mode", "cpu"]
                        for row in rows_for_pair(case, run, label, codec, original.stat().st_size,
                                                 archive, pack, unpack, source,
                                                 lambda: same(sha256(rest), expected_hash), monitor):
                            csv_out(row)
                        rest.unlink()
                        if codec == "zstd" and label == "BloodZip P2":
                            with rest.open("xb") as stream:
                                metrics = timed([tools["7-Zip"], "x", "-so", str(archive)], source,
                                                monitor, stdout=stream)
                            same(sha256(rest), expected_hash)
                            size_ = original.stat().st_size
                            csv_out(dict(case=case, repetition=run, tool="7-Zip", codec=codec,
                                         operation="unpack", input_bytes=size_, archive_bytes=archive.stat().st_size,
                                         archive_percent=100 * archive.stat().st_size / size_,
                                         throughput_mb_s=size_ / 1e6 / metrics["seconds"],
                                         integrity="sha256-ok", **metrics))
                            rest.unlink()
                        archive.unlink()
        shutil.rmtree(source)


def sweep(args, root, csv_out, monitor):
    exe = str(args.phase2.resolve())
    source = root / "worker-corpus"
    source.mkdir()
    blocks = [pattern(90 + i, 128 * 1024) * 4 + bytes(256 * 1024)
              + pattern(105 + i, 256 * 1024) for i in range(8)]
    for j in range(3):
        write_blocks(source / ("shard-%d.bin" % j), blocks[j:] + blocks[:j], 85)
    expected = manifest(source)
    size = sum(length for length, _ in expected.values())
    for run in range(1, args.repeats + 1):
        order = [1, 2, 4, 8, 16]
        if run % 2 == 0:
            order.reverse()
        for workers in order:
            archive, out = root / "sweep.zip", root / "sweep-decoded"
            pack = [exe, "pack", "zip", str(source), str(archive), "--threads", str(workers)]
            unpack = [exe, "unpack", "zip", str(archive), str(out), "--threads", str(workers)]
            for row in rows_for_pair("worker-mixed", run, str(workers), "ZIP/Deflate", size, archive,
                                     pack, unpack, source, lambda: same(manifest(out), expected), monitor):
                csv_out(row)
            shutil.rmtree(out)
            archive.unlink()
            print("worker sweep, repetition %d, %d threads" % (run, workers), flush=True)
    shutil.rmtree(source)


def startup(args, root, csv_out, monitor):
    for run in range(1, 12):
        for label, exe, flag in (("BloodZip P1", args.phase1, "--help"),
                                 ("BloodZip P2", args.phase2, "--help"),
                                 ("7-Zip", args.sevenzip, "-h")):
            metrics = timed([str(exe.resolve()), flag], root, monitor)
            csv_out(dict(case="startup", repetition=run, tool=label, codec="", operation="start",
                         input_bytes="", archive_bytes="", archive_percent="", throughput_mb_s="",
                         integrity="", **metrics))


def store_probe(args, root, csv_out, monitor):
    exe = str(args.phase2.resolve())
    archive = root / "probe.zip"
    for case in ("game", "media"):
        source = root / case
        generate(source, case, str(args.ffmpeg.resolve()) if args.ffmpeg else None, args.quick)
        for run in range(1, args.repeats + 1):
            for enabled in ((True, False) if run % 2 else (False, True)):
                command = [exe, "pack", "zip", str(source), str(archive), "--threads", "8"]
                if not enabled:
                    command.append("--no-store-heuristic")
                metrics = timed(command, root, monitor)
                with zipfile.ZipFile(archive) as reader:
                    if reader.testzip() is not None:
                        raise RuntimeError("Independent ZIP CRC validation failed")
                    entries = reader.infolist()
                stored = [item for item in entries if not item.is_dir() and item.compress_type == zipfile.ZIP_STORED]
                total = sum(item.file_size for item in entries)
                csv_out(dict(case=case, repetition=run, sampling=enabled, archive_bytes=archive.stat().st_size,
                             stored_entries=len(stored), stored_input_percent=round(
                                 100 * sum(item.file_size for item in stored) / total, 3), **metrics))
                archive.unlink()
        shutil.rmtree(source)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--phase1", type=Path, required=True)
    p.add_argument("--phase2", type=Path, required=True)
    p.add_argument("--sevenzip", type=Path, required=True)
    p.add_argument("--ffmpeg", type=Path)
    p.add_argument("--scratch", type=Path, required=True)
    p.add_argument("--csv", type=Path, required=True)
    p.add_argument("--cases", nargs="+", choices=CASES, default=CASES)
    p.add_argument("--repeats", type=int, default=3)
    p.add_argument("--large-reference-repeats", type=int, default=3)
    p.add_argument("--standalone", action="store_true")
    subset = p.add_mutually_exclusive_group()
    subset.add_argument("--sweep", action="store_true")
    subset.add_argument("--store-probe", action="store_true")
    p.add_argument("--quick", action="store_true")
    args = p.parse_args()
    if args.repeats < 1 or args.large_reference_repeats < 1:
        p.error("Repeat counts must be positive")
    root = args.scratch.resolve()
    root.mkdir()
    monitor = BoardMonitor()
    with args.csv.open("x", newline="", encoding="utf-8") as stream:
        writer = None

        def csv_out(row):
            nonlocal writer
            if writer is None:
                writer = csv.DictWriter(stream, fieldnames=list(row))
                writer.writeheader()
            writer.writerow(row)
            stream.flush()

        if args.sweep:
            sweep(args, root, csv_out, monitor)
        elif args.store_probe:
            store_probe(args, root, csv_out, monitor)
        else:
            startup(args, root, csv_out, monitor)
            compare(args, root, csv_out, monitor)


if __name__ == "__main__":
    main()
