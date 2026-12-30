# BloodZip Phase 3.1

## Install or update

Keep `BloodZip-Explorer.exe` and the included `bloodzip.exe` (engine 0.2.1) together. If Explorer menus are already registered, close active BloodZip windows and replace both executables in the registered folder. For a first install, run `Install-ContextMenu.ps1` as your regular user. The menus appear under **Show more options**. `Remove-ContextMenu.ps1` reverses registration.

| Selection | Menu |
|---|---|
| Files and folders | **BloodZip** → Compress to ZIP or Compress with BloodZip... |
| ZIP, ZST, ZSTD, and LZ4 | **BloodZip Extract** → Extract with BloodZip..., Extract here, or Extract to folder |

## Progress and conflicts

- The standard Windows dialog shows processed and total uncompressed data, percent, rolling speed, ETA, current filename, and completed, remaining and skipped file counts. It shows indeterminate progress while preparing files or while the byte total is unknown, as with standalone Zstandard or LZ4 extraction.
- ZIP pack counts each chunk when it reaches the ordered archive writer. ZIP unpack counts bytes written by its independent workers and completes files after successful extraction and integrity checks. A multi-archive selection plans ZIP sizes before extraction. File packing continues to stage multiple inputs using the existing workflow.
- The engine samples at 200 ms intervals. Speed uses the oldest sample in a rolling window of approximately 1.4 seconds at steady state. ETA uses remaining bytes and the measured speed. No ETA is shown before both are available. With concurrent extraction, the filename is a sampled member name.
- **Replace**, **Skip**, **Cancel**, and the apply-to-remaining-conflicts checkbox are retained. Incoming data is staged first. Skipping subtracts those files and bytes from both the displayed work and completion counts. Files published before a later cancellation stay in place. Success closes the window, and failures use a native Windows error dialog.
- The engine algorithms and archive formats are unchanged. The CLI defaults to silent progress and still protects existing destinations. Add `--progress` to a CLI command for machine-readable `BZP1` snapshots on stderr. The Explorer launcher enables this flag.

## Verification

Engine tests covered single large files, 2,200 small files, eight-thread ZIP packing and extraction, empty files, Unicode paths, exact final byte and file counts, unknown-size streams, quiet mode, and Ctrl+Break cleanup. The existing ZIP64, integrity, traversal, malformed-input, and overwrite-protection regressions passed.

The Explorer integration tests checked multi-file packing, multi-archive totals, Replace, Skip, Cancel, skipped byte and file counts, and existing-folder merging. A Windows launcher smoke test verified a Unicode ZIP round trip and automatic window closure.

## A/B overhead

Same release executable on Windows 11 x64, Ryzen 7 5800X3D and NVMe. Three mixed-data files totalled 1.5 GiB. ZIP ran with two workers and level 5 for packing. Each operation ran six alternating on/off pairs after a warm-up. Times include the process, filesystem I/O and telemetry collection. The test verified that enabled runs finished with the expected byte and file totals.

| Operation | Off median [range], s | On median [range], s | Paired overhead median [range] |
|---|---:|---:|---:|
| pack | 4.470 [4.355–7.299] | 4.611 [4.365–5.186] | +4.02% [-39.16% to +15.14%] |
| extract | 6.380 [3.300–22.037] | 4.157 [3.051–20.840] | -30.22% [-78.90% to +385.00%] |

Elapsed times varied substantially across pairs. This run does not establish overhead below 1%. Negative estimates in individual pairs are timing variation, not a claimed speedup. [Raw timings](BloodZip-Progress-Overhead.csv)

To reproduce, run `py -3.12 progress_benchmark.py bloodzip.exe --scratch PATH_TO_NEW_FOLDER --csv overhead.csv` from the engine source. The full performance benchmark suite was not rerun.

The source bundle contains the Blood engine and the Win32 launcher. Use Blood 0.0.26, the Windows C++ x64 toolchain and the included build scripts. The launcher uses an ordinary Windows progress bar and text controls.
