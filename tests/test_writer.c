/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <windows.h>
#endif

#include "test.h"

/* Checks that the writer's file is not inherited by child processes. */
static void check_private_stream(FILE* f) {
#ifdef _WIN32
  DWORD flags;
  CHECK(GetHandleInformation((HANDLE)_get_osfhandle(_fileno(f)), &flags));
  CHECK(!(flags & HANDLE_FLAG_INHERIT));
#else
  int flags = fcntl(fileno(f), F_GETFD);
  CHECK(flags != -1 && (flags & FD_CLOEXEC));
#endif
}

/* Checks the names, flags and sizes recorded for three named entries. */
static void check_named_entries(rmd_reader* r, const rmd_file files[3]) {
  const uint16_t flags[] = {0x0800, 0x0800, 0};
  size_t central = rmd_u32(r->data.bytes + r->data.size - 6);
  rmd_archive a = {0};
  OK(rmd_reader_unpack(r, nullptr, nullptr, &a, nullptr));
  CHECK(a.count == 3);

  for (size_t i = 0; i < a.count; i++) {
    const uint8_t* header = r->data.bytes + central;
    size_t local = rmd_u32(header + 42);
    CHECK(rmd_u16(r->data.bytes + local + 6) == flags[i]);
    CHECK(rmd_u16(header + 8) == flags[i]);
    CHECK(a.files[i].name.length == files[i].name.length);
    CHECK(memcmp(a.files[i].name.bytes, files[i].name.bytes,
                 files[i].name.length) == 0);
    CHECK(a.files[i].data.size == files[i].data.size);
    CHECK(memcmp(a.files[i].data.bytes, files[i].data.bytes,
                 files[i].data.size) == 0);
    central += 46 + files[i].name.length;
  }

  rmd_archive_free(&a);
}

/* Checks that e reports an invalid name with the length of name. */
static void check_name_error(const rmd_error* e, rmd_str name) {
  CHECK(e->code == RMD_ERR_INVALID_NAME && e->name_length == name.length);
  CHECK(!memcmp(e->name, name.bytes, name.length));
}

/* Checks that names with a drive prefix are refused by the writer for the
 * layout. */
static void check_drive_names(const char* path, rmd_layout layout) {
  const rmd_str bad[] = {STR("C:/data"), STR("c:/data"), STR("Z:data"),
                         STR("a:b"), STR("z:")};
  rmd_writer* w = nullptr;
  OK(rmd_writer_open(path, RMD_STORE, layout, &w, nullptr));

  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    rmd_file file = {bad[i], DATA("x")};
    rmd_error e = {0};
    CHECK(rmd_writer_add(w, file, RMD_STORE, &e) == RMD_ERR_INVALID_NAME);
    check_name_error(&e, file.name);

    e = (rmd_error){0};
    CHECK(rmd_writer_add_file(w, file.name, "missing-file", &e) ==
          RMD_ERR_INVALID_NAME);
    check_name_error(&e, file.name);

    if (layout == RMD_DEVICE) {
      rmd_buffer b = {0};
      e = (rmd_error){0};
      CHECK(rmd_pack(&file, 1, &b, &e) == RMD_ERR_INVALID_NAME);
      check_name_error(&e, file.name);
    }
  }

  const rmd_str good[] = {STR("ab:c"), STR("1:data"), STR("é:data"),
                          STR("dir/C:data")};

  for (size_t i = 0; i < sizeof good / sizeof *good; i++)
    OK(rmd_writer_add(w, (rmd_file){good[i], DATA("x")}, RMD_STORE, nullptr));

  OK(rmd_writer_finish(w, nullptr));
  rmd_writer_close(w);
}

/* Runs the writer checks: size helpers, entries, names, finishing and error
 * cases. */
int main(void) {
  CHECK(rmd_local_size(UINT16_MAX, UINT32_MAX) == UINT64_C(4295032860));
  CHECK(rmd_zip32_fits(UINT32_MAX - 122, 100));
  CHECK(!rmd_zip32_fits(UINT32_MAX - 122, 101));
  CHECK(!rmd_zip32_fits(UINT64_MAX, 100));
  const char *path = "writer-test.rmdoc", *source = "writer-source.bin";
  check_drive_names(path, RMD_DEVICE);
  check_drive_names(path, RMD_PACKAGE);

  rmd_writer* w = nullptr;
  OK(rmd_writer_open(path, RMD_STORE, RMD_DEVICE, &w, nullptr));
  CHECK(rmd_writer_finish(w, nullptr) == RMD_ERR_EMPTY_ARCHIVE);
  /* An empty staging file is already the writer's live output. */
  CHECK(rmd_writer_add_file(w, STR("self"), path, nullptr) ==
        RMD_ERR_INVALID_ARGUMENT);
#ifndef _WIN32
  CHECK(link(path, "writer-alias.bin") == 0);
  rmd_status alias =
      rmd_writer_add_file(w, STR("alias"), "writer-alias.bin", nullptr);
  CHECK(remove("writer-alias.bin") == 0);
  CHECK(alias == RMD_ERR_INVALID_ARGUMENT);
#endif
  CHECK(rmd_writer_add_file(w, STR("../x"), "missing-file", nullptr) ==
        RMD_ERR_INVALID_NAME);
  rmd_file files[] = {{STR("doc.content"), DATA("{\"pages\":[]}")},
                      {STR("doc/page.rm"), DATA("ink")},
                      {STR("other.metadata"), DATA("")}};

  for (size_t i = 0; i < 3; i++)
    OK(rmd_writer_add(w, files[i], RMD_DEFAULT_COMPRESSION, nullptr));

  CHECK(rmd_writer_add(w, files[0], RMD_STORE, nullptr) ==
        RMD_ERR_DUPLICATE_NAME);
  CHECK(rmd_writer_add_file(w, STR("doc.content"), "missing-file", nullptr) ==
        RMD_ERR_DUPLICATE_NAME);
  OK(rmd_writer_finish(w, nullptr));
  CHECK(rmd_writer_finish(w, nullptr) == RMD_ERR_ARCHIVE_FINISHED);
  CHECK(rmd_writer_add(w, files[0], RMD_STORE, nullptr) ==
        RMD_ERR_ARCHIVE_FINISHED);
  rmd_writer_close(w);
  rmd_buffer expected = sample();
  FILE* f = fopen(path, "rb");
  CHECK(f);
  uint8_t* bytes = malloc(expected.size + 1);
  CHECK(bytes);
  CHECK(fread(bytes, 1, expected.size + 1, f) == expected.size);
  CHECK(memcmp(bytes, expected.bytes, expected.size) == 0);
  fclose(f);
  free(bytes);
  rmd_buffer_free(&expected);
  size_t n = (1u << 20) + 137;
  uint8_t* payload = malloc(n);
  CHECK(payload);
  memset(payload, 'a', n);
  OK(rmd_fopen(source, true, &f, nullptr));
  CHECK(f);
  check_private_stream(f);
  CHECK(fwrite(payload, 1, n, f) == n);
  CHECK(!fclose(f));

  OK(rmd_fopen(source, false, &f, nullptr));
  CHECK(f);
  check_private_stream(f);
  CHECK(!fclose(f));

  rmd_file named[] = {{STR("doc-é.pdf"), {payload, n}},
                      {STR("Привет.content"), {payload, n}},
                      {STR("doc.pagedata"), DATA("x")}};
  rmd_limits limits = rmd_limits_format();
  rmd_buffer packed = {0};
  OK(rmd_pack(named, 3, &packed, nullptr));
  rmd_reader* r = open_buffer(packed, &limits);
  check_named_entries(r, named);
  rmd_reader_close(r);
  rmd_buffer_free(&packed);

  OK(rmd_writer_open(path, RMD_DEFLATE, RMD_DEVICE, &w, nullptr));
  OK(rmd_writer_add_file(w, named[0].name, source, nullptr));
  OK(rmd_writer_add(w, named[1], RMD_DEFAULT_COMPRESSION, nullptr));
  OK(rmd_writer_add(w, named[2], RMD_DEFLATE, nullptr));
  OK(rmd_writer_finish(w, nullptr));
  rmd_writer_close(w);

  OK(rmd_reader_open_file(path, &limits, &r, nullptr));
  CHECK(rmd_reader_entry(r, 0)->method == 0);
  CHECK(rmd_reader_entry(r, 1)->method == 8);
  CHECK(rmd_reader_entry(r, 2)->method == 0);
  check_named_entries(r, named);
  rmd_reader_close(r);
  free(payload);
  OK(rmd_writer_open(path, RMD_STORE, RMD_PACKAGE, &w, nullptr));
  OK(rmd_writer_add(w, (rmd_file){STR("OEBPS/.rels/book.xml"), DATA("x")},
                    RMD_STORE, nullptr));
  OK(rmd_writer_finish(w, nullptr));
  rmd_writer_close(w);
  CHECK(rmd_reader_open_file(path, nullptr, &r, nullptr) ==
        RMD_ERR_INVALID_NAME);

  /* The second streamed source reuses the writer's chunk buffer, and both
   * entries must still carry the whole file. */
  OK(rmd_writer_open(path, RMD_STORE, RMD_DEVICE, &w, nullptr));
  OK(rmd_writer_add_file(w, STR("first.pdf"), source, nullptr));
  OK(rmd_writer_add_file(w, STR("second.pdf"), source, nullptr));
  OK(rmd_writer_finish(w, nullptr));
  rmd_writer_close(w);
  OK(rmd_reader_open_file(path, &limits, &r, nullptr));
  CHECK(rmd_reader_count(r) == 2);
  CHECK(rmd_reader_entry(r, 0)->uncompressed_size == n &&
        rmd_reader_entry(r, 1)->uncompressed_size == n);
  CHECK(rmd_reader_entry(r, 0)->crc32 == rmd_reader_entry(r, 1)->crc32);
  rmd_reader_close(r);
  CHECK(!remove(path));
  CHECK(!remove(source));
  puts("writer: passed");
  return 0;
}
