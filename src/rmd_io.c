/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include <errno.h>

#include "rmd_internal.h"

static rmd_status open_error(void) {
  return errno == ENOMEM ? RMD_ERR_OUT_OF_MEMORY : RMD_ERR_IO;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <share.h>
#include <wchar.h>
#include <windows.h>

/* Converts a UTF-8 path to a newly allocated wide string for the Win32
 * wide-char APIs, distinguishing invalid input from allocation failure. */
static rmd_status wide_path(const char* path, wchar_t** out) {
  int n =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
  if (!n) return RMD_ERR_IO;
  wchar_t* p = rmd_calloc((size_t)n, sizeof *p);
  if (!p) return RMD_ERR_OUT_OF_MEMORY;
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, p, n)) {
    free(p);
    return RMD_ERR_IO;
  }
  *out = p;
  return RMD_OK;
}

rmd_status rmd_fopen(const char* path, bool write, FILE** out) {
  wchar_t* p;
  rmd_status status = wide_path(path, &p);
  if (status != RMD_OK) return status;
  FILE* f = _wfsopen(p, write ? L"wbN" : L"rbN", _SH_DENYNO);
  if (!f) status = open_error();
  free(p);
  if (status == RMD_OK) *out = f;
  return status;
}

static rmd_status disk_handle(FILE* stream, HANDLE* disk) {
  int fd = _fileno(stream);
  if (fd < 0) return RMD_ERR_IO;
  HANDLE handle = (HANDLE)_get_osfhandle(fd);
  if (handle == INVALID_HANDLE_VALUE) return RMD_ERR_IO;

  SetLastError(NO_ERROR);
  DWORD type = GetFileType(handle);
  if (type == FILE_TYPE_UNKNOWN && GetLastError() != NO_ERROR)
    return RMD_ERR_IO;
  *disk = type == FILE_TYPE_DISK ? handle : nullptr;
  return RMD_OK;
}

static rmd_status file_id(HANDLE file, FILE_ID_INFO* id, bool* legacy) {
  *legacy = false;
  if (GetFileInformationByHandleEx(file, FileIdInfo, id, sizeof *id))
    return RMD_OK;
  DWORD error = GetLastError();
  if (error != ERROR_INVALID_PARAMETER && error != ERROR_NOT_SUPPORTED &&
      error != ERROR_INVALID_FUNCTION)
    return RMD_ERR_IO;

  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(file, &info)) return RMD_ERR_IO;
  *legacy = true;
  *id = (FILE_ID_INFO){.VolumeSerialNumber = info.dwVolumeSerialNumber};
  uint64_t index = (uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow;
  memcpy(id->FileId.Identifier, &index, sizeof index);
  return RMD_OK;
}

rmd_status rmd_check_source(FILE* source, FILE* output) {
  HANDLE a, b;
  if (disk_handle(source, &a) != RMD_OK || disk_handle(output, &b) != RMD_OK)
    return RMD_ERR_IO;
  if (!a || !b) return RMD_OK;

  FILE_ID_INFO x, y;
  bool legacy_x, legacy_y;
  if (file_id(a, &x, &legacy_x) != RMD_OK ||
      file_id(b, &y, &legacy_y) != RMD_OK)
    return RMD_ERR_IO;

  /* Only nonzero IDs from the same scheme and volume establish identity. */
  const FILE_ID_128 missing = {0};
  if (legacy_x == legacy_y && x.VolumeSerialNumber == y.VolumeSerialNumber &&
      memcmp(&x.FileId, &missing, sizeof missing) != 0 &&
      memcmp(&x.FileId, &y.FileId, sizeof x.FileId) == 0)
    return RMD_ERR_INVALID_ARGUMENT;
  return RMD_OK;
}

int rmd_seek(FILE* f, uint64_t position) {
  return _fseeki64(f, (int64_t)position, SEEK_SET);
}

void rmd_unmap(rmd_bytes data) {
  if (data.size) UnmapViewOfFile(data.bytes);
}

/* Memory-maps path read-only into *out (empty if the file is zero bytes);
 * fails for anything that is not a regular, readable file. */
static rmd_status map_file(const char* path, rmd_bytes* out) {
  wchar_t* p;
  rmd_status status = wide_path(path, &p);
  if (status != RMD_OK) return status;
  HANDLE file = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  free(p);
  if (file == INVALID_HANDLE_VALUE) return RMD_ERR_IO;
  LARGE_INTEGER n;
  if (!GetFileSizeEx(file, &n) || n.QuadPart < 0 ||
      (uint64_t)n.QuadPart > SIZE_MAX) {
    CloseHandle(file);
    return RMD_ERR_IO;
  }
  if (!n.QuadPart) {
    CloseHandle(file);
    *out = (rmd_bytes){0};
    return RMD_OK;
  }
  HANDLE mapping =
      CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  CloseHandle(file);
  if (!mapping) return RMD_ERR_IO;
  const uint8_t* data = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  CloseHandle(mapping);
  if (!data) return RMD_ERR_IO;
  *out = (rmd_bytes){data, (size_t)n.QuadPart};
  return RMD_OK;
}
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

rmd_status rmd_fopen(const char* path, bool write, FILE** out) {
  int flags = write ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY;
  int fd = open(path, flags | O_CLOEXEC, 0666);
  if (fd < 0) return open_error();
  FILE* f = fdopen(fd, write ? "wb" : "rb");
  if (!f) {
    rmd_status status = open_error();
    close(fd);
    return status;
  }
  *out = f;
  return RMD_OK;
}

rmd_status rmd_check_source(FILE* source, FILE* output) {
  struct stat a, b;
  if (fstat(fileno(source), &a) || fstat(fileno(output), &b)) return RMD_ERR_IO;
  return S_ISREG(a.st_mode) && a.st_dev == b.st_dev && a.st_ino == b.st_ino
             ? RMD_ERR_INVALID_ARGUMENT
             : RMD_OK;
}

int rmd_seek(FILE* f, uint64_t position) {
  return fseeko(f, (off_t)position, SEEK_SET);
}

void rmd_unmap(rmd_bytes data) {
  if (data.size) munmap((void*)(uintptr_t)data.bytes, data.size);
}

/* Memory-maps path read-only into *out (empty if the file is zero bytes);
 * fails for anything that is not a regular, readable file. */
static rmd_status map_file(const char* path, rmd_bytes* out) {
  /* A FIFO must reach fstat even when it has no writer. */
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return open_error();
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 ||
      (uint64_t)st.st_size > SIZE_MAX) {
    close(fd);
    return RMD_ERR_IO;
  }
  size_t n = (size_t)st.st_size;
  if (!n) {
    close(fd);
    *out = (rmd_bytes){0};
    return RMD_OK;
  }
  void* p = mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (p == MAP_FAILED) return RMD_ERR_IO;
  *out = (rmd_bytes){p, n};
  return RMD_OK;
}
#endif

rmd_status rmd_reader_open_file(const char* path, const rmd_limits* limits,
                                rmd_reader** out, rmd_error* e) {
  if (!path || !out) return RMD_FAIL(e, RMD_ERR_INVALID_ARGUMENT, nullptr);
  rmd_bytes data = {0};
  rmd_status status = map_file(path, &data);
  if (status != RMD_OK) return RMD_FAIL(e, status, "cannot map archive file");
  rmd_reader* r = nullptr;
  status = rmd_reader_open(data, limits, &r, e);
  if (status != RMD_OK) {
    rmd_unmap(data);
    return status;
  }
  r->mapped = true;
  *out = r;
  return RMD_OK;
}
