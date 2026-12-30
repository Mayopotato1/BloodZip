"""Deterministic ZIP benchmark and optional standalone codec checks on Windows."""
import argparse
import atexit
import csv
import ctypes as ct
from ctypes import wintypes as wt
import hashlib
import os
from pathlib import Path
import random
import shutil
import statistics
import subprocess
import time

MIB = 1 << 20
CASES = ("small", "text", "game", "media", "binary", "multi-gib")


class Memory(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("faults", wt.DWORD), ("peak_rss", ct.c_size_t),
                ("rss", ct.c_size_t)] + [(name, ct.c_size_t) for name in (
                    "peak_paged", "paged", "peak_nonpaged", "nonpaged", "pagefile", "peak_pagefile")]


def sha256(path):
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(4 * MIB), b""):
            digest.update(chunk)
        return digest.hexdigest()


def manifest(root):
    return {p.relative_to(root).as_posix(): (p.stat().st_size, sha256(p))
            for p in root.rglob("*") if p.is_file()}


def pattern(seed, n):
    return random.Random(seed).getrandbits(n * 8).to_bytes(n, "little")


def write_blocks(path, blocks, count):
    with path.open("wb") as stream:
        for index in range(count):
            stream.write(blocks[index % len(blocks)])


def generate(root, case, ffmpeg, quick):
    root.mkdir()
    scale = 16 if quick else 1
    if case == "small":
        noise = pattern(11, 1048576)
        for i in range(5000 // scale):
            sub = root / ("group-%02d" % (i % 20))
            sub.mkdir(exist_ok=True)
            (sub / ("%05d.txt" % i)).write_bytes(
                (("%08d fluxzip event=inventory player=demo region=forest\n" % i).encode() * 18)
                + noise[i * 113:i * 113 + 108])
    elif case == "text":
        lines = []
        for i in range(12000):
            lines.append(("time=%05d item=%04d status=%s region=%d user=%04d\n" %
                          (i, i % 600, ("ok", "hold", "retry")[i % 3], i % 83, i % 1999)).encode())
        block = b"".join(lines)
        write_blocks(root / "events.log", [block], 200 // scale)
        write_blocks(root / "inventory.log", [block[::-1]], 160 // scale)
    elif case == "game":
        noisy = [pattern(50 + i, MIB) for i in range(8)]
        texture = [item[:MIB // 2] * 2 for item in noisy]
        write_blocks(root / "textures.bc7.synthetic", texture, 128 // scale)
        write_blocks(root / "audio.ogg.synthetic", noisy, 96 // scale)
        write_blocks(root / "geometry.bin", [item[:65536] * 16 for item in noisy], 96 // scale)
        scripts = root / "scripts"
        scripts.mkdir()
        for i in range(450 // scale):
            (scripts / ("%04d.cfg" % i)).write_bytes(b"spawn actor set_camera event\\n" * (50 + i % 101))
    elif case == "media":
        if not ffmpeg:
            raise ValueError("The media case requires --ffmpeg")
        subprocess.run([ffmpeg, "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=1280x720:r=30",
                        "-t", str(2 if quick else 16), "-c:v", "libx264", "-preset", "ultrafast",
                        "-crf", "12", "-threads", "4", str(root / "motion.mp4")], check=True)
        subprocess.run([ffmpeg, "-v", "error", "-f", "lavfi", "-i", "mandelbrot=s=1280x720:r=10",
                        "-frames:v", str(3 if quick else 40), "-threads", "1",
                        str(root / "image-%03d.png")], check=True)
    elif case == "binary":
        block = (b"\0" * (MIB - 4096)) + pattern(71, 4096)
        write_blocks(root / "sparse-like.bin", [block], 256 // scale)
    else:
        blocks = [(pattern(90 + i, 128 * 1024) * 4 + bytes(256 * 1024)
                   + pattern(105 + i, 256 * 1024)) for i in range(8)]
        for index in range(3):
            write_blocks(root / ("shard-%d.bin" % index), blocks[index:] + blocks[:index], 1024 // scale)


class BoardMemory(ct.Structure):
    _fields_ = [(name, ct.c_ulonglong) for name in ("total", "free", "used")]


class BoardLoad(ct.Structure):
    _fields_ = [("gpu", ct.c_uint), ("memory", ct.c_uint)]


class BoardMonitor:
    def __init__(self):
        self.dll = None
        self.device = ct.c_void_p()
        locations = (Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "nvml.dll",
                     Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "NVIDIA Corporation" / "NVSMI" / "nvml.dll")
        for location in locations:
            try:
                dll = ct.CDLL(str(location))
            except OSError:
                continue
            if dll.nvmlInit_v2() != 0:
                continue
            if dll.nvmlDeviceGetHandleByIndex_v2(0, ct.byref(self.device)) != 0:
                dll.nvmlShutdown()
                continue
            self.dll = dll
            atexit.register(dll.nvmlShutdown)
            break

    def sample(self):
        if self.dll is None:
            return None
        memory, load = BoardMemory(), BoardLoad()
        if (self.dll.nvmlDeviceGetMemoryInfo(self.device, ct.byref(memory)) or
                self.dll.nvmlDeviceGetUtilizationRates(self.device, ct.byref(load))):
            return None
        return load.gpu, memory.used / MIB


def timed(command, cwd, monitor, stdout=None):
    get_memory = ct.windll.psapi.GetProcessMemoryInfo
    get_memory.argtypes = [wt.HANDLE, ct.POINTER(Memory), wt.DWORD]
    get_times = ct.windll.kernel32.GetProcessTimes
    get_times.argtypes = [wt.HANDLE] + [ct.POINTER(wt.FILETIME)] * 4
    clock = time.perf_counter()
    peak = 0
    board = []
    next_sample = clock + 0.025
    with subprocess.Popen(command, cwd=cwd, stdout=stdout or subprocess.DEVNULL) as process:
        handle = wt.HANDLE(int(process._handle))
        while True:
            memory = Memory()
            memory.size = ct.sizeof(memory)
            if get_memory(handle, ct.byref(memory), memory.size):
                peak = max(peak, memory.peak_rss)
            if process.poll() is not None:
                break
            now = time.perf_counter()
            if now >= next_sample:
                point = monitor.sample()
                if point is not None:
                    board.append(point)
                next_sample = now + 0.05
            time.sleep(0.005)
        times = [wt.FILETIME() for _ in range(4)]
        success = get_times(handle, *(ct.byref(item) for item in times))
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, command)
    elapsed = time.perf_counter() - clock
    total_ticks = sum((item.dwHighDateTime << 32) + item.dwLowDateTime for item in times[2:])
    vram = round(max(point[1] for point in board), 2) if board else ""
    gpu = round(statistics.mean(point[0] for point in board), 2) if board else ""
    return dict(seconds=round(elapsed, 5), peak_ram_mib=round(peak / MIB, 2) if peak else "",
                cpu_percent=round(100 * total_ticks / 1e7 / elapsed / os.cpu_count(), 2) if success else "",
                board_peak_vram_mib=vram, board_mean_gpu_percent=gpu, gpu_samples=len(board))


def rows_for_pair(case, repetition, label, codec, bytes_, archive, compress, extract, cwd,
                  check, monitor, output=None):
    for operation, cmd in (("pack", compress), ("unpack", extract)):
        if output and operation == "unpack":
            with output.open("xb") as stream:
                metrics = timed(cmd, cwd, monitor, stdout=stream)
        else:
            metrics = timed(cmd, cwd, monitor)
        size = archive.stat().st_size
        if operation == "unpack":
            check()
        yield dict(case=case, repetition=repetition, tool=label, codec=codec, operation=operation,
                   input_bytes=bytes_, archive_bytes=size, archive_percent=round(100 * size / bytes_, 3),
                   throughput_mb_s=round(bytes_ / 1e6 / metrics["seconds"], 2),
                   integrity="sha256-ok" if operation == "unpack" else "", **metrics)


def same(actual, expected):
    if actual != expected:
        raise RuntimeError("SHA-256 or file-list mismatch")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fluxzip", type=Path, required=True)
    parser.add_argument("--sevenzip", type=Path, required=True)
    parser.add_argument("--ffmpeg", type=Path)
    parser.add_argument("--scratch", type=Path, required=True, help="A new directory for generated inputs")
    parser.add_argument("--csv", type=Path, required=True)
    parser.add_argument("--threads", type=int, default=8, choices=range(1, 17))
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--cases", nargs="+", choices=CASES, default=CASES)
    parser.add_argument("--standalone", action="store_true", help="Also benchmark raw zstd/lz4 on largest text and binary files")
    parser.add_argument("--quick", action="store_true", help="Generate approximately 1/16 of each workload")
    args = parser.parse_args()
    flux, seven = str(args.fluxzip.resolve()), str(args.sevenzip.resolve())
    ffmpeg = str(args.ffmpeg.resolve()) if args.ffmpeg else None
    scratch = args.scratch.resolve()
    scratch.mkdir()
    monitor = BoardMonitor()
    with args.csv.open("x", newline="", encoding="utf-8") as file:
        writer = None
        for case in args.cases:
            source = scratch / case
            generate(source, case, ffmpeg, args.quick)
            expected = manifest(source)
            full_size = sum(size for size, _ in expected.values())
            print("%s: %d files, %d bytes" % (case, len(expected), full_size), flush=True)
            for repetition in range(1, args.repeats + 1):
                labels = ("FluxZip", "7-Zip") if repetition % 2 else ("7-Zip", "FluxZip")
                for label in labels:
                    archive, out = scratch / "bench.zip", scratch / "extracted"
                    if label == "FluxZip":
                        pack = [flux, "pack", "zip", str(source), str(archive), "--threads", str(args.threads)]
                        unpack = [flux, "unpack", "zip", str(archive), str(out)]
                    else:
                        pack = [seven, "a", "-tzip", "-mm=Deflate", "-mx=3", "-mmt=%d" % args.threads,
                                "-bso0", "-bsp0", str(archive), ".\\*"]
                        unpack = [seven, "x", "-mmt=%d" % args.threads, "-bso0", "-bsp0",
                                  "-o%s" % out, str(archive)]
                    for row in rows_for_pair(case, repetition, label, "ZIP/Deflate", full_size, archive,
                                             pack, unpack, source, lambda: same(manifest(out), expected), monitor):
                        if writer is None:
                            writer = csv.DictWriter(file, fieldnames=list(row))
                            writer.writeheader()
                        writer.writerow(row)
                        file.flush()
                    shutil.rmtree(out)
                    archive.unlink()
                if args.standalone and case in ("text", "binary"):
                    path = max(source.iterdir(), key=lambda p: p.stat().st_size)
                    expected_hash = sha256(path)
                    for codec in ("zstd", "lz4"):
                        archive, out = scratch / ("blob." + codec), scratch / "decoded"
                        pack = [flux, "pack", codec, str(path), str(archive), "--threads", str(args.threads)]
                        unpack = [flux, "unpack", codec, str(archive), str(out)]
                        for row in rows_for_pair(case, repetition, "FluxZip", codec, path.stat().st_size,
                                                 archive, pack, unpack, source,
                                                 lambda: same(sha256(out), expected_hash), monitor):
                            writer.writerow(row)
                            file.flush()
                        out.unlink()
                        if codec == "zstd":
                            cmd = [seven, "x", "-so", "-bsp0", str(archive)]
                            with out.open("xb") as stream:
                                metrics = timed(cmd, source, monitor, stream)
                            same(sha256(out), expected_hash)
                            size = path.stat().st_size
                            writer.writerow(dict(case=case, repetition=repetition, tool="7-Zip", codec=codec,
                                                 operation="unpack", input_bytes=size, archive_bytes=archive.stat().st_size,
                                                 archive_percent=round(100 * archive.stat().st_size / size, 3),
                                                 throughput_mb_s=round(size / 1e6 / metrics["seconds"], 2),
                                                 integrity="sha256-ok", **metrics))
                            file.flush()
                            out.unlink()
                        archive.unlink()
            shutil.rmtree(source)
    print(args.csv.resolve())


if __name__ == "__main__":
    main()
