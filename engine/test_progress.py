"""BloodZip telemetry regression suite. Run on Windows with Python 3.12."""
import ctypes
import hashlib
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile


def packets(stderr):
    result = []
    for line in stderr.splitlines():
        if not line.startswith(b"BZP1\t"):
            continue
        fields = line.split(b"\t")
        assert len(fields) == 11, line
        result.append((*map(int, fields[1:10]), bytes.fromhex(fields[10].decode()).decode("utf-8")))
    return result


def invoke(exe, *args):
    result = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=180)
    assert result.returncode == 0, result.stderr.decode(errors="replace")
    return packets(result.stderr)


def verify(rows, size, files, initial_known=1):
    assert len(rows) >= 2 and rows[0][0] == 0 and rows[-1][0] == 1, rows
    assert rows[0][1] == initial_known and rows[0][3] == 0
    _, known, total, processed, planned, completed, _, eta, percent, _ = rows[-1]
    assert (known, total, processed, planned, completed, eta, percent) == (1, size, size, files, files, 0, 100), rows[-1]
    for prev, now in zip(rows, rows[1:]):
        assert prev[3] <= now[3] <= size and prev[5] <= now[5] <= files
    if initial_known:
        assert all(row[2] == size and row[4] == files for row in rows)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


def cancel(exe, root):
    # A real console process group exercises the same Ctrl+Break mechanism as the launcher.
    kernel = ctypes.windll.kernel32
    added = kernel.GetConsoleCP() == 0
    if added:
        assert kernel.AllocConsole()
        kernel.GetConsoleWindow.restype = ctypes.c_void_p
        window = kernel.GetConsoleWindow()
        if window:
            ctypes.windll.user32.ShowWindow(ctypes.c_void_p(window), 0)
    source = root / "cancel input.bin"
    archive = root / "cancel.zip"
    with source.open("wb") as stream:
        stream.truncate(1536 * 1024 * 1024)
    process = subprocess.Popen(
        [exe, "pack", "zip", str(source), str(archive), "--threads", "1", "--progress"],
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP,
    )
    try:
        first = process.stderr.readline()
        assert packets(first), first
        process.send_signal(signal.CTRL_BREAK_EVENT)
        _, rest = process.communicate(timeout=20)
        assert process.returncode == 130, rest
        assert not any(row[0] == 1 for row in packets(rest))
        assert not archive.exists() and not list(root.glob(".bloodzip-*.tmp"))
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        source.unlink()
        if added:
            kernel.FreeConsole()


def main(exe):
    with tempfile.TemporaryDirectory(prefix="bloodzip-progress-") as temp:
        root = Path(temp)
        bulk = root / "多 files"
        bulk.mkdir()
        block = os.urandom(1024 * 1024)
        for i in range(6):
            with (bulk / f"big 文 {i}").open("wb") as stream:
                for _ in range(16):
                    stream.write(block)
        nested = bulk / "小"
        nested.mkdir()
        for i in range(2200):
            (nested / f"{i:04}.txt").write_bytes(b"small content" * (i % 11))
        manifest = {p.relative_to(bulk): (p.stat().st_size, digest(p))
                    for p in bulk.rglob("*") if p.is_file()}
        size = sum(item[0] for item in manifest.values())
        archive, output = root / "work.zip", root / "restored"
        pack = invoke(exe, "pack", "zip", bulk, archive, "--threads", 8, "--progress")
        verify(pack, size, len(manifest))
        plan = invoke(exe, "unpack", "zip", archive, root / "unused", "--progress-plan")
        assert len(plan) == 1 and plan[0][:6] == (2, 1, size, 0, len(manifest), 0)
        assert not (root / "unused").exists()
        unpack = invoke(exe, "unpack", "zip", archive, output, "--threads", 8, "--progress")
        verify(unpack, size, len(manifest))
        assert all(digest(output / relative) == record[1] for relative, record in manifest.items())
        assert any("文" in row[-1] or "小" in row[-1] for row in pack + unpack)

        source = root / "single 文.bin"
        source.write_bytes(block * 24)
        for codec in ("zip", "zstd", "lz4"):
            archive = root / ("single." + codec)
            verify(invoke(exe, "pack", codec, source, archive, "--progress"), source.stat().st_size, 1)
            output = root / ("single-" + codec)
            rows = invoke(exe, "unpack", codec, archive, output, "--progress")
            verify(rows, source.stat().st_size, 1, int(codec == "zip"))
            assert digest(output / source.name if codec == "zip" else output) == digest(source)
        assert invoke(exe, "pack", "zip", source, root / "quiet.zip") == []
        cancel(exe, root)
    print("PASS ZIP threaded progress, 2,200 small files, single large file, raw codecs, Unicode, planning, quiet mode and Ctrl+Break")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
