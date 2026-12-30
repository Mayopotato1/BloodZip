"""Exercise the Explorer publication code with simulated prompt choices."""
import subprocess
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile


def run(exe, choice, action, destination, source, code=0, prompts=(), totals=None):
    sources = source if isinstance(source, tuple) else (source,)
    result = subprocess.run(
        [exe, choice, action, str(destination), *map(str, sources)],
        capture_output=True, text=True, timeout=30,
    )
    assert result.returncode == code, result
    assert sorted(result.stdout.splitlines()) == sorted(prompts), result
    if totals is not None:
        summary, = (line for line in result.stderr.splitlines() if line.startswith("TOTAL "))
        assert tuple(map(int, summary.split()[1:])) == totals, summary


def main(exe):
    with tempfile.TemporaryDirectory(prefix="BloodZip collisions ") as temp:
        root = Path(temp)
        archive = root / "input 文.zip"
        with ZipFile(archive, "w") as zip_:
            zip_.writestr("nested/existing.txt", "replacement")
            zip_.writestr("nested/new.txt", "new")
        folder = root / "input 文" / "nested"
        folder.mkdir(parents=True)
        existing = folder / "existing.txt"
        unrelated = folder / "unrelated.txt"
        existing.write_text("original")
        unrelated.write_text("unrelated")
        run(exe, "skip", "extract-folder", "", archive, prompts=("replaceable",),
            totals=(1, 3, 3, 1, 1, 1))
        assert existing.read_text() == "original"
        assert (folder / "new.txt").read_text() == "new"
        run(exe, "replace", "extract-folder", "", archive, prompts=("replaceable", "replaceable"))
        assert existing.read_text() == "replacement"
        assert unrelated.read_text() == "unrelated"

        source = root / "standalone.txt"
        source.write_text("first")
        target = root / "output.zip"
        run(exe, "replace", "pack", target, source)
        original = target.read_bytes()
        source.write_text("second")
        run(exe, "skip", "pack", target, source, prompts=("replaceable",))
        assert target.read_bytes() == original
        run(exe, "cancel", "pack", target, source, code=130, prompts=("replaceable",))
        assert target.read_bytes() == original
        run(exe, "replace", "pack", target, source, prompts=("replaceable",))
        with ZipFile(target) as zip_:
            assert zip_.read(source.name) == b"second"

        extra = root / "another 文.txt"
        extra.write_text("third")
        batch = root / "batch.zip"
        run(exe, "replace", "pack", batch, (source, extra), totals=(1, 11, 11, 2, 2, 0))
        copy = root / "batch copy.zip"
        copy.write_bytes(batch.read_bytes())
        run(exe, "replace", "extract-folder", "", (batch, copy), totals=(1, 22, 22, 4, 4, 0))
        assert (root / "batch copy" / extra.name).read_text() == "third"

        protected = root / "protected.zip"
        with ZipFile(protected, "w") as zip_:
            zip_.writestr(protected.name, "cannot overwrite its own input")
        original = protected.read_bytes()
        run(exe, "replace", "extract-here", "", protected, prompts=("protected",))
        assert protected.read_bytes() == original

        broken = root / "broken.zip"
        broken.write_bytes(b"not a zip")
        run(exe, "replace", "extract-here", "", broken, code=1)
        assert not list(root.glob(".bloodzip-explorer-*"))
    print("PASS conflict choices, skipped totals, directory merge, multi-selection totals, protected input, malformed ZIP, cleanup")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
