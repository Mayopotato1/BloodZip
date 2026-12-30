#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "progress.h"

enum { NAME_LIMIT = 4096, SAMPLES = 8, INTERVAL_MS = 200 };
static struct {
    HANDLE stop, thread;
    uint64_t total, files;
    volatile LONG64 bytes, completed, last_name;
    SRWLOCK name_lock;
    char name[NAME_LIMIT];
    size_t name_length;
    uint32_t known;
    uint64_t times[SAMPLES], totals[SAMPLES];
    unsigned samples;
} progress = {.name_lock = SRWLOCK_INIT};

static uint64_t count(volatile LONG64 *word) {
    return (uint64_t)InterlockedCompareExchange64(word, 0, 0);
}

void fz_progress_add(uint64_t bytes, uint64_t files) {
    if (bytes) InterlockedAdd64(&progress.bytes, (LONG64)bytes);
    if (files) InterlockedAdd64(&progress.completed, (LONG64)files);
}

static void copy_name(const char *name, size_t length) {
    progress.name_length = length < NAME_LIMIT ? length : NAME_LIMIT;
    if (progress.name_length) memcpy(progress.name, name, progress.name_length);
}

void fz_progress_name(const char *name, size_t length) {
    uint64_t now = GetTickCount64(), last = count(&progress.last_name);
    if (now - last < INTERVAL_MS / 2) return;
    if (InterlockedCompareExchange64(&progress.last_name, (LONG64)now, (LONG64)last) != (LONG64)last) return;
    AcquireSRWLockExclusive(&progress.name_lock);
    copy_name(name, length);
    ReleaseSRWLockExclusive(&progress.name_lock);
}

static void packet(int phase, uint32_t known, uint64_t total, uint64_t bytes, uint64_t files,
                   uint64_t completed, uint64_t speed, int64_t eta, int percent, const char *name) {
    fprintf(stderr, "BZP1\t%d\t%u\t%llu\t%llu\t%llu\t%llu\t%llu\t%lld\t%d\t%s\n",
        phase, known, (unsigned long long)total, (unsigned long long)bytes, (unsigned long long)files,
        (unsigned long long)completed, (unsigned long long)speed, (long long)eta, percent, name);
    fflush(stderr);
}

static void emit(int final) {
    uint64_t completed = count(&progress.completed);
    uint64_t bytes = count(&progress.bytes), now = GetTickCount64();
    unsigned n = progress.samples++;
    unsigned base = n < SAMPLES ? 0 : (n - SAMPLES + 1) % SAMPLES;
    uint64_t span = n ? now - progress.times[base] : 0;
    uint64_t speed = span >= INTERVAL_MS ? (uint64_t)((double)(bytes - progress.totals[base]) * 1000 / span) : 0;
    progress.times[n % SAMPLES] = now;
    progress.totals[n % SAMPLES] = bytes;
    uint32_t known = progress.known || final;
    uint64_t total = progress.known ? progress.total : final ? bytes : 0;
    int64_t eta = known && total <= bytes ? 0 :
        known && speed ? (int64_t)((total - bytes) / speed + ((total - bytes) % speed != 0)) : -1;
    int percent = -1;
    if (known) {
        if (total) percent = bytes >= total ? 100 : (int)((double)bytes * 100 / total);
        else if (progress.files) percent = (int)((double)completed * 100 / progress.files);
        else percent = final ? 100 : 0;
    }
    static const char digits[] = "0123456789abcdef";
    char hex[NAME_LIMIT * 2 + 1];
    AcquireSRWLockShared(&progress.name_lock);
    size_t length = progress.name_length;
    for (size_t i = 0; i < length; ++i) {
        unsigned byte = (unsigned char)progress.name[i];
        hex[i * 2] = digits[byte >> 4];
        hex[i * 2 + 1] = digits[byte & 15];
    }
    ReleaseSRWLockShared(&progress.name_lock);
    hex[length * 2] = 0;
    packet(final, known, total, bytes, progress.files, completed, speed, eta, percent, hex);
}

static DWORD WINAPI sampler(void *unused) {
    (void)unused;
    while (WaitForSingleObject(progress.stop, INTERVAL_MS) == WAIT_TIMEOUT) emit(0);
    return 0;
}

void fz_progress_begin(uint32_t known, uint64_t bytes, uint64_t files, const char *name, size_t length) {
    progress.known = known;
    progress.total = bytes;
    progress.files = files;
    copy_name(name, length);
    emit(0);
    progress.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (progress.stop) progress.thread = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
}

void fz_progress_plan(uint32_t known, uint64_t bytes, uint64_t files) {
    packet(2, known, bytes, 0, files, 0, 0, -1, -1, "");
}

void fz_progress_finish(uint32_t success) {
    if (progress.thread) {
        SetEvent(progress.stop);
        WaitForSingleObject(progress.thread, INFINITE);
        CloseHandle(progress.thread);
    }
    if (progress.stop) CloseHandle(progress.stop);
    if (success && progress.samples) emit(1);
}
