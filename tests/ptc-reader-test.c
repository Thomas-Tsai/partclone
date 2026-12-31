/**
 * ptc-reader-test.c - tests for the opaque bitmap and image reader API
 *
 * Clones a mostly-zero raw source into a format 0002 image, builds a
 * synthetic format 0001 image with omitted blocks, and checks PtcBitmap and
 * PtcReader random/sequential reads against the source.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "libpartclone.h"

static int failures;

static void
fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    fprintf(stderr, "FAIL: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    failures++;
}

static int
path_join(char *dst, size_t size, const char *dir, const char *name)
{
    int n = snprintf(dst, size, "%s/%s", dir, name);

    return n > 0 && (size_t)n < size ? 0 : -1;
}

static void
make_pattern(unsigned char *buf, size_t len, unsigned seed)
{
    for (size_t i = 0; i < len; i++)
        buf[i] = (unsigned char)((i * 29u + seed * 17u + 3u) & 0xffu);
}

static int
make_source(const char *path, size_t size)
{
    unsigned char block[512];
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

    if (fd < 0)
        return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    make_pattern(block, sizeof(block), 1);
    if (pwrite(fd, block, sizeof(block), 5 * 512) != (ssize_t)sizeof(block)) {
        close(fd);
        return -1;
    }
    make_pattern(block, sizeof(block), 2);
    if (pwrite(fd, block, sizeof(block), 100 * 512) != (ssize_t)sizeof(block)) {
        close(fd);
        return -1;
    }
    return close(fd);
}

static int
make_0001_image(const char *path, const unsigned char *block1,
                const unsigned char *block3)
{
    unsigned char header[4160];
    unsigned char bitmap[4] = { 0, 1, 0, 1 };
    unsigned char crc[4] = { 0, 0, 0, 0 };
    int fd;
    uint32_t block_size = 512;
    uint64_t device_size = 2048;
    uint64_t totalblock = 4;
    uint64_t usedblocks = 2;

    memset(header, 0, sizeof(header));
    memcpy(header + 0, "partclone-image", 15);
    memcpy(header + 15, "raw", 3);
    memcpy(header + 30, "0001", 4);
    memcpy(header + 36, &block_size, sizeof(block_size));
    memcpy(header + 40, &device_size, sizeof(device_size));
    memcpy(header + 48, &totalblock, sizeof(totalblock));
    memcpy(header + 56, &usedblocks, sizeof(usedblocks));

    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return -1;
    if (write(fd, header, sizeof(header)) != (ssize_t)sizeof(header) ||
        write(fd, bitmap, sizeof(bitmap)) != (ssize_t)sizeof(bitmap) ||
        write(fd, "BiTmAgIc", 8) != 8 ||
        write(fd, block1, 512) != 512 ||
        write(fd, crc, sizeof(crc)) != (ssize_t)sizeof(crc) ||
        write(fd, block3, 512) != 512 ||
        write(fd, crc, sizeof(crc)) != (ssize_t)sizeof(crc)) {
        close(fd);
        return -1;
    }
    return close(fd);
}

static int
read_source(const char *path, unsigned char *buf, size_t len, off_t offset)
{
    size_t done = 0;
    int fd = open(path, O_RDONLY);

    if (fd < 0)
        return -1;
    while (done < len) {
        ssize_t n = pread(fd, buf + done, len - done, offset + (off_t)done);
        if (n <= 0) {
            close(fd);
            return -1;
        }
        done += (size_t)n;
    }
    close(fd);
    return 0;
}

static int
compare_with_source(const char *source, uint64_t offset,
                    const unsigned char *actual, size_t len)
{
    unsigned char *expected = malloc(len);

    if (expected == NULL)
        return -1;
    if (read_source(source, expected, len, (off_t)offset) != 0) {
        free(expected);
        return -1;
    }
    int equal = memcmp(expected, actual, len) == 0;
    if (!equal) {
        for (size_t i = 0; i < len; i++) {
            if (expected[i] != actual[i]) {
                fprintf(stderr, "mismatch at offset %llu: %02x != %02x\n",
                        (unsigned long long)(offset + i), expected[i],
                        actual[i]);
                break;
            }
        }
    }
    free(expected);
    return equal ? 0 : -1;
}

static void
remove_directory(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *entry;

    if (d == NULL)
        return;
    while ((entry = readdir(d)) != NULL) {
        char path[PATH_MAX];

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
            continue;
        if (path_join(path, sizeof(path), dir, entry->d_name) == 0)
            unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

static int
run_client(PtcMode mode, const char *backend, const char *source,
           const char *target, PtcError *error)
{
    PtcClient *client = ptc_client_new();
    int status;

    if (client == NULL)
        return PTC_ERR_NOMEM;
    ptc_client_set_mode(client, mode);
    ptc_client_set_backend(client, backend);
    ptc_client_set_source(client, source);
    ptc_client_set_target(client, target);
    ptc_client_set_quiet(client, 1);
    ptc_client_set_check(client, 0);
    ptc_client_set_overwrite(client, 1);
    status = ptc_client_run(client, NULL, NULL, NULL, error);
    ptc_client_free(client);
    return status;
}

static void
test_bitmap_api(void)
{
    PtcError error;
    PtcBitmap *bm, *full;
    uint8_t packed[13];

    ptc_error_clear(&error);
    bm = ptc_bitmap_new(100, 0, &error);
    if (bm == NULL) {
        fail("ptc_bitmap_new failed: %s", error.message);
        return;
    }
    if (ptc_bitmap_get_block_count(bm) != 100 ||
        ptc_bitmap_get_used_count(bm) != 0)
        fail("new empty bitmap has wrong counts");
    if (ptc_bitmap_test(bm, 3, &error) != 0)
        fail("empty bitmap bit 3 is set");
    if (ptc_bitmap_set(bm, 3, &error) != PTC_OK ||
        ptc_bitmap_test(bm, 3, &error) != 1 ||
        ptc_bitmap_get_used_count(bm) != 1)
        fail("ptc_bitmap_set failed");
    if (ptc_bitmap_set(bm, 3, &error) != PTC_OK ||
        ptc_bitmap_get_used_count(bm) != 1)
        fail("setting a bit twice changed the used count");
    if (ptc_bitmap_export_packed(bm, packed, sizeof(packed), &error) != PTC_OK)
        fail("ptc_bitmap_export_packed failed: %s", error.message);
    else if (packed[0] != 0x08u)
        fail("packed bitmap byte is 0x%02x, expected 0x08", packed[0]);
    if (ptc_bitmap_export_packed(bm, packed, 1, &error) != PTC_ERR_INVALID_ARG)
        fail("tiny export buffer was accepted");
    if (ptc_bitmap_clear(bm, 3, &error) != PTC_OK ||
        ptc_bitmap_test(bm, 3, &error) != 0 ||
        ptc_bitmap_get_used_count(bm) != 0)
        fail("ptc_bitmap_clear failed");
    if (ptc_bitmap_test(bm, 100, &error) != PTC_ERR_INVALID_ARG ||
        error.code != PTC_ERR_INVALID_ARG)
        fail("out-of-range bitmap test was not rejected");
    if (ptc_bitmap_set(bm, 100, &error) != PTC_ERR_INVALID_ARG)
        fail("out-of-range bitmap set was not rejected");
    ptc_bitmap_free(bm);

    full = ptc_bitmap_new(100, 1, &error);
    if (full == NULL || ptc_bitmap_get_used_count(full) != 100 ||
        ptc_bitmap_test(full, 99, &error) != 1)
        fail("initially-set bitmap is wrong");
    ptc_bitmap_free(full);
}

static void
test_plain_reader(const char *source, const char *fs_image)
{
    PtcError error;
    PtcReader *reader;
    PtcImage *image;
    const PtcBitmap *bitmap;
    unsigned char buf[1200];
    unsigned char *whole;
    size_t got;
    uint64_t base = 0;

    reader = ptc_reader_new(fs_image, &error);
    if (reader == NULL) {
        fail("ptc_reader_new(0002) failed: %s", error.message);
        return;
    }
    if (ptc_reader_get_block_size(reader) != 512 ||
        ptc_reader_get_total_blocks(reader) != 8192 ||
        ptc_reader_get_used_blocks(reader) != 8192 ||
        ptc_reader_get_device_size(reader) != 4 * 1024 * 1024)
        fail("plain reader metadata is wrong (bs=%u total=%llu used=%llu "
             "size=%llu)", ptc_reader_get_block_size(reader),
             (unsigned long long)ptc_reader_get_total_blocks(reader),
             (unsigned long long)ptc_reader_get_used_blocks(reader),
             (unsigned long long)ptc_reader_get_device_size(reader));
    if (ptc_reader_get_filesystem(reader) == NULL ||
        strcmp(ptc_reader_get_filesystem(reader), "raw") != 0)
        fail("plain reader filesystem is wrong");
    bitmap = ptc_reader_get_bitmap(reader);
    if (bitmap == NULL ||
        ptc_bitmap_get_block_count(bitmap) != 8192 ||
        ptc_bitmap_get_used_count(bitmap) != 8192 ||
        ptc_bitmap_test(bitmap, 0, &error) != 1)
        fail("plain reader bitmap is wrong");

    /* Whole-image read must match the source byte for byte. */
    whole = malloc(4 * 1024 * 1024);
    if (whole == NULL) {
        fail("out of memory");
    } else if (ptc_reader_read_blocks(reader, 0, 8192, whole, &error) != PTC_OK) {
        fail("whole plain read failed: %s", error.message);
    } else if (compare_with_source(source, base, whole, 4 * 1024 * 1024) != 0) {
        fail("whole plain read differs from source");
    }
    free(whole);

    /* Blocks around the first checksum strip boundary. */
    if (ptc_reader_read_blocks(reader, 2047, 2, buf, &error) != PTC_OK) {
        fail("plain read at checksum boundary failed: %s", error.message);
    } else if (compare_with_source(source, (uint64_t)2047 * 512, buf,
                                   2 * 512) != 0) {
        fail("plain read at checksum boundary differs");
    }

    /* Blocks around the chunked bitmap prefix boundary. */
    if (ptc_reader_read_blocks(reader, 4095, 2, buf, &error) != PTC_OK) {
        fail("plain read at prefix chunk boundary failed: %s", error.message);
    } else if (compare_with_source(source, (uint64_t)4095 * 512, buf,
                                   2 * 512) != 0) {
        fail("plain read at prefix chunk boundary differs");
    }

    /* Unaligned byte read crossing the prefix chunk boundary. */
    got = 0;
    if (ptc_reader_read(reader, (uint64_t)4095 * 512 + 100, buf,
                        sizeof(buf), &got, &error) != PTC_OK ||
        got != sizeof(buf)) {
        fail("prefix boundary byte read failed (%zu bytes): %s", got,
             error.message);
    } else if (compare_with_source(source,
                                   (uint64_t)4095 * 512 + 100, buf,
                                   sizeof(buf)) != 0) {
        fail("prefix boundary byte read differs from source");
    }

    /* Byte read crossing a block boundary and a stored checksum gap. */
    got = 0;
    if (ptc_reader_read(reader, (uint64_t)2047 * 512 + 100, buf,
                        sizeof(buf), &got, &error) != PTC_OK ||
        got != sizeof(buf)) {
        fail("plain byte read failed (%zu bytes): %s", got, error.message);
    } else if (compare_with_source(source,
                                   (uint64_t)2047 * 512 + 100, buf,
                                   sizeof(buf)) != 0) {
        fail("plain byte read differs from source");
    }

    got = 1;
    if (ptc_reader_read(reader, 4 * 1024 * 1024 + 10, buf, 10, &got,
                        &error) != PTC_OK || got != 0)
        fail("read past device size was not clamped to 0");

    if (ptc_reader_read_blocks(reader, 8192, 1, buf, &error) !=
            PTC_ERR_INVALID_ARG ||
        error.code != PTC_ERR_INVALID_ARG)
        fail("out-of-range block read was not rejected");
    if (ptc_reader_read_blocks(reader, 8191, 2, buf, &error) !=
            PTC_ERR_INVALID_ARG)
        fail("overflowing block range was not rejected");

    ptc_reader_free(reader);

    image = ptc_image_new_from_file(fs_image, &error);
    if (image == NULL) {
        fail("ptc_image_new_from_file failed: %s", error.message);
        return;
    }
    if (ptc_image_get_path(image) == NULL ||
        strcmp(ptc_image_get_path(image), fs_image) != 0)
        fail("ptc_image_get_path returned the wrong path");
    reader = ptc_reader_new_from_image(image, &error);
    if (reader == NULL)
        fail("ptc_reader_new_from_image failed: %s", error.message);
    ptc_reader_free(reader);
    ptc_image_free(image);
}

static void
test_0001_reader(const char *dir)
{
    char path[PATH_MAX];
    PtcError error;
    PtcReader *reader;
    PtcBitmap *bitmap;
    unsigned char b1[512], b3[512], buf[1024];
    unsigned char *actual;

    make_pattern(b1, sizeof(b1), 11);
    make_pattern(b3, sizeof(b3), 23);
    if (path_join(path, sizeof(path), dir, "legacy.0001") != 0 ||
        make_0001_image(path, b1, b3) != 0) {
        fail("could not create format 0001 fixture");
        return;
    }
    reader = ptc_reader_new(path, &error);
    if (reader == NULL) {
        fail("ptc_reader_new(0001) failed: %s", error.message);
        return;
    }
    if (ptc_reader_get_block_size(reader) != 512 ||
        ptc_reader_get_total_blocks(reader) != 4 ||
        ptc_reader_get_used_blocks(reader) != 2 ||
        ptc_reader_get_device_size(reader) != 2048)
        fail("format 0001 reader metadata is wrong");
    bitmap = (PtcBitmap *)ptc_reader_get_bitmap(reader);
    if (ptc_bitmap_get_block_count(bitmap) != 4 ||
        ptc_bitmap_get_used_count(bitmap) != 2 ||
        ptc_bitmap_test(bitmap, 0, &error) != 0 ||
        ptc_bitmap_test(bitmap, 1, &error) != 1 ||
        ptc_bitmap_test(bitmap, 2, &error) != 0 ||
        ptc_bitmap_test(bitmap, 3, &error) != 1)
        fail("format 0001 bitmap is wrong");

    actual = malloc(2048);
    if (actual == NULL) {
        fail("out of memory");
    } else {
        memset(actual, 0xAA, 2048);
        if (ptc_reader_read_blocks(reader, 0, 4, actual, &error) != PTC_OK) {
            fail("format 0001 read failed: %s", error.message);
        } else {
            memset(buf, 0, 512);
            if (memcmp(actual, buf, 512) != 0 ||
                memcmp(actual + 512, b1, 512) != 0 ||
                memcmp(actual + 1024, buf, 512) != 0 ||
                memcmp(actual + 1536, b3, 512) != 0)
                fail("format 0001 read data is wrong");
        }
        free(actual);
    }
    ptc_reader_free(reader);
}

int
main(void)
{
    char dir[] = "ptc-reader-test-XXXXXX";
    char source[PATH_MAX], fs_image[PATH_MAX];
    PtcError error;
    int status;

    if (mkdtemp(dir) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    if (path_join(source, sizeof(source), dir, "source.raw") != 0 ||
        path_join(fs_image, sizeof(fs_image), dir, "fs.ptc") != 0) {
        remove_directory(dir);
        return 1;
    }
    if (make_source(source, 4 * 1024 * 1024) != 0) {
        perror("make_source");
        remove_directory(dir);
        return 1;
    }

    status = run_client(PTC_MODE_CLONE, "raw", source, fs_image, &error);
    if (status != PTC_OK) {
        fail("fixture fs clone failed: %s", error.message);
        goto done;
    }

    test_bitmap_api();
    test_plain_reader(source, fs_image);
    test_0001_reader(dir);

done:
    remove_directory(dir);
    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("ptc-reader-test: all checks passed\n");
    return 0;
}
