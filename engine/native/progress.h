#pragma once
#include <stddef.h>
#include <stdint.h>

void fz_progress_begin(uint32_t known, uint64_t bytes, uint64_t files, const char *name, size_t length);
void fz_progress_plan(uint32_t known, uint64_t bytes, uint64_t files);
void fz_progress_add(uint64_t bytes, uint64_t files);
void fz_progress_name(const char *name, size_t length);
void fz_progress_finish(uint32_t success);
