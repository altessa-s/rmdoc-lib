/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <windows.h>

#include "test.h"

typedef struct {
  FILE_ID_INFO id;
  BY_HANDLE_FILE_INFORMATION legacy;
  DWORD id_error, legacy_error;
  DWORD type, type_error;
} test_file;

static test_file source, output;

static BOOL file_info_ex(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, void* out,
                         DWORD size) {
  test_file* f = file;
  CHECK(kind == FileIdInfo && size == sizeof f->id);
  SetLastError(f->id_error);
  if (f->id_error) return FALSE;
  memcpy(out, &f->id, size);
  return TRUE;
}

static BOOL file_info(HANDLE file, BY_HANDLE_FILE_INFORMATION* out) {
  test_file* f = file;
  SetLastError(f->legacy_error);
  if (f->legacy_error) return FALSE;
  *out = f->legacy;
  return TRUE;
}

static DWORD file_type(HANDLE file) {
  if (file == INVALID_HANDLE_VALUE) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FILE_TYPE_UNKNOWN;
  }
  test_file* f = file;
  if (f->type_error) SetLastError(f->type_error);
  return f->type;
}

static int source_fd = 3;
static bool bad_handle;

static int descriptor(FILE* f) { return f == stdin ? source_fd : 4; }

static intptr_t os_handle(int fd) {
  if (fd < 0 || (fd == 3 && bad_handle)) return -1;
  return (intptr_t)(fd == 3 ? &source : &output);
}

/* Exercise the production check with filesystem replies that NTFS cannot
 * produce on demand. The ordinary writer suite still uses the real APIs. */
#define _fileno descriptor
#define _get_osfhandle os_handle
#define GetFileType file_type
#define GetFileInformationByHandleEx file_info_ex
#define GetFileInformationByHandle file_info
#include "../src/rmd_io.c"

static rmd_status check(void) {
  return rmd_check_source(stdin, stdout, nullptr);
}

static void check_handles(void) {
  source_fd = -1;
  CHECK(check() == RMD_ERR_IO);
  source_fd = 3;
  bad_handle = true;
  CHECK(check() == RMD_ERR_IO);
  bad_handle = false;

  source.type = FILE_TYPE_PIPE;
  output.type = FILE_TYPE_UNKNOWN;
  output.type_error = ERROR_INVALID_HANDLE;
  CHECK(check() == RMD_ERR_IO);
  output.type_error = NO_ERROR;
  SetLastError(ERROR_ACCESS_DENIED);
  OK(check());
}

static void check_ids(void) {
  source.type = output.type = FILE_TYPE_DISK;
  OK(check());
  source.id.FileId.Identifier[0] = output.id.FileId.Identifier[0] = 1;
  CHECK(check() == RMD_ERR_INVALID_ARGUMENT);
  output.id.FileId.Identifier[15] = 2;
  OK(check());
  output.id = source.id;
  output.id.VolumeSerialNumber = UINT64_C(1) << 32;
  OK(check());

  DWORD unsupported[] = {ERROR_INVALID_PARAMETER, ERROR_NOT_SUPPORTED,
                         ERROR_INVALID_FUNCTION};
  for (size_t i = 0; i < sizeof unsupported / sizeof *unsupported; i++) {
    source.id_error = output.id_error = unsupported[i];
    source.legacy.nFileIndexLow = output.legacy.nFileIndexLow = 0;
    OK(check());
    source.legacy.nFileIndexLow = output.legacy.nFileIndexLow = 1;
    CHECK(check() == RMD_ERR_INVALID_ARGUMENT);
    output.legacy.nFileIndexHigh = 1;
    OK(check());
    output.legacy.nFileIndexHigh = 0;
  }

  output.id_error = NO_ERROR;
  output.id = source.id;
  OK(check());
  output.id_error = ERROR_ACCESS_DENIED;
  CHECK(check() == RMD_ERR_IO);
  output.id_error = ERROR_NOT_SUPPORTED;
  output.legacy_error = ERROR_INVALID_HANDLE;
  CHECK(check() == RMD_ERR_IO);
}

static void check_writer_identity_error(void) {
  const char* path = "windows-identity-error.rmdoc";
  rmd_writer* w = nullptr;
  rmd_error e = {0};
  OK(rmd_writer_open(path, RMD_STORE, RMD_DEVICE, &w, nullptr));

  /* File streams other than stdin use the mocked output handle. */
  output = (test_file){.type = FILE_TYPE_DISK, .id_error = ERROR_ACCESS_DENIED};
  CHECK(rmd_writer_add_file(w, STR("doc"), path, &e) == RMD_ERR_IO);
  CHECK(e.code == RMD_ERR_IO && e.actual == ERROR_ACCESS_DENIED &&
        e.limit == 0);
  CHECK(!strcmp(e.message,
                "cannot identify source or output file (Win32 error 5)"));

  output.id_error = ERROR_NOT_SUPPORTED;
  output.legacy_error = ERROR_INVALID_HANDLE;
  CHECK(rmd_writer_add_file(w, STR("doc"), path, &e) == RMD_ERR_IO);
  CHECK(e.code == RMD_ERR_IO && e.actual == ERROR_INVALID_HANDLE &&
        e.limit == 0);
  CHECK(!strcmp(e.message,
                "cannot identify source or output file (Win32 error 6)"));

  rmd_writer_close(w);
  CHECK(!remove(path));
}

int main(void) {
  check_handles();
  check_ids();
  check_writer_identity_error();
  puts("windows_io: passed");
  return 0;
}
