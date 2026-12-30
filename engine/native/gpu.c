#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xxhash.h"

/* CUDA Driver ABI and nvCOMP 5.3 low-level Zstd compression ABI, Windows x64. */
typedef uint64_t DevPtr;
typedef void *Stream;
typedef struct { char reserved[64]; } ZstdOptions;
typedef int (*NvTemp)(size_t, size_t, ZstdOptions, size_t *, size_t);
typedef int (*NvBound)(size_t, ZstdOptions, size_t *);
typedef int (*NvCompress)(DevPtr, DevPtr, size_t, size_t, DevPtr, size_t,
                          DevPtr, DevPtr, ZstdOptions, DevPtr, Stream);

enum { BLOCK = 65536, SLOTS = 64, ALIGNMENT = 256 };
static const size_t budget = 128u * 1024u * 1024u;

typedef struct {
    DevPtr input[SLOTS], output[SLOTS];
    size_t input_size[SLOTS], output_size[SLOTS];
    int status[SLOTS];
} Batch;

typedef struct {
    HMODULE cuda, nvcomp;
    int (WINAPI *set_context)(void *);
    int (WINAPI *release_context)(int);
    int (WINAPI *make_stream)(Stream *, unsigned);
    int (WINAPI *sync)(Stream);
    int (WINAPI *end_stream)(Stream);
    int (WINAPI *allocate)(DevPtr *, size_t);
    int (WINAPI *release)(DevPtr);
    int (WINAPI *pin)(void **, size_t, unsigned);
    int (WINAPI *unpin)(void *);
    int (WINAPI *upload)(DevPtr, const void *, size_t, Stream);
    int (WINAPI *download)(void *, DevPtr, size_t, Stream);
    NvCompress compress;
    int device, retained;
    Stream stream;
    DevPtr input, output, metadata, scratch;
    size_t stride, scratch_size;
    unsigned char *host_input, *host_output;
    Batch *host;
} Gpu;

static void gpu_free(Gpu *gpu) {
    if (!gpu) return;
    if (gpu->stream) gpu->sync(gpu->stream);
    if (gpu->scratch) gpu->release(gpu->scratch);
    if (gpu->metadata) gpu->release(gpu->metadata);
    if (gpu->output) gpu->release(gpu->output);
    if (gpu->input) gpu->release(gpu->input);
    if (gpu->host) gpu->unpin(gpu->host);
    if (gpu->host_output) gpu->unpin(gpu->host_output);
    if (gpu->host_input) gpu->unpin(gpu->host_input);
    if (gpu->stream) gpu->end_stream(gpu->stream);
    if (gpu->retained) {
        gpu->set_context(NULL);
        gpu->release_context(gpu->device);
    }
    if (gpu->nvcomp) FreeLibrary(gpu->nvcomp);
    if (gpu->cuda) FreeLibrary(gpu->cuda);
    free(gpu);
}

static HMODULE open_nvcomp(void) {
    wchar_t path[32768];
    DWORD size = GetEnvironmentVariableW(L"FLUXZIP_NVCOMP_DLL", path, 32768);
    if (size < 4 || size >= 32768 || path[1] != L':' || path[2] != L'\\') return NULL;
    const wchar_t *leaf = wcsrchr(path, L'\\');
    if (!leaf || _wcsicmp(leaf + 1, L"nvcomp64_5.dll")) return NULL;
    return LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

uint64_t fz_gpu_open(void) {
    Gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) return 0;
    gpu->nvcomp = open_nvcomp();
    gpu->cuda = LoadLibraryExW(L"nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const char *failure = "could not load the nvCOMP or CUDA driver DLL";
    if (!gpu->nvcomp || !gpu->cuda) goto fail;

    int (WINAPI *init)(unsigned);
    int (WINAPI *count)(int *);
    int (WINAPI *attribute)(int *, int, int);
    int (WINAPI *retain)(void **, int);
    int (WINAPI *memory)(size_t *, size_t *);
    NvTemp temp;
    NvBound bound;
    struct { uint32_t version, cudart_version; } properties;
    int (*get_properties)(void *);

    #define LOAD(module, slot, name) do { \
        FARPROC symbol = GetProcAddress(gpu->module, name); \
        if (!symbol) { failure = name; goto fail; } \
        memcpy(&(slot), &symbol, sizeof(symbol)); \
    } while (0)

    LOAD(cuda, init, "cuInit");
    LOAD(cuda, count, "cuDeviceGetCount");
    LOAD(cuda, attribute, "cuDeviceGetAttribute");
    LOAD(cuda, retain, "cuDevicePrimaryCtxRetain");
    LOAD(cuda, memory, "cuMemGetInfo_v2");
    LOAD(cuda, gpu->set_context, "cuCtxSetCurrent");
    LOAD(cuda, gpu->release_context, "cuDevicePrimaryCtxRelease_v2");
    LOAD(cuda, gpu->make_stream, "cuStreamCreate");
    LOAD(cuda, gpu->sync, "cuStreamSynchronize");
    LOAD(cuda, gpu->end_stream, "cuStreamDestroy_v2");
    LOAD(cuda, gpu->allocate, "cuMemAlloc_v2");
    LOAD(cuda, gpu->release, "cuMemFree_v2");
    LOAD(cuda, gpu->pin, "cuMemHostAlloc");
    LOAD(cuda, gpu->unpin, "cuMemFreeHost");
    LOAD(cuda, gpu->upload, "cuMemcpyHtoDAsync_v2");
    LOAD(cuda, gpu->download, "cuMemcpyDtoHAsync_v2");
    LOAD(nvcomp, temp, "nvcompBatchedZstdCompressGetTempSizeAsync");
    LOAD(nvcomp, bound, "nvcompBatchedZstdCompressGetMaxOutputChunkSize");
    LOAD(nvcomp, gpu->compress, "nvcompBatchedZstdCompressAsync");
    LOAD(nvcomp, get_properties, "nvcompGetProperties");
    #undef LOAD

    failure = "expected nvCOMP 5.3.0";
    if (get_properties(&properties) || properties.version != 5300) goto fail;
    int devices = 0;
    failure = "could not initialize the CUDA driver";
    if (init(0) || count(&devices)) goto fail;
    void *context = NULL;
    for (int index = 0; index < devices; ++index) {
        int major = 0;
        if (!attribute(&major, 75, index) && major >= 7 && !retain(&context, index)) {
            gpu->device = index;
            gpu->retained = 1;
            break;
        }
    }
    failure = "could not activate a supported CUDA device";
    if (!gpu->retained || gpu->set_context(context)) goto fail;

    const ZstdOptions options = {{0}};
    size_t max_output = 0, free_memory = 0, total_memory = 0;
    failure = "nvCOMP scratch or output bounds query failed";
    if (temp(SLOTS, BLOCK, options, &gpu->scratch_size, SLOTS * BLOCK) ||
        bound(BLOCK, options, &max_output) || max_output > 2 * BLOCK ||
        memory(&free_memory, &total_memory)) goto fail;
    gpu->stride = (max_output + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1);
    size_t transfer_bytes = SLOTS * (BLOCK + gpu->stride) + sizeof(Batch);
    failure = "the CUDA memory budget is insufficient";
    if (transfer_bytes > budget || gpu->scratch_size > budget - transfer_bytes ||
        transfer_bytes + gpu->scratch_size > free_memory / 4) goto fail;
    failure = "CUDA stream or memory allocation failed";
    if (gpu->make_stream(&gpu->stream, 1) ||
        gpu->allocate(&gpu->input, SLOTS * BLOCK) ||
        gpu->allocate(&gpu->output, gpu->stride * SLOTS) ||
        gpu->allocate(&gpu->metadata, sizeof(Batch)) ||
        (gpu->scratch_size && gpu->allocate(&gpu->scratch, gpu->scratch_size)) ||
        gpu->pin((void **)&gpu->host_input, SLOTS * BLOCK, 0) ||
        gpu->pin((void **)&gpu->host_output, gpu->stride * SLOTS, 0) ||
        gpu->pin((void **)&gpu->host, sizeof(Batch), 0)) goto fail;
    return (uint64_t)(uintptr_t)gpu;

fail:
    if (GetEnvironmentVariableW(L"FLUXZIP_GPU_DEBUG", NULL, 0))
        fprintf(stderr, "bloodzip: GPU setup: %s (scratch %llu bytes)\n", failure,
                (unsigned long long)gpu->scratch_size);
    gpu_free(gpu);
    return 0;
}

void fz_gpu_close(uint64_t handle) { gpu_free((Gpu *)(uintptr_t)handle); }

int64_t fz_gpu_compress(uint64_t handle, const unsigned char *in, size_t bytes,
                        unsigned char *out, size_t capacity) {
    Gpu *gpu = (Gpu *)(uintptr_t)handle;
    if (!gpu || !bytes || bytes > SLOTS * BLOCK) return -1;
    size_t count = (bytes + BLOCK - 1) / BLOCK;
    Batch *batch = gpu->host;
    memset(batch, 0, sizeof(*batch));
    memset(batch->status, 0xff, sizeof(batch->status));
    for (size_t i = 0; i < count; ++i) {
        size_t available = bytes - i * BLOCK;
        batch->input[i] = gpu->input + i * BLOCK;
        batch->output[i] = gpu->output + i * gpu->stride;
        batch->input_size[i] = available < BLOCK ? available : BLOCK;
    }
    memcpy(gpu->host_input, in, bytes);
    const ZstdOptions options = {{0}};
    const Stream stream = gpu->stream;
    const DevPtr base = gpu->metadata;
    if (gpu->upload(gpu->input, gpu->host_input, bytes, stream) ||
        gpu->upload(base, batch, sizeof(*batch), stream) ||
        gpu->compress(base + offsetof(Batch, input), base + offsetof(Batch, input_size),
                      BLOCK, count, gpu->scratch, gpu->scratch_size,
                      base + offsetof(Batch, output), base + offsetof(Batch, output_size),
                      options, base + offsetof(Batch, status), stream) ||
        gpu->download(batch, base, sizeof(*batch), stream) ||
        gpu->download(gpu->host_output, gpu->output, gpu->stride * count, stream) ||
        gpu->sync(stream)) return -1;

    size_t written = 0;
    for (size_t i = 0; i < count; ++i) {
        const unsigned char *frame = gpu->host_output + i * gpu->stride;
        size_t size = batch->output_size[i];
        if (batch->status[i] || size < 6 || size > gpu->stride ||
            memcmp(frame, "\x28\xb5\x2f\xfd", 4)) return -1;
        int append_check = !(frame[4] & 4);
        if (capacity - written < size + (append_check ? 4 : 0)) return -1;
        memcpy(out + written, frame, size);
        if (append_check) {
            uint32_t checksum = (uint32_t)XXH64(in + i * BLOCK, batch->input_size[i], 0);
            out[written + 4] |= 4;
            memcpy(out + written + size, &checksum, sizeof(checksum));
            size += sizeof(checksum);
        }
        written += size;
    }
    return (int64_t)written;
}
