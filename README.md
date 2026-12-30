# BloodZip

**Fast compression. Minimal overhead. Built with Blood.**

BloodZip is a lightweight, high-performance archive utility written primarily in the [Blood programming language](https://github.com/anomalyco/blood), designed to make everyday file compression and extraction faster.

It combines parallel compression, intelligent file analysis and memory-efficient processing without unnecessary background services or heavyweight frameworks.

## Features

- Multithreaded ZIP compression and extraction.
- Parallel compression of large individual files.
- Intelligent detection of incompressible data.
- Automatic worker selection.
- ZIP, Zstandard and LZ4 support.
- Low memory consumption.
- Standard ZIP compatibility.
- Experimental NVIDIA GPU acceleration.
- Native Windows integration (in development).

## Performance

BloodZip 0.2.0 was benchmarked against 7-Zip 26.06 using equivalent DEFLATE compression settings and comparable archive sizes.

| Workload | BloodZip | 7-Zip | Speedup |
|---|---:|---:|---:|
| 5,000 small files | 0.523s | 0.518s | Approximately equal |
| Large text files | 0.098s | 1.309s | 13.4× |
| Synthetic game assets | 0.195s | 2.415s | 12.4× |
| Images and videos | 0.058s | 0.586s | 10.1× |
| Compressible binary | 0.051s | 0.542s | 10.6× |
| 3 GiB mixed dataset | 2.322s | 37.931s | 16.3× |

### Compression efficiency

| Workload | BloodZip archive size | 7-Zip archive size |
|---|---:|---:|
| Small files | 29.30% | 30.54% |
| Large text | 16.65% | 16.46% |
| Game assets | 99.64% | 99.64% |
| Images and videos | 98.66% | 98.71% |
| Compressible binary | 0.51% | 0.53% |
| 3 GiB mixed dataset | 75.06% | 75.09% |

Archive sizes are expressed as percentages of the original input size.

### Test hardware

- AMD Ryzen 7 5800X3D
- NVIDIA GeForce RTX 4060 8GB
- 32GB DDR4 RAM
- NVMe SSD
- Windows 11 x64
- Blood 0.0.26

All listed benchmarks were performed in CPU mode. Every benchmark extraction was verified using SHA-256 checksums, and generated ZIP archives were independently tested with 7-Zip.

These results represent specific test workloads, including synthetic datasets, and are not guaranteed on every system. Further independent testing is planned. Single-entry extraction remains an area for improvement.

## Design philosophy

BloodZip is built around four principles:

- **Performance:** Make effective use of modern processors.
- **Efficiency:** Minimise unnecessary memory allocations and processing.
- **Compatibility:** Produce archives readable by existing tools.
- **Simplicity:** Provide straightforward compression and extraction without unnecessary complexity.

## GPU acceleration

BloodZip includes experimental NVIDIA GPU acceleration through nvCOMP.

GPU acceleration is currently disabled by default because CPU compression performs better on the workloads tested so far. Future development will investigate hybrid CPU and GPU processing.

## Roadmap

- [x] Blood-powered compression engine
- [x] ZIP compression and extraction
- [x] Zstandard and LZ4 support
- [x] Parallel CPU processing
- [x] Intelligent compression selection
- [x] Automated correctness and compatibility testing
- [x] Native Windows context menu integration
- [ ] Compression and extraction progress windows
- [ ] Archive viewer
- [ ] Additional archive formats
- [ ] Further extraction optimisation
- [ ] Advanced GPU acceleration
- [ ] Windows installer
- [ ] Stable public release

## Getting started

BloodZip is currently in early development and targets Windows x64.

Refer to the project's build instructions for compiler requirements and compilation steps.

## Project status

BloodZip is experimental software. The Blood programming language is still in pre-alpha, and compatibility, performance and functionality may change between releases.

Keep backups of important files and report any problems through GitHub Issues.

## Acknowledgements

BloodZip uses the Blood programming language and draws inspiration from existing compression technologies and projects, including:

- [Blood](https://github.com/anomalyco/blood)
- [7-Zip](https://www.7-zip.org/)
- [pigz](https://github.com/madler/pigz)
- [gpzip](https://github.com/skmtkytr/gpzip)
- [NVIDIA nvCOMP](https://developer.nvidia.com/nvcomp)

---

**BloodZip — Compression without compromise.**
