#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include "miniz.h"
#include "progress.h"
#include "lz4frame.h"

static volatile LONG interrupted;

static BOOL WINAPI on_interrupt(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    InterlockedExchange(&interrupted, 1);
    return TRUE;
}

int fz_install(void) { return SetConsoleCtrlHandler(on_interrupt, TRUE); }
int fz_cancelled(void) { return InterlockedCompareExchange(&interrupted, 0, 0) != 0; }

static wchar_t *wide(const char *s) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!length) return NULL;
    wchar_t *out = malloc((size_t)length * sizeof(*out));
    if (out && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, length)) {
        free(out);
        return NULL;
    }
    return out;
}

static FILE *open_file(const char *path, const wchar_t *mode) {
    wchar_t *name = wide(path);
    FILE *file = name ? _wfopen(name, mode) : NULL;
    free(name);
    return file;
}

int fz_probe(const char *path, uint64_t *size) {
    wchar_t *name = wide(path);
    WIN32_FILE_ATTRIBUTE_DATA data;
    int ok = name && GetFileAttributesExW(name, GetFileExInfoStandard, &data);
    free(name);
    if (!ok || data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return -1;
    *size = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    return (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 2 : 1;
}

int fz_kind(const char *path) {
    uint64_t size;
    return fz_probe(path, &size);
}

int fz_stage(const char *target, uint32_t directory, char *out, size_t limit) {
    wchar_t *name = wide(target);
    if (!name) return -1;
    DWORD needed = GetFullPathNameW(name, 0, NULL, NULL);
    wchar_t *path = calloc((size_t)needed + 80, sizeof(*path));
    DWORD length = path ? GetFullPathNameW(name, needed, path, NULL) : 0;
    free(name);
    if (!length || length >= needed || GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        free(path);
        return -1;
    }
    wchar_t *base = wcsrchr(path, L'\\');
    if (!base || !base[1]) {
        free(path);
        return -1;
    }
    ++base;
    size_t room = (size_t)needed + 80 - (size_t)(base - path);
    int result = -1;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        swprintf(base, room, L".bloodzip-%lu-%llu-%u.tmp", GetCurrentProcessId(),
                 (unsigned long long)GetTickCount64(), attempt);
        int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, out,
                                       (int)limit, NULL, NULL);
        if (!bytes) break;
        if (directory) {
            if (CreateDirectoryW(path, NULL)) { result = bytes - 1; break; }
        } else {
            HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
            if (file != INVALID_HANDLE_VALUE) {
                CloseHandle(file);
                result = bytes - 1;
                break;
            }
        }
        DWORD error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) break;
    }
    free(path);
    return result;
}

int fz_publish(const char *from, const char *to) {
    wchar_t *source = wide(from);
    wchar_t *dest = wide(to);
    int ok = source && dest && !fz_cancelled() && MoveFileExW(source, dest, MOVEFILE_WRITE_THROUGH);
    free(source);
    free(dest);
    return ok;
}

uint64_t fz_open(const char *path, uint32_t writing) {
    return (uint64_t)(uintptr_t)open_file(path, writing ? L"wb" : L"rb");
}

int64_t fz_read(uint64_t handle, void *buffer, size_t length) {
    FILE *file = (FILE *)(uintptr_t)handle;
    size_t bytes = fread(buffer, 1, length, file);
    return ferror(file) ? -1 : (int64_t)bytes;
}

int fz_write(uint64_t handle, const void *buffer, size_t length) {
    return fwrite(buffer, 1, length, (FILE *)(uintptr_t)handle) == length;
}

int fz_close(uint64_t handle) { return fclose((FILE *)(uintptr_t)handle) == 0; }
int64_t fz_length(uint64_t handle) { return _filelengthi64(_fileno((FILE *)(uintptr_t)handle)); }
int fz_seek(uint64_t handle, uint64_t offset) {
    return offset <= INT64_MAX && _fseeki64((FILE *)(uintptr_t)handle, (int64_t)offset, SEEK_SET) == 0;
}

uint32_t fz_workers(void) { return GetActiveProcessorCount(ALL_PROCESSOR_GROUPS); }

typedef struct {
    mz_zip_archive zip;
    FILE *file;
    HANDLE random_file;
} Archive;

/* miniz loads its central directory into memory. Bound any single allocation it requests. */
static const size_t zip_allocation_limit = 128u * 1024u * 1024u;

static void *zip_allocate(void *opaque, size_t items, size_t size) {
    (void)opaque;
    if (size && items > zip_allocation_limit / size) return NULL;
    return malloc(items * size);
}

static void zip_free(void *opaque, void *buffer) {
    (void)opaque;
    free(buffer);
}

static void *zip_reallocate(void *opaque, void *buffer, size_t items, size_t size) {
    (void)opaque;
    if (size && items > zip_allocation_limit / size) return NULL;
    return realloc(buffer, items * size);
}

static int zip_error(Archive *archive) {
    if (!fz_cancelled()) fprintf(stderr, "bloodzip: ZIP: %s\n",
                                  mz_zip_get_error_string(mz_zip_peek_last_error(&archive->zip)));
    return 0;
}

uint64_t fz_zip_open(const char *path) {
    Archive *archive = calloc(1, sizeof(*archive));
    if (!archive) return 0;
    archive->file = open_file(path, L"rb");
    if (archive->file) {
        int ok = mz_zip_reader_init_cfile(&archive->zip, archive->file, 0,
                                         MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY);
        if (ok) {
            HANDLE source = (HANDLE)_get_osfhandle(_fileno(archive->file));
            archive->random_file = ReOpenFile(source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                              FILE_FLAG_OVERLAPPED | FILE_FLAG_RANDOM_ACCESS);
            if (archive->random_file != INVALID_HANDLE_VALUE) return (uint64_t)(uintptr_t)archive;
            mz_zip_reader_end(&archive->zip);
        } else {
            zip_error(archive);
        }
        fclose(archive->file);
    }
    free(archive);
    return 0;
}

uint64_t fz_zip_count(uint64_t handle) {
    Archive *archive = (Archive *)(uintptr_t)handle;
    return mz_zip_reader_get_num_files(&archive->zip);
}

int fz_zip_entry(uint64_t handle, uint32_t index, char *name, size_t capacity, uint64_t *size) {
    Archive *archive = (Archive *)(uintptr_t)handle;
    mz_zip_archive_file_stat entry;
    if (!mz_zip_reader_file_stat(&archive->zip, index, &entry) || !entry.m_is_supported ||
        (entry.m_method != 0 && entry.m_method != 8)) return -1;
    unsigned kind = (entry.m_external_attr >> 16) & 0170000;
    if ((kind && kind != 0100000 && kind != 0040000) ||
        (entry.m_external_attr & 0x400)) return -1;
    if (entry.m_is_directory && (entry.m_uncomp_size != 0 || entry.m_crc32 != 0)) return -1;
    if (!entry.m_comp_size && (entry.m_uncomp_size || entry.m_crc32)) return -1;
    if (!entry.m_comp_size && !mz_zip_validate_file(&archive->zip, index,
                                                    MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY)) return -1;
    unsigned bytes = mz_zip_reader_get_filename(&archive->zip, index, name, (unsigned)capacity);
    if (bytes < 2 || bytes > capacity || memchr(name, 0, bytes - 1)) return -1;
    *size = entry.m_uncomp_size;
    return (int)(bytes - 1);
}

int fz_zip_directory(uint64_t handle, uint32_t index) {
    Archive *archive = (Archive *)(uintptr_t)handle;
    return mz_zip_reader_is_file_a_directory(&archive->zip, index);
}

typedef struct {
    FILE *file;
    uint64_t limit;
    uint64_t pending;
    uint32_t report;
} ZipOutput;

static size_t zip_write(void *opaque, mz_uint64 offset, const void *buffer, size_t bytes) {
    ZipOutput *out = opaque;
    if (fz_cancelled() || offset > out->limit || bytes > out->limit - offset) return 0;
    size_t written = fwrite(buffer, 1, bytes, out->file);
    if (out->report) {
        out->pending += written;
        if (out->pending >= 1024u * 1024u) {
            fz_progress_add(out->pending, 0);
            out->pending = 0;
        }
    }
    return written;
}

typedef struct {
    HANDLE file;
    HANDLE event;
} ZipInput;

/* Each worker has a private miniz cursor and event. The archive index is read-only. */
static size_t read_zip_at(void *opaque, mz_uint64 offset, void *buffer, size_t bytes) {
    ZipInput *in = opaque;
    if (fz_cancelled() || bytes > UINT32_MAX) return 0;
    OVERLAPPED op = {0};
    op.Offset = (DWORD)offset;
    op.OffsetHigh = (DWORD)(offset >> 32);
    op.hEvent = in->event;
    ResetEvent(in->event);
    DWORD received;
    if (!ReadFile(in->file, buffer, (DWORD)bytes, &received, &op)) {
        if (GetLastError() != ERROR_IO_PENDING ||
            !GetOverlappedResult(in->file, &op, &received, TRUE)) return 0;
    }
    return received;
}

uint64_t fz_zip_event(void) { return (uint64_t)(uintptr_t)CreateEventW(NULL, TRUE, FALSE, NULL); }
void fz_zip_event_close(uint64_t handle) { CloseHandle((HANDLE)(uintptr_t)handle); }

int fz_zip_extract(uint64_t handle, uint32_t index, const char *path, uint64_t size, uint64_t event, uint32_t report) {
    Archive *archive = (Archive *)(uintptr_t)handle;
    wchar_t *name = wide(path);
    HANDLE file = name ? CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL) : INVALID_HANDLE_VALUE;
    free(name);
    if (file == INVALID_HANDLE_VALUE) return 0;
    int fd = _open_osfhandle((intptr_t)file, _O_BINARY | _O_WRONLY);
    if (fd < 0) { CloseHandle(file); return 0; }
    FILE *out = _fdopen(fd, "wb");
    if (!out) { _close(fd); return 0; }
    ZipOutput output = {out, size, 0, report};
    ZipInput input = {archive->random_file, (HANDLE)(uintptr_t)event};
    mz_zip_archive reader = archive->zip;
    reader.m_pRead = read_zip_at;
    reader.m_pIO_opaque = &input;
    int ok = mz_zip_reader_extract_to_callback(&reader, index, zip_write, &output, 0);
    if (!ok && !fz_cancelled()) fprintf(stderr, "bloodzip: ZIP: %s\n",
                                        mz_zip_get_error_string(mz_zip_peek_last_error(&reader)));
    int success = (fclose(out) == 0) && ok;
    if (report) fz_progress_add(output.pending, success ? 1 : 0);
    return success;
}

void fz_zip_close(uint64_t handle) {
    Archive *archive = (Archive *)(uintptr_t)handle;
    mz_zip_reader_end(&archive->zip);
    CloseHandle(archive->random_file);
    fclose(archive->file);
    free(archive);
}

uint64_t fz_lz4_open(void) {
    LZ4F_dctx *context = NULL;
    return LZ4F_isError(LZ4F_createDecompressionContext(&context, LZ4F_VERSION)) ? 0 : (uint64_t)(uintptr_t)context;
}

void fz_lz4_close(uint64_t context) { LZ4F_freeDecompressionContext((LZ4F_dctx *)(uintptr_t)context); }

int64_t fz_lz4_pull(uint64_t context, const void *input, size_t input_size,
                    void *out, size_t output_size, uint64_t *used, uint64_t *produced) {
    size_t hint = LZ4F_decompress((LZ4F_dctx *)(uintptr_t)context, out, &output_size, input, &input_size, NULL);
    *used = input_size;
    *produced = output_size;
    return LZ4F_isError(hint) ? -1 : (int64_t)hint;
}

int fz_cuda_probe(void) {
    HMODULE cuda = LoadLibraryExW(L"nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cuda) return 0;
    typedef int (WINAPI *Init)(unsigned);
    typedef int (WINAPI *Count)(int *);
    typedef int (WINAPI *Attribute)(int *, int, int);
    Init init = (Init)GetProcAddress(cuda, "cuInit");
    Count count = (Count)GetProcAddress(cuda, "cuDeviceGetCount");
    Attribute attribute = (Attribute)GetProcAddress(cuda, "cuDeviceGetAttribute");
    int devices = 0;
    int supported = 0;
    if (init && count && attribute && init(0) == 0 && count(&devices) == 0) {
        for (int index = 0; index < devices; ++index) {
            int major = 0;
            if (attribute(&major, 75, index) == 0 && major >= 7) ++supported;
        }
    }
    FreeLibrary(cuda);
    return supported;
}
