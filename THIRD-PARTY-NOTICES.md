# Third-party notices

The MIT license at the repository root covers BloodZip's own code. The following components retain their upstream terms. The Windows bundle includes copies of the relevant notices in `licenses/`.

| Component | Version and terms | Source and license files |
|---|---|---|
| Blood standard library and runtime, including Zstandard, plus the vendored Blood DEFLATE encoder and Blood LZ4 | Blood 0.0.26, MIT with individual upstream notices. The vendored encoder has BloodZip modifications for independent DEFLATE fragments. | [Blood 0.0.26](https://github.com/anomalyco/blood/tree/v0.0.26), [MIT](engine/vendor/Blood-LICENSE.txt), [upstream notices](engine/vendor/Blood-THIRD-PARTY-NOTICES.md), [Unicode License V3](engine/vendor/Blood-UNICODE-LICENSE.txt), [encoder notices](engine/vendor/blood-deflate/THIRD-PARTY-NOTICES.md) |
| miniz amalgamation | 3.1.2, MIT with embedded public-domain dedication | [Upstream](https://github.com/richgel999/miniz/releases/tag/3.1.2), [MIT](engine/vendor/miniz/LICENSE), [additional source notices](engine/vendor/miniz/ADDITIONAL-NOTICES.txt) |
| LZ4 reference library and xxHash code shipped with it | 1.10.0, BSD 2-Clause with separate xxHash copyright notice | [Upstream](https://github.com/lz4/lz4/tree/v1.10.0/lib), [LZ4](engine/vendor/lz4/LICENSE), [xxHash](engine/vendor/lz4/xxHash-LICENSE.txt) |

The optional GPU backend loads separately installed NVIDIA nvCOMP and CUDA driver DLLs dynamically. NVIDIA SDK files and binaries are not included. [NVIDIA nvCOMP license](https://docs.nvidia.com/cuda/nvcomp/license.html)

Microsoft's runtime is subject to the applicable Visual Studio and Visual C++ terms. The Windows ZIP contains the compiled application, with no separate runtime installer or DLLs. [Microsoft runtime redistribution](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files?view=msvc-170)

7-Zip, FFmpeg and Python are optional external benchmarking and test tools. The build scripts use separately installed Blood, LLVM and Microsoft tools. Their distributions are outside this release.
