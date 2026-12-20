/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "test.h"

/* POSIX permits strerror to reuse a single buffer across callers. */
static char* shared_strerror(int code) {
  static char buffer[64];
  snprintf(buffer, sizeof buffer, "error %d", code);
  return buffer;
}

/* Replacement for fileno that always fails with no descriptor. */
static int missing_descriptor(FILE* stream) {
  (void)stream;
  return -1;
}

#define strerror shared_strerror
#define fileno missing_descriptor
#include "../src/rmd_io.c"

/* Checks that error text does not depend on a shared strerror buffer and that a
 * failed identity check reports no OS code. */
int main(void) {
  rmd_error e = {0};
  const char* previous = shared_strerror(0);
  CHECK(rmd_io_fail(&e, EIO, "read failed") == RMD_ERR_IO);
  CHECK(!strcmp(previous, "error 0"));

  /* The failed stream operation supplies no errno of its own. */
  errno = -1;
  CHECK(rmd_check_source(stdin, stdout, &e) == RMD_ERR_IO);
  CHECK(e.code == RMD_ERR_IO && e.actual == 0 && e.limit == 0);
  CHECK(!strcmp(e.message, "cannot identify source or output file"));

  puts("posix_io: passed");
  return 0;
}
