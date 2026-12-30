# BloodZip

BloodZip is an experimental Windows archive utility written primarily in the [Blood programming language](https://github.com/anomalyco/blood). It combines a parallel ZIP engine with a small native File Explorer integration.

> [!WARNING]
> **BloodZip is currently in early alpha.** NVIDIA nvCOMP GPU acceleration is experimental, has undergone limited testing, and is disabled by default. Use GPU mode with caution and keep backups of important files.

## Features

- ZIP and ZIP64 with Store and DEFLATE, including parallel compression of large entries and parallel extraction across files.
- Bounded-memory processing, automatic worker selection, and content sampling to avoid compressing data that gains little.
- Standalone Zstandard and LZ4 frames from the command line, with extraction also available in Explorer.
- Classic Explorer menus for multiple selections, live progress, cancellation, and Replace or Skip prompts.
- Experimental NVIDIA nvCOMP support for CLI Zstandard compression. It is disabled by default and requires a separately installed NVIDIA runtime.

## Install or remove

You need Windows 11 x64, an x86-64-v3 processor (including AVX2), and the [Microsoft Visual C++ x64 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170). The alpha executables are unsigned.

Download the Windows ZIP and its SHA-256 checksum from the [alpha release](https://github.com/Mayopotato1/BloodZip/releases/tag/v0.3.1-alpha). Use `Get-FileHash -Algorithm SHA256 .\BloodZip-v0.3.1-alpha-Windows-x64.zip` and compare the hash to the checksum file. Extract into a folder you intend to keep, open PowerShell there, and run the installation script. Administrator access is unnecessary for menu registration.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Install-ContextMenu.ps1
```

Right-click files or folders and choose **Show more options → BloodZip** to create a ZIP. For a supported archive, use **Show more options → BloodZip Extract** to pick a destination, extract here, or extract into a named folder. Registration keeps a reference to that folder. Keep `BloodZip-Explorer.exe` and `bloodzip.exe` together. When moving to a different folder, remove the old registration and run the installer from the new location.

To uninstall, run the removal script and then delete the extracted folder. To use only the command line, you can skip menu registration.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Remove-ContextMenu.ps1
.\bloodzip.exe --help
```

## Build and test

Install the official Windows x64 [Blood 0.0.26 toolchain](https://github.com/anomalyco/blood/releases/tag/v0.0.26) with its matching standard-library store. Install LLVM with Clang and `lld-link`, the Visual Studio C++ x64 Build Tools with a Windows SDK, and PowerShell 7. Put Blood and LLVM on PATH. The tested release used `blood --version` build `2be6ca2d` and Clang 20.1.8.

From the repository root, in PowerShell:

```powershell
$env:BLOOD_CC = (Get-Command clang.exe).Source
pwsh -NoProfile -File .\engine\build.ps1 -BloodExe (Get-Command blood.exe).Source -Out .\bloodzip.exe
pwsh -NoProfile -File .\Build-Explorer.ps1
```

With Python 3.12 and 7-Zip on PATH, check archive correctness and progress:

```powershell
py -3.12 .\engine\test_correctness.py .\bloodzip.exe --sevenzip (Get-Command 7z.exe).Source
py -3.12 .\engine\test_progress.py .\bloodzip.exe
```

See the [engine guide](engine/README.md) for CLI options and [benchmark instructions](benchmarks/README.md) for tests with generated fixtures.

## Benchmark against 7-Zip

Historical BloodZip 0.2.0 and 7-Zip 26.06 CPU ZIP runs used level-3 DEFLATE and each tool's usual Store decisions. The table shows median elapsed seconds except for the 3 GiB 7-Zip reference, which was timed once in this comparison. Archive size is a percentage of uncompressed input.

| Workload | BloodZip pack | 7-Zip pack | BloodZip unpack | 7-Zip unpack | Archive size BloodZip / 7-Zip |
|---|---:|---:|---:|---:|---:|
| 5,000 small files | 0.523 s | 0.518 s | 2.923 s | 4.557 s | 29.30% / 30.54% |
| Large text | 0.098 s | 1.309 s | 0.445 s | 0.608 s | 16.65% / 16.46% |
| Synthetic game mix | 0.195 s | 2.415 s | 0.513 s | 0.537 s | 99.64% / 99.64% |
| Generated PNG and H.264/MP4 | 0.058 s | 0.586 s | 0.205 s | 0.230 s | 98.66% / 98.71% |
| Compressible binary | 0.051 s | 0.542 s | 1.016 s | 0.552 s | 0.51% / 0.53% |
| 3 GiB mixed dataset | 2.322 s | 37.931 s | 5.215 s | 4.004 s | 75.06% / 75.09% |

The **16.3× compression result** compares the 2.322 s BloodZip median with that single 37.931 s 7-Zip run on the synthetic 3 GiB mixed dataset. BloodZip runs on that case ranged from 1.679 to 9.160 s for packing and 3.839 to 46.496 s for extraction. The tests used ordinary Windows filesystem caching on a Ryzen 7 5800X3D with 32 GB RAM and NVMe storage. SHA-256 verified every timed extraction. The alpha reused the engine and added progress reporting. Its separate progress A/B test found a +4.02% median paired packing difference, with substantial variability in both directions. [Full comparison and raw results](benchmarks/README.md)

## Known limitations

- ZIP extraction uses one decoder per entry. A single large entry gets no benefit from parallel extraction, and 7-Zip won two extraction workloads in the historical comparison.
- Encrypted or split archives, legacy ZIP filenames without valid UTF-8, and archive links are unsupported. Some metadata, including permissions and timestamps, is omitted.
- Explorer integration uses the classic context menu. Progress is indeterminate when the engine cannot know the total, such as during raw Zstandard or LZ4 extraction. Cancelling during publication can leave files that were already committed.
- The CLI component reports version 0.2.1. The alpha version labels the full Windows bundle.

## Roadmap

The next priorities are broader Windows compatibility testing, more representative performance measurements, and faster extraction for single large ZIP entries. An archive viewer and further GPU experiments are longer-term work.

BloodZip's own code is [MIT licensed](LICENSE). The bundled libraries retain their own [licenses and notices](THIRD-PARTY-NOTICES.md). The parallel DEFLATE design draws on techniques documented by [pigz](https://github.com/madler/pigz) and [gpzip](https://github.com/skmtkytr/gpzip).
