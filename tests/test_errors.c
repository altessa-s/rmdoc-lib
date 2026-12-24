/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "fixtures.h"
#include "test.h"

#ifndef _WIN32
static volatile sig_atomic_t expired;

/* Signal handler that marks the deadline as expired. */
static void deadline(int sig) {
  (void)sig;
  expired = 1;
}

/* Checks that e is an I/O error carrying code and message. */
static void check_io_error(const rmd_error* e, int code, const char* message) {
  char expected[sizeof e->message];
  snprintf(expected, sizeof expected, "%s (errno %d: %s)", message, code,
           strerror(code));
  CHECK(e->code == RMD_ERR_IO && e->actual == (uint64_t)code && e->limit == 0);
  CHECK(!strcmp(e->message, expected));
}

/* Checks the errors of opening files that are missing, unreadable or unusable.
 */
static void check_file_errors(void) {
  rmd_error e = {0};
  rmd_reader* r = nullptr;
  rmd_writer* w = nullptr;

  /* An empty POSIX pathname always fails with ENOENT. */
  CHECK(rmd_reader_open_file("", nullptr, &r, &e) == RMD_ERR_IO);
  check_io_error(&e, ENOENT, "cannot map archive file");
  CHECK(rmd_writer_open("", RMD_STORE, RMD_DEVICE, &w, &e) == RMD_ERR_IO);
  check_io_error(&e, ENOENT, "cannot open output file");

  e = (rmd_error){.actual = UINT64_MAX, .limit = UINT64_MAX};
  errno = EACCES;
  CHECK(rmd_reader_open_file(".", nullptr, &r, &e) == RMD_ERR_IO);
  CHECK(e.code == RMD_ERR_IO && e.actual == 0 && e.limit == 0);
  CHECK(!strcmp(e.message, "cannot map archive file"));

  const char* path = "io-error-writer.rmdoc";
  OK(rmd_writer_open(path, RMD_STORE, RMD_DEVICE, &w, nullptr));
  CHECK(rmd_writer_add_file(w, STR("doc"), "", &e) == RMD_ERR_IO);
  check_io_error(&e, ENOENT, "cannot open source file");
  rmd_writer_close(w);
  CHECK(!remove(path));
}

/* Checks that reading a FIFO is rejected instead of blocking. */
static void check_fifo(void) {
  const char* path = "reader-input.fifo";
  CHECK(!mkfifo(path, 0600));
  struct sigaction action = {.sa_handler = deadline}, previous;
  sigemptyset(&action.sa_mask);
  CHECK(!sigaction(SIGALRM, &action, &previous));

  /* Interrupt a blocking open so a regression cannot hang the suite. */
  rmd_reader* r = nullptr;
  alarm(3);
  rmd_status status = rmd_reader_open_file(path, nullptr, &r, nullptr);
  alarm(0);
  CHECK(!sigaction(SIGALRM, &previous, nullptr));
  CHECK(!remove(path));
  CHECK(!expired && status == RMD_ERR_IO && !r);
}
#else
/* Checks the errors of path functions when allocation fails. */
static void check_path_allocation(void) {
  rmd_reader* r = nullptr;
  rmd_writer* w = nullptr;
  rmd_error e = {0};
  rmd_test_fail_after(0);
  CHECK(rmd_reader_open_file("path-oom.rmdoc", nullptr, &r, &e) ==
        RMD_ERR_OUT_OF_MEMORY);
  CHECK(!r && e.code == RMD_ERR_OUT_OF_MEMORY);
  rmd_test_fail_after(1);
  CHECK(rmd_writer_open("path-oom.rmdoc", RMD_STORE, RMD_DEVICE, &w, &e) ==
        RMD_ERR_OUT_OF_MEMORY);
  CHECK(!w && e.code == RMD_ERR_OUT_OF_MEMORY);
  rmd_test_fail_after(SIZE_MAX);
  OK(rmd_writer_open("path-oom.rmdoc", RMD_STORE, RMD_DEVICE, &w, nullptr));
  rmd_test_fail_after(0);
  CHECK(rmd_writer_add_file(w, STR("doc"), "source.bin", &e) ==
        RMD_ERR_OUT_OF_MEMORY);
  CHECK(e.code == RMD_ERR_OUT_OF_MEMORY);
  rmd_test_fail_after(SIZE_MAX);
  OK(rmd_writer_add(w, (rmd_file){STR("doc"), DATA("x")}, RMD_STORE, nullptr));
  OK(rmd_writer_finish(w, nullptr));
  rmd_writer_close(w);
  CHECK(!remove("path-oom.rmdoc"));
}
#endif

/* Runs the file and allocation error checks. */
int main(void) {
#ifndef _WIN32
  check_file_errors();
  check_fifo();
#else
  check_path_allocation();
#endif
  rmd_error e = {0};
  rmd_reader* sentinel = (rmd_reader*)(uintptr_t)1;
  CHECK(rmd_reader_open((rmd_bytes){nullptr, 1}, nullptr, &sentinel, &e) ==
        RMD_ERR_INVALID_ARGUMENT);
  CHECK(sentinel == (rmd_reader*)(uintptr_t)1 &&
        e.code == RMD_ERR_INVALID_ARGUMENT);
  CHECK(rmd_validate_name((rmd_str){nullptr, 1000}, RMD_DEVICE, &e) ==
        RMD_ERR_INVALID_NAME);
  CHECK(rmd_validate_name(STR("../doc"), RMD_DEVICE, &e) ==
        RMD_ERR_INVALID_NAME);
  /* Callers can pass the previous diagnostic name back to the validator. */
  CHECK(rmd_validate_name((rmd_str){e.name, e.name_length}, RMD_DEVICE, &e) ==
        RMD_ERR_INVALID_NAME);
  CHECK(e.name_length == 6 && !strcmp(e.name, "../doc"));

  rmd_buffer seed = sample();
  bool success = false;

  for (size_t budget = 0; budget < 300; budget++) {
    rmd_test_fail_after(budget);
    rmd_reader* r = nullptr;
    rmd_status s =
        rmd_reader_open((rmd_bytes){seed.bytes, seed.size}, nullptr, &r, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      rmd_reader_close(r);
      success = true;
      break;
    }

    CHECK(s == RMD_ERR_OUT_OF_MEMORY && r == nullptr);
  }

  CHECK(success);
  rmd_reader* r = open_buffer(seed, nullptr);
  size_t visited = 0;
  /* Stored payloads are borrowed. Only the selection bitmap needs memory. */
  rmd_test_fail_after(1);
  rmd_status status =
      rmd_reader_foreach(r, nullptr, nullptr, discard, &visited, &e);
  rmd_test_fail_after(SIZE_MAX);
  CHECK(status == RMD_OK && visited == 3);

  /* After selection and the file table, unpack needs its first owned payload.
   */
  rmd_archive archive = {0};
  rmd_test_fail_after(2);
  status = rmd_reader_unpack(r, nullptr, nullptr, &archive, &e);
  rmd_test_fail_after(SIZE_MAX);
  CHECK(status == RMD_ERR_OUT_OF_MEMORY && !archive._storage);
  CHECK(e.name_length == STR("doc.content").length &&
        !strcmp(e.name, "doc.content"));

  success = false;

  for (size_t budget = 0; budget < 100; budget++) {
    rmd_archive a = {0};
    rmd_test_fail_after(budget);
    rmd_status s = rmd_reader_unpack(r, nullptr, nullptr, &a, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      rmd_archive_free(&a);
      success = true;
      break;
    }

    CHECK(s == RMD_ERR_OUT_OF_MEMORY && a.count == 0 && !a._storage);
  }

  CHECK(success);
  success = false;

  for (size_t budget = 0; budget < 100; budget++) {
    rmd_strings ids = {0};
    rmd_test_fail_after(budget);
    rmd_status s = rmd_reader_document_ids(r, &ids, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      rmd_strings_free(&ids);
      success = true;
      break;
    }

    CHECK(s == RMD_ERR_OUT_OF_MEMORY && !ids._storage);
  }

  CHECK(success);
  rmd_reader_close(r);
  rmd_buffer_free(&seed);
  seed = (rmd_buffer){(uint8_t*)(uintptr_t)fixture_deflated,
                      sizeof fixture_deflated};
  r = open_buffer(seed, nullptr);
  success = false;

  for (size_t budget = 0; budget < 100; budget++) {
    rmd_test_fail_after(budget);
    rmd_status s =
        rmd_reader_foreach(r, nullptr, nullptr, discard, nullptr, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      success = true;
      break;
    }

    CHECK(s == RMD_ERR_OUT_OF_MEMORY);
  }

  CHECK(success);
  rmd_reader_close(r);
  const rmd_file file = {STR("doc.content"), DATA("test payload")};
  success = false;

  for (size_t budget = 0; budget < 100; budget++) {
    rmd_buffer b = {0};
    rmd_test_fail_after(budget);
    rmd_status s = rmd_pack(&file, 1, &b, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      rmd_buffer_free(&b);
      success = true;
      break;
    }

    CHECK(s == RMD_ERR_OUT_OF_MEMORY && !b.bytes);
  }

  CHECK(success);
  success = false;

  for (size_t budget = 0; budget < 100; budget++) {
    rmd_writer* w = nullptr;
    OK(rmd_writer_open("oom-writer.rmdoc", RMD_DEFLATE, RMD_DEVICE, &w,
                       nullptr));
    rmd_test_fail_after(budget);
    rmd_status s = rmd_writer_add(w, file, RMD_DEFAULT_COMPRESSION, &e);
    rmd_test_fail_after(SIZE_MAX);

    if (s == RMD_OK) {
      OK(rmd_writer_finish(w, nullptr));
      success = true;
    } else
      CHECK(s == RMD_ERR_OUT_OF_MEMORY);
    rmd_writer_close(w);

    if (success) break;
  }

  CHECK(success);
  CHECK(!remove("oom-writer.rmdoc"));
  puts("errors: passed");
  return 0;
}
