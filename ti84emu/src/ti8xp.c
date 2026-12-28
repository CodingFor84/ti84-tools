#include "ti8xp.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define TI84_MAX_VAR_FILE_SIZE (4u * 1024u * 1024u) /* 4 MiB hard cap */
#define TI83F_HEADER_SIZE      55u
#define TI83F_MIN_FILE_SIZE    74u
#define TIFL_MIN_FILE_SIZE     78u

static int has_ext_ci(const char *path, const char *ext)
{
    size_t lp = strlen(path);
    size_t le = strlen(ext);
    if (lp < le) {
        return 0;
    }
    return strcasecmp(path + lp - le, ext) == 0;
}

static word read_le16(const byte *p)
{
    return (word)((word)p[0] | ((word)p[1] << 8));
}

static dword read_le32(const byte *p)
{
    return (dword)p[0]
         | ((dword)p[1] << 8)
         | ((dword)p[2] << 16)
         | ((dword)p[3] << 24);
}

static void write_mem_raw(TilemCalc *calc, dword laddr, const byte *data, size_t len)
{
    dword total_mem = calc->hw.romsize + calc->hw.ramsize;
    size_t i;
    for (i = 0; i < len; i++) {
        dword paddr = calc->hw.mem_ltop(calc, (laddr + (dword)i) & 0xFFFFu);
        if (paddr < total_mem) {
            calc->mem[paddr] = data[i];
        }
    }
}

static int queue_graylink_bytes(TilemCalc *calc, const byte *data, size_t len)
{
    size_t i;
    calc->linkport.linkemu = TILEM_LINK_EMULATOR_GRAY;
    for (i = 0; i < len; i++) {
        if (!tilem_linkport_graylink_ready(calc)) {
            int remaining = 0;
            tilem_z80_run(calc, 50000, &remaining);
        }
        if (tilem_linkport_graylink_send_byte(calc, data[i]) != 0) {
            return -1;
        }
    }
    return 0;
}

static void copy_fixed_name(char *dst, size_t cap, const byte *src, size_t src_len)
{
    size_t i, n = 0;
    if (!dst || cap == 0) {
        return;
    }
    for (i = 0; i < src_len && n + 1 < cap; i++) {
        byte ch = src[i];
        if (ch == 0) {
            break;
        }
        dst[n++] = (ch >= 0x20 && ch <= 0x7E) ? (char)ch : '?';
    }
    dst[n] = '\0';
}

/* Open a path safely with O_NONBLOCK (prevents FIFO hangs), verify via fstat()
 * that it is a regular file within TI84_MAX_VAR_FILE_SIZE, and read it into memory. */
static int read_regular_file(const char *path, byte **out_buf, size_t *out_size,
                             char *err, size_t err_cap)
{
    int fd;
    struct stat st;
    size_t fsize;
    byte *buf;
    size_t total_read = 0;

    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        snprintf(err, err_cap, "cannot open '%s': %s", path, strerror(errno));
        return -1;
    }
    if (fstat(fd, &st) != 0) {
        snprintf(err, err_cap, "cannot stat '%s': %s", path, strerror(errno));
        close(fd);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        snprintf(err, err_cap, "'%s' is not a regular file", path);
        close(fd);
        return -1;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > TI84_MAX_VAR_FILE_SIZE) {
        snprintf(err, err_cap, "'%s' exceeds maximum supported file size (%u bytes)",
                 path, (unsigned)TI84_MAX_VAR_FILE_SIZE);
        close(fd);
        return -1;
    }
    fsize = (size_t)st.st_size;
    buf = (byte *)malloc(fsize > 0 ? fsize : 1);
    if (!buf) {
        snprintf(err, err_cap, "out of memory reading '%s'", path);
        close(fd);
        return -1;
    }
    while (total_read < fsize) {
        ssize_t n = read(fd, buf + total_read, fsize - total_read);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            snprintf(err, err_cap, "read error on '%s': %s", path, strerror(errno));
            free(buf);
            close(fd);
            return -1;
        }
        if (n == 0) {
            break;
        }
        total_read += (size_t)n;
    }
    close(fd);

    if (total_read != fsize) {
        snprintf(err, err_cap, "short read on '%s'", path);
        free(buf);
        return -1;
    }

    *out_buf = buf;
    *out_size = fsize;
    return 0;
}

static int parse_ti83f_8xp(const byte *buf, size_t fsize, Ti84LoadResult *result,
                           const byte **out_payload, size_t *out_payload_len)
{
    static const byte kMagic[11] = {
        '*', '*', 'T', 'I', '8', '3', 'F', '*', 0x1A, 0x0A, 0x00
    };
    dword data_sec_len;
    dword checksum_expected;
    dword checksum_actual = 0;
    word flag;
    size_t entry_hdr_len;
    size_t var_data_off;
    size_t var_data_len;
    size_t payload_len;
    size_t i;

    if (fsize < TI83F_MIN_FILE_SIZE) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: file too short (%zu bytes, minimum %u)",
                 fsize, (unsigned)TI83F_MIN_FILE_SIZE);
        return -1;
    }
    if (memcmp(buf, kMagic, sizeof(kMagic)) != 0) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: missing **TI83F* signature");
        return -1;
    }

    /* Data section sits between offset 55 and the trailing 2-byte checksum. */
    data_sec_len = read_le16(buf + 53);
    if (data_sec_len != fsize - 57u) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: data section length mismatch (header=%u, actual=%zu)",
                 (unsigned)data_sec_len, fsize - 57u);
        return -1;
    }

    checksum_expected = read_le16(buf + fsize - 2u);
    for (i = TI83F_HEADER_SIZE; i < fsize - 2u; i++) {
        checksum_actual = (checksum_actual + buf[i]) & 0xFFFFu;
    }
    if (checksum_actual != checksum_expected) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: checksum mismatch (header=0x%04X, actual=0x%04X)",
                 (unsigned)checksum_expected, (unsigned)checksum_actual);
        return -1;
    }

    /* Entry starts at offset 55:
     *   +0..1: flag (0x000D for TI-83+/84+, 0x000B for older TI-83)
     *   +2..3: var_data_len (LE)
     *   +4:    type byte
     *   +5..12: 8-byte variable name
     *   0x0D adds version (1) + archived (1) before the 2-byte var_data_len copy.
     */
    flag = read_le16(buf + TI83F_HEADER_SIZE);
    if (flag != 0x000Du && flag != 0x000Bu) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: unexpected entry header flag 0x%04X", (unsigned)flag);
        return -1;
    }
    entry_hdr_len = (flag == 0x000Du) ? 13u : 11u;
    var_data_off = TI83F_HEADER_SIZE + 4u + entry_hdr_len;
    if (var_data_off > fsize - 2u) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: truncated variable entry header");
        return -1;
    }

    var_data_len = read_le16(buf + TI83F_HEADER_SIZE + 2u);
    if (var_data_len < 2u || var_data_len > (fsize - 2u) - var_data_off) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: variable data length out of bounds (%zu bytes)", var_data_len);
        return -1;
    }

    copy_fixed_name(result->var_name, sizeof(result->var_name),
                    buf + TI83F_HEADER_SIZE + 5u, 8u);

    payload_len = read_le16(buf + var_data_off);
    if (payload_len == 0 || payload_len > var_data_len - 2u) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xp: payload length out of bounds (%zu bytes)", payload_len);
        return -1;
    }

    *out_payload = buf + var_data_off + 2u;
    *out_payload_len = payload_len;
    return 0;
}

static int parse_tifl_8xk(const byte *buf, size_t fsize, Ti84LoadResult *result,
                          const byte **out_data, size_t *out_data_len)
{
    static const byte kMagic[8] = { '*', '*', 'T', 'I', 'F', 'L', '*', '*' };
    dword data_len;

    if (fsize < TIFL_MIN_FILE_SIZE) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xk: file too short (%zu bytes, minimum %u)",
                 fsize, (unsigned)TIFL_MIN_FILE_SIZE);
        return -1;
    }
    if (memcmp(buf, kMagic, sizeof(kMagic)) != 0) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xk: missing **TIFL** signature");
        return -1;
    }

    copy_fixed_name(result->var_name, sizeof(result->var_name), buf + 17u, 8u);
    data_len = read_le32(buf + 74u);
    if ((size_t)data_len > fsize - TIFL_MIN_FILE_SIZE) {
        snprintf(result->error, sizeof(result->error),
                 "invalid .8xk: data length out of bounds (%u > %zu)",
                 (unsigned)data_len, fsize - TIFL_MIN_FILE_SIZE);
        return -1;
    }

    *out_data = buf + TIFL_MIN_FILE_SIZE;
    *out_data_len = (size_t)data_len;
    return 0;
}

int ti84_load_file(TilemCalc *calc, const char *path, Ti84LoadMode mode, Ti84LoadResult *result)
{
    byte *buf = NULL;
    size_t fsize = 0;

    memset(result, 0, sizeof(*result));
    result->mode = (int)mode;

    if (!path || !path[0]) {
        snprintf(result->error, sizeof(result->error), "empty file path");
        return -1;
    }

    if (read_regular_file(path, &buf, &fsize, result->error, sizeof(result->error)) != 0) {
        return -1;
    }

    if (has_ext_ci(path, ".8xk")) {
        const byte *data = NULL;
        size_t data_len = 0;
        strncpy(result->format, "8xk", sizeof(result->format) - 1);
        if (parse_tifl_8xk(buf, fsize, result, &data, &data_len) != 0) {
            free(buf);
            return -1;
        }
        result->raw_size = data_len;
        result->payload_size = data_len;
        if (mode == TI84_LOAD_MODE_LINK && data_len > 0) {
            if (queue_graylink_bytes(calc, data, data_len) != 0) {
                snprintf(result->error, sizeof(result->error), "GrayLink send failed for .8xk");
                free(buf);
                return -1;
            }
        }
        free(buf);
        result->ok = 1;
        return 0;
    }

    /* .8xp (TI-83F variable file) */
    {
        const byte *payload = NULL;
        size_t payload_len = 0;
        size_t offset = 0;

        strncpy(result->format, "8xp", sizeof(result->format) - 1);
        if (parse_ti83f_8xp(buf, fsize, result, &payload, &payload_len) != 0) {
            free(buf);
            return -1;
        }

        result->raw_size = payload_len;
        /* Detect TI-83+/84+ AsmPrgm header token (0xBB 0x6D) */
        if (payload_len >= 2u && payload[0] == 0xBBu && payload[1] == 0x6Du) {
            result->is_asm = 1;
            offset = 2u;
        }

        result->payload_size = payload_len - offset;
        result->load_addr = TI84_USER_MEM_ADDR;

        if (mode == TI84_LOAD_MODE_RAM) {
            write_mem_raw(calc, result->load_addr, payload + offset, result->payload_size);
        } else {
            if (queue_graylink_bytes(calc, payload + offset, result->payload_size) != 0) {
                snprintf(result->error, sizeof(result->error), "GrayLink send failed for .8xp");
                free(buf);
                return -1;
            }
        }

        free(buf);
        result->ok = 1;
        return 0;
    }
}
