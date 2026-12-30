"""End-to-end Windows correctness tests. All fixtures stay in a temporary directory."""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import random
import shutil
import signal
import subprocess
import tempfile
import time
import zipfile


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def files(path):
    return {item.relative_to(path).as_posix(): digest(item)
            for item in path.rglob("*") if item.is_file()}


def execute(argv, success=True, env=None):
    result = subprocess.run(argv, capture_output=True, env=env, timeout=120)
    assert (result.returncode == 0) == success, (argv, result.returncode, result.stderr)
    return result


def synthetic_zip(path, member, payload=b"fixture"):
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(member, payload)


def cancellation(exe, root, codec="zstd"):
    kernel = ctypes.windll.kernel32
    added = kernel.GetConsoleCP() == 0
    if added:
        assert kernel.AllocConsole(), "Could not allocate a console for Ctrl+Break"
        window = kernel.GetConsoleWindow()
        if window:
            ctypes.windll.user32.ShowWindow(ctypes.c_void_p(window), 0)
    large = root / "cancellation-input.bin"
    with large.open("wb") as handle:
        handle.truncate(1536 * 1024 * 1024)
    target = root / ("cancelled." + codec)
    process = subprocess.Popen([exe, "pack", codec, str(large), str(target),
                                "--mode", "cpu", "--threads", "1"],
                               creationflags=subprocess.CREATE_NEW_PROCESS_GROUP,
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    try:
        deadline = time.monotonic() + 10
        while process.poll() is None and not list(root.glob(".bloodzip-*.tmp")):
            assert time.monotonic() < deadline, "No transaction appeared"
            time.sleep(0.004)
        assert process.poll() is None, "Pack ended before cancellation"
        process.send_signal(signal.CTRL_BREAK_EVENT)
        _, stderr = process.communicate(timeout=15)
        assert process.returncode == 130, (process.returncode, stderr)
        assert not target.exists() and not list(root.glob(".bloodzip-*.tmp"))
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        if added:
            kernel.FreeConsole()
        large.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bloodzip", type=Path)
    parser.add_argument("--sevenzip", type=Path, required=True)
    parser.add_argument("--nvcomp", type=Path, help="Also verify hardware Zstandard compression")
    args = parser.parse_args()
    exe = str(args.bloodzip.resolve())
    seven = str(args.sevenzip.resolve())
    cases = []
    with tempfile.TemporaryDirectory(prefix="bloodzip-test-") as temp:
        root = Path(temp)
        src = root / "source"
        src.mkdir()
        (src / "empty-dir").mkdir()
        (src / "nested").mkdir()
        (src / "nested" / "résumé-日本.txt").write_bytes(b"log entry: " * 9100)
        (src / "empty").write_bytes(b"")
        (src / "incompressible.bin").write_bytes(random.Random(180).getrandbits(128 * 1024 * 8).to_bytes(128 * 1024, "little"))
        blob = src / "large.bin"
        block = bytes(range(256)) * 4096
        with blob.open("wb") as handle:
            for _ in range(35):
                handle.write(block)

        zip_path, restored = root / "flux.zip", root / "zip-out"
        execute([exe, "pack", "zip", str(src), str(zip_path), "--threads", "4"])
        execute([exe, "unpack", "zip", str(zip_path), str(restored)])
        assert files(restored) == files(src) and (restored / "empty-dir").is_dir()
        with zipfile.ZipFile(zip_path) as reader:
            assert reader.testzip() is None
            assert reader.getinfo("incompressible.bin").compress_type == zipfile.ZIP_STORED
        execute([seven, "t", str(zip_path)])
        other = root / "reference"
        execute([seven, "x", "-o" + str(other), str(zip_path)])
        assert files(other) == files(src)
        alternate = root / "external.zip"
        with zipfile.ZipFile(alternate, "w", compression=zipfile.ZIP_DEFLATED, allowZip64=True) as writer:
            for item in src.rglob("*"):
                if item.is_file():
                    with item.open("rb") as data, writer.open(item.relative_to(src).as_posix(), "w", force_zip64=True) as entry:
                        shutil.copyfileobj(data, entry)
        execute([exe, "unpack", "zip", str(alternate), str(root / "external")])
        assert files(root / "external") == files(src)
        single = root / "single.zip"
        execute([exe, "pack", "zip", str(blob), str(single)])
        execute([exe, "unpack", "zip", str(single), str(root / "single")])
        assert digest(root / "single" / blob.name) == digest(blob)
        cases.append("ZIP64 creation, independent ZIP readers, external ZIP, Unicode, empty entries")

        boundary = root / "boundary.bin"
        boundary.write_bytes(block + b"ab")
        for level in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9):
            archive = root / ("level%d.zip" % level)
            command = [exe, "pack", "zip", str(boundary), str(archive),
                       "--threads", "2", "--level", str(level), "--no-store-heuristic"]
            execute(command)
            execute([seven, "t", str(archive)])
            with zipfile.ZipFile(archive) as reader:
                assert reader.read(boundary.name) == boundary.read_bytes()
        random_large = root / "high-entropy.bin"
        random_large.write_bytes(random.Random(181).getrandbits(3 * 1024 * 1024 * 8).to_bytes(3 * 1024 * 1024, "little"))
        store_large = root / "adaptive-store.zip"
        execute([exe, "pack", "zip", str(random_large), str(store_large), "--threads", "4"])
        with zipfile.ZipFile(store_large) as reader:
            assert reader.getinfo(random_large.name).compress_type == zipfile.ZIP_STORED
            assert reader.read(random_large.name) == random_large.read_bytes()
        cases.append("Independent large-entry chunks at all levels and sampled Store selection")

        for codec in ("zstd", "lz4"):
            for source in (src / "empty", blob):
                archive = root / (source.name + "." + codec)
                out = root / (source.name + "." + codec + ".out")
                execute([exe, "pack", codec, str(source), str(archive), "--threads", "4"])
                execute([exe, "unpack", codec, str(archive), str(out)])
                assert digest(source) == digest(out)
                if codec == "zstd" and source == blob:
                    with (root / "external-zstd").open("wb") as stream:
                        subprocess.run([seven, "x", "-so", str(archive)], stdout=stream, check=True)
                    assert digest(root / "external-zstd") == digest(blob)
                broken = root / (source.name + "." + codec + ".broken")
                broken.write_bytes(archive.read_bytes()[:-1])
                dest = root / (broken.name + ".out")
                execute([exe, "unpack", codec, str(broken), str(dest)], success=False)
                assert not dest.exists()
        cases.append("Zstandard and LZ4 multi-frame and empty streams, truncated rejection")

        marker = restored / "do-not-overwrite"
        marker.write_bytes(b"retained")
        old_digest = digest(zip_path)
        execute([exe, "pack", "zip", str(src), str(zip_path)], success=False)
        execute([exe, "unpack", "zip", str(zip_path), str(restored)], success=False)
        execute([exe, "unpack", "zstd", str(root / "large.bin.zstd"), str(marker)], success=False)
        assert digest(zip_path) == old_digest and marker.read_bytes() == b"retained"
        cases.append("Existing archive, extraction directory and raw target protected")

        for i, name in enumerate(("../escape.txt", "/rooted.txt", "C:/drive.txt",
                                  "nested\\..\\escaped.txt", "nested/file:stream",
                                  "nested/AUX.txt", "nested/COM¹.txt", "nested/trailing. /file",
                                  "nested//file", "nested/./file")):
            bad, dest = root / ("bad%d.zip" % i), root / ("bad%d" % i)
            synthetic_zip(bad, name)
            execute([exe, "unpack", "zip", str(bad), str(dest)], success=False)
            assert not dest.exists()
        assert not (root / "escape.txt").exists()
        link = zipfile.ZipInfo("link")
        link.create_system = 3
        link.external_attr = 0o120777 << 16
        malformed = root / "link.zip"
        synthetic_zip(malformed, link)
        execute([exe, "unpack", "zip", str(malformed), str(root / "link-out")], success=False)
        assert not (root / "link-out").exists()
        duplicate = root / "duplicate.zip"
        with zipfile.ZipFile(duplicate, "w") as writer:
            writer.writestr("NAME.txt", b"first")
            writer.writestr("name.txt", b"second")
        execute([exe, "unpack", "zip", str(duplicate), str(root / "duplicates")], success=False)
        assert not (root / "duplicates").exists()
        cases.append("Traversal, rooted paths, NTFS alternate streams, device names, symlinks and collisions")

        invalid = root / "corrupt.zip"
        synthetic_zip(invalid, "file.txt", b"unique CRC payload")
        invalid.write_bytes(invalid.read_bytes().replace(b"unique CRC payload", b"Unique CRC payload"))
        short_zip = root / "truncated.zip"
        short_zip.write_bytes(zip_path.read_bytes()[:17])
        for archive in (invalid, short_zip):
            dest = root / (archive.stem + "-out")
            execute([exe, "unpack", "zip", str(archive), str(dest)], success=False)
            assert not dest.exists()
        for codec, archive in (("zip", zip_path), ("zstd", root / "large.bin.zstd"),
                               ("lz4", root / "large.bin.lz4")):
            dest = root / (codec + "-limit")
            execute([exe, "unpack", codec, str(archive), str(dest), "--max-output", "2"], success=False)
            assert not dest.exists()
        cases.append("ZIP CRC errors, truncated archives and output limits across codecs")

        if args.nvcomp:
            gpu_env = dict(os.environ, FLUXZIP_NVCOMP_DLL=str(args.nvcomp.resolve()))
            archive = root / "gpu.zst"
            out = root / "gpu-decoded"
            execute([exe, "pack", "zstd", str(blob), str(archive), "--mode", "gpu"], env=gpu_env)
            execute([exe, "unpack", "zstd", str(archive), str(out), "--mode", "cpu"])
            assert digest(out) == digest(blob)
            with (root / "external-gpu").open("wb") as stream:
                subprocess.run([seven, "x", "-so", str(archive)], stdout=stream, check=True)
            assert digest(root / "external-gpu") == digest(blob)
            automatic = root / "automatic.zst"
            execute([exe, "pack", "zstd", str(blob), str(automatic), "--mode", "auto", "--experimental-gpu"], env=gpu_env)
            execute([exe, "unpack", "zstd", str(automatic), str(root / "auto-out")])
            assert digest(root / "auto-out") == digest(blob)
            cases.append("nvCOMP GPU Zstandard verified by BloodZip CPU and independent 7-Zip")
        unavailable = dict(os.environ)
        unavailable.pop("FLUXZIP_NVCOMP_DLL", None)
        execute([exe, "pack", "zstd", str(blob), str(root / "missing-gpu.zst"), "--mode", "gpu"],
                success=False, env=unavailable)
        assert not (root / "missing-gpu.zst").exists()
        execute([exe, "pack", "zstd", str(blob), str(root / "fallback.zst"), "--mode", "auto"], env=unavailable)
        execute([exe, "unpack", "zstd", str(root / "fallback.zst"), str(root / "fallback-decoded")])
        assert digest(root / "fallback-decoded") == digest(blob)
        cases.append("Automatic CPU fallback with no nvCOMP DLL")
        cancellation(exe, root)
        cancellation(exe, root, "zip")
        cases.append("Ctrl+Break cancels active Zstandard and parallel ZIP packing, removes staging output and returns 130")
        assert not list(root.glob(".bloodzip-*.tmp"))
    for case in cases:
        print("PASS " + case)


if __name__ == "__main__":
    main()
