# Benchmarks

- [Phase 2 comparisons with Phase 1 and 7-Zip 26.06](BloodZip-Phase2-Benchmark.md), including timing ranges, ratios, worker scaling, and SHA-256 verification. [Raw comparison CSV](BloodZip-Comparison.csv)
- [Phase 1 report](FluxZip-Benchmark.md), including historical GPU numbers.
- [Phase 3.1 progress results](BloodZip-Phase3.1-Notes.md). [Raw A/B timings](BloodZip-Progress-Overhead.csv)

Run from the repo root with Python 3.12 and 7-Zip 26.06. Use a new scratch directory and CSV filename for each run. Fixture data is generated locally. Supply FFmpeg on PATH to include generated media and omit `--quick` to use the full corpus sizes. The single-executable harness prints its historical tool label `FluxZip` for the executable passed via `--fluxzip`.

```powershell
$seven = (Get-Command 7z.exe).Source
py -3.12 .\engine\benchmark.py --fluxzip .\bloodzip.exe --sevenzip $seven --scratch .\bench-work --csv .\bench-work\results.csv --quick --cases small text game binary multi-gib
py -3.12 .\engine\progress_benchmark.py .\bloodzip.exe --scratch .\overhead-work --csv .\overhead-work\results.csv
```

For the original three-way comparison, use the archived Phase 1 and Phase 2 executables and pass them as `--phase1` and `--phase2`. For a comparison with the alpha, use the alpha engine in place of the Phase 2 binary. The historical baseline binaries and external benchmark tools are separate inputs.

```powershell
py -3.12 .\engine\benchmark_phase2.py --phase1 .\fluxzip-phase1.exe --phase2 .\bloodzip-phase2.exe --sevenzip $seven --ffmpeg (Get-Command ffmpeg.exe).Source --scratch .\comparison-work --csv .\comparison-work\results.csv --standalone --large-reference-repeats 1
```

All historical timings used normal filesystem caching. Timings on other systems will depend on filesystem, cache state, workload, and available parallelism.
