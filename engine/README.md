# BloodZip 0.2.1

BloodZip is the Windows x64 command-line continuation of FluxZip. ZIP writing, compression scheduling, sampling, CRC combination, and the parallel DEFLATE path are written in Blood. The Windows bridge supplies file operations and the existing miniz reader. Standard Zstandard and LZ4 frame support and the earlier experimental nvCOMP backend are retained.

```powershell
.\bloodzip.exe pack zip .\directory .\new.zip
.\bloodzip.exe pack zip .\large.bin .\new.zip --threads 8 --level 3
.\bloodzip.exe unpack zip .\new.zip .\new-directory
.\bloodzip.exe pack zstd .\large.bin .\new.zst --mode cpu
.\bloodzip.exe unpack lz4 .\file.lz4 .\new-file
```

ZIP targets accept a single file or a directory. Stored and DEFLATE entries and ZIP64 are supported. Large files use independent 1 MiB chunks in a standard DEFLATE stream. The workers pull jobs from a bounded queue, reuse input and codec scratch buffers, and return completed chunks to an ordered writer. Extraction uses parallel reads across entries and a single decoder for each entry. The output cap defaults to 64 GiB and can be changed with `--max-output BYTES`.

Automatic ZIP worker selection uses logical CPU availability and estimated chunk count, with a four-worker cap on smaller jobs and eight for larger jobs. ZIP extraction defaults to up to four independent files in flight. `--threads 1..16` overrides the defaults. Compression level 3 is the default and level 0 always stores. The sampling heuristic can be disabled with `--no-store-heuristic`. With sampling disabled, a small entry can still be stored if its actual compressed payload is larger.

ZIP names and output paths are validated inside a staged transaction. Existing targets are protected by no-replace publication. Ctrl+C and Ctrl+Break stop active work and discard staging output. Some metadata is intentionally omitted, including timestamps, ownership, ACLs and alternate data streams. Encrypted and split archives, non-UTF-8 ZIP names, and archive links are unsupported. Source files should remain unchanged during a run.

The GPU backend is off by default. `--mode gpu` explicitly enables experimental Zstandard packing. `--mode auto --experimental-gpu` lets automatic mode consider GPU packing. Both require the original nvCOMP 5.3.0.16 CUDA 12 Windows DLL and an absolute DLL path in `FLUXZIP_NVCOMP_DLL`. The environment variable retains its Phase 1 spelling for compatibility. ZIP and LZ4 use CPU processing.

## Build and verify

Use Blood **0.0.26** at commit `2be6ca2d` with the compiler’s standard-library store, Clang and `lld-link` on PATH, the Visual Studio C++ build tools, and a Windows SDK. The release build used Clang 20.1.8 and Blood’s default x86-64-v3 target. Use `$env:BLOOD_CPU = 'x86-64'` when building for pre-AVX2 x64 systems. The release benchmark used a Ryzen 7 5800X3D. [Official Blood release](https://github.com/anomalyco/blood/releases/tag/v0.0.26)

```powershell
pwsh -File .\build.ps1 -BloodExe (Get-Command blood.exe).Source -Out .\bloodzip.exe
py -3.12 .\test_correctness.py .\bloodzip.exe --sevenzip (Get-Command 7z.exe).Source
py -3.12 .\test_correctness.py .\bloodzip.exe --sevenzip (Get-Command 7z.exe).Source --nvcomp $env:FLUXZIP_NVCOMP_DLL
```

The comparison harness takes the Phase 1 executable and 7-Zip 26.06. Supply FFmpeg for its PNG and H.264/MP4 fixture. The game corpus is synthetic. `--sweep` runs 1, 2, 4, 8 and 16 workers. `--store-probe` measures game and media packing with sampling enabled and disabled. `--large-reference-repeats 1` limits new Phase 1 and 7-Zip runs for the 3 GiB case while keeping the normal Phase 2 repeat count. `--quick` shrinks the comparative corpora.

```powershell
py -3.12 .\benchmark_phase2.py --phase1 .\fluxzip.exe --phase2 .\bloodzip.exe --sevenzip (Get-Command 7z.exe).Source --ffmpeg (Get-Command ffmpeg.exe).Source --scratch .\bench-work --csv .\comparison.csv --standalone
py -3.12 .\benchmark_phase2.py --phase1 .\fluxzip.exe --phase2 .\bloodzip.exe --sevenzip (Get-Command 7z.exe).Source --scratch .\sweep-work --csv .\sweep.csv --sweep
py -3.12 .\profile_phase1.py --phase1 .\fluxzip.exe --scratch .\profile-work --jsonl .\profile.jsonl
```

## Dependencies and provenance

`vendor/blood-deflate` is the encoder from Blood 0.0.26, with a narrow change to suppress BFINAL and byte-align intermediate fragments, plus use of public buffer operations and added package metadata. Blood’s upstream AVX2-capable 32-byte match paths and hardware-backed IEEE CRC32 are reused. The contiguous raw-DEFLATE fragment technique is described by pigz. gpzip documents independently scheduled chunks and ordered assembly. Neither archiver’s code is used. [Blood encoder](https://github.com/anomalyco/blood/tree/v0.0.26/std/compress/deflate/encode) · [pigz manual](https://www.zlib.net/pigz/pigz.pdf) · [gpzip](https://github.com/skmtkytr/gpzip)

Bundled license and notice files cover the Blood standard and LZ4 code, miniz 3.1.2 and reference LZ4 1.10.0. NVIDIA's redistributable and reference benchmark executables are obtained separately.

