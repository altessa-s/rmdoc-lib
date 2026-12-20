/* Copyright 2026 ALTESSA SOLUTIONS INC.
 * Use of this source code is governed by an MIT-style license that can be
 * found in the LICENSE file. */

#include "fixtures.h"
#include "test.h"

/* Checks that names with a drive prefix are accepted when packed and rejected
 * when read back. */
static void check_drive_names(void) {
  const rmd_file file = {STR("ab:c"), DATA("x")};
  rmd_buffer b = {0};
  OK(rmd_pack(&file, 1, &b, nullptr));
  rmd_reader* r = open_buffer(b, nullptr);
  rmd_archive a = {0};
  OK(rmd_reader_unpack(r, nullptr, nullptr, &a, nullptr));
  CHECK(a.count == 1 && a.files[0].name.length == file.name.length);
  CHECK(!memcmp(a.files[0].name.bytes, file.name.bytes, file.name.length));
  rmd_archive_free(&a);
  rmd_reader_close(r);

  /* Replace both copies so the ZIP still describes the same entry. */
  size_t central = rmd_u32(b.bytes + b.size - 6);
  const char names[][sizeof "ab:c"] = {"C:/x", "z:/x", "A:bc", "a:bc"};

  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    memcpy(b.bytes + 30, names[i], file.name.length);
    memcpy(b.bytes + central + 46, names[i], file.name.length);
    rmd_error e = {0};
    r = nullptr;
    CHECK(rmd_reader_open((rmd_bytes){b.bytes, b.size}, nullptr, &r, &e) ==
          RMD_ERR_INVALID_NAME);
    CHECK(!r && e.code == RMD_ERR_INVALID_NAME);
    CHECK(e.name_length == file.name.length && !strcmp(e.name, names[i]));
  }

  rmd_buffer_free(&b);
}

/* Runs the fixture table, truncation of the sample and field-by-field
 * corruption of it. */
int main(void) {
  check_drive_names();

  for (size_t i = 0; i < sizeof fixtures / sizeof *fixtures; i++) {
    rmd_buffer b = {(uint8_t*)(uintptr_t)fixtures[i].data, fixtures[i].size};
    rmd_status actual = inspect(b, true);

    if (actual != fixtures[i].expected)
      fprintf(stderr, "fixture %s got %s\n", fixtures[i].name,
              rmd_status_string(actual));

    CHECK(actual == fixtures[i].expected);
  }

  rmd_buffer b = sample();
  size_t n = b.size;

  for (size_t i = 0; i < n; i++) {
    b.size = i;
    CHECK(inspect(b, true) != RMD_OK);
  }

  b.size = n;
  size_t central = rmd_u32(b.bytes + n - 6);
  struct mutation {
    size_t at;
    uint32_t value;
    int width;
    rmd_status expected;
  } changes[] = {{central + 8, 1, 2, RMD_ERR_ENCRYPTED_ENTRY},
                 {central + 10, 99, 2, RMD_ERR_UNSUPPORTED_COMPRESSION},
                 {central + 34, 1, 2, RMD_ERR_SPANNED_ARCHIVE},
                 {central + 42, UINT32_MAX, 4, RMD_ERR_MALFORMED_ARCHIVE},
                 {6, 8, 2, RMD_ERR_MALFORMED_ARCHIVE},
                 {8, 8, 2, RMD_ERR_MALFORMED_ARCHIVE},
                 {14, 123, 4, RMD_ERR_MALFORMED_ARCHIVE},
                 {18, 123, 4, RMD_ERR_MALFORMED_ARCHIVE},
                 {n - 18, 1, 2, RMD_ERR_SPANNED_ARCHIVE},
                 {n - 12, 2, 2, RMD_ERR_SPANNED_ARCHIVE},
                 {n - 6, UINT32_MAX, 4, RMD_ERR_MALFORMED_ARCHIVE}};

  for (size_t i = 0; i < sizeof changes / sizeof *changes; i++) {
    struct mutation m = changes[i];
    uint8_t old[4];
    memcpy(old, b.bytes + m.at, (size_t)m.width);

    if (m.width == 2)
      rmd_put16(b.bytes + m.at, (uint16_t)m.value);
    else
      rmd_put32(b.bytes + m.at, m.value);

    CHECK(inspect(b, false) == m.expected);
    memcpy(b.bytes + m.at, old, (size_t)m.width);
  }

  b.bytes[30 + strlen("doc.content")] ^= 1;
  CHECK(inspect(b, false) == RMD_OK);
  CHECK(inspect(b, true) == RMD_ERR_CHECKSUM_MISMATCH);
  rmd_reader* r = open_buffer(b, nullptr);
  size_t selected = 0;
  OK(rmd_reader_foreach(r, skip, &selected, discard, nullptr, nullptr));
  CHECK(selected == 3);
  rmd_reader_close(r);
  rmd_buffer_free(&b);
  puts("structure: passed");
  return 0;
}
