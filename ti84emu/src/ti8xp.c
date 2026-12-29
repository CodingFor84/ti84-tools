#include "ti8xp.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>
#else
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#endif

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

#define LINK_PC_MID      0x23u
#define LINK_CALC_MID_83 0x83u
#define LINK_CALC_MID_8P 0x73u

#define LINK_CMD_CTS     0x09u
#define LINK_CMD_DATA    0x15u
#define LINK_CMD_EXIT    0x36u
#define LINK_CMD_ACK     0x56u
#define LINK_CMD_ERR     0x5Au
#define LINK_CMD_EOT     0x92u
#define LINK_CMD_RTS     0xC9u

#define LINK_STEP_US     5000      /* 5 ms emulated slice per poll */
#define LINK_TIMEOUT_US  5000000   /* 5 s emulated per-byte timeout */
#define LINK_RX_BUF_MAX  64u

typedef struct {
    byte var_type;
    byte name[8];
    byte version;
    byte archived;
    const byte *var_data;
    size_t var_data_len;
    const byte *payload;
    size_t payload_len;
} Ti83fEntry;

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

static int link_send_byte(TilemCalc *calc, byte b, char *err, size_t err_cap)
{
    int elapsed_us = 0;
    int remaining = 0;
    dword stop = 0;

    while (!tilem_linkport_graylink_ready(calc)) {
        if (elapsed_us >= LINK_TIMEOUT_US) {
            snprintf(err, err_cap, "Silent Link timeout waiting for port ready before sending 0x%02X", b);
            return -1;
        }
        stop = tilem_z80_run_time(calc, LINK_STEP_US, &remaining);
        if (stop & TILEM_STOP_LINK_ERROR) {
            snprintf(err, err_cap, "Silent Link hardware error waiting to send 0x%02X", b);
            return -1;
        }
        elapsed_us += (remaining >= 0 && remaining < LINK_STEP_US) ? (LINK_STEP_US - remaining) : 1;
    }

    if (tilem_linkport_graylink_send_byte(calc, b) != 0) {
        snprintf(err, err_cap, "Silent Link failed to queue byte 0x%02X", b);
        return -1;
    }

    elapsed_us = 0;
    for (;;) {
        if (tilem_linkport_graylink_ready(calc)) {
            return 0;
        }
        if (elapsed_us >= LINK_TIMEOUT_US) {
            snprintf(err, err_cap, "Silent Link timeout sending byte 0x%02X", b);
            return -1;
        }
        stop = tilem_z80_run_time(calc, LINK_STEP_US, &remaining);
        if (stop & TILEM_STOP_LINK_ERROR) {
            snprintf(err, err_cap, "Silent Link hardware error sending byte 0x%02X", b);
            return -1;
        }
        if (stop & TILEM_STOP_LINK_WRITE_BYTE) {
            return 0;
        }
        elapsed_us += (remaining >= 0 && remaining < LINK_STEP_US) ? (LINK_STEP_US - remaining) : 1;
    }
}

static int link_recv_byte(TilemCalc *calc, byte *out, char *err, size_t err_cap)
{
    int elapsed_us = 0;
    int remaining = 0;
    int v;
    dword stop = 0;

    v = tilem_linkport_graylink_get_byte(calc);
    if (v >= 0) {
        *out = (byte)v;
        return 0;
    }

    for (;;) {
        if (elapsed_us >= LINK_TIMEOUT_US) {
            snprintf(err, err_cap, "Silent Link timeout waiting for byte from calculator");
            return -1;
        }
        stop = tilem_z80_run_time(calc, LINK_STEP_US, &remaining);
        if (stop & TILEM_STOP_LINK_ERROR) {
            snprintf(err, err_cap, "Silent Link hardware error receiving byte from calculator");
            return -1;
        }
        v = tilem_linkport_graylink_get_byte(calc);
        if (v >= 0) {
            *out = (byte)v;
            return 0;
        }
        elapsed_us += (remaining >= 0 && remaining < LINK_STEP_US) ? (LINK_STEP_US - remaining) : 1;
    }
}

static int link_send_bytes(TilemCalc *calc, const byte *data, size_t len,
                           char *err, size_t err_cap)
{
    size_t i;
    for (i = 0; i < len; i++) {
        if (link_send_byte(calc, data[i], err, err_cap) != 0) {
            return -1;
        }
    }
    return 0;
}

static int link_send_packet(TilemCalc *calc, byte cmd, const byte *data, size_t data_len,
                            char *err, size_t err_cap)
{
    byte hdr[4];
    hdr[0] = (byte)LINK_PC_MID;
    hdr[1] = cmd;
    hdr[2] = (byte)(data_len & 0xFFu);
    hdr[3] = (byte)((data_len >> 8) & 0xFFu);

    if (link_send_bytes(calc, hdr, sizeof(hdr), err, err_cap) != 0) {
        return -1;
    }

    if (data_len > 0) {
        dword sum = 0;
        size_t i;
        byte csum[2];
        if (link_send_bytes(calc, data, data_len, err, err_cap) != 0) {
            return -1;
        }
        for (i = 0; i < data_len; i++) {
            sum = (sum + data[i]) & 0xFFFFu;
        }
        csum[0] = (byte)(sum & 0xFFu);
        csum[1] = (byte)((sum >> 8) & 0xFFu);
        if (link_send_bytes(calc, csum, sizeof(csum), err, err_cap) != 0) {
            return -1;
        }
    }
    return 0;
}

static int link_recv_packet(TilemCalc *calc, byte *out_cmd, byte *data_buf,
                            size_t data_cap, size_t *out_len,
                            char *err, size_t err_cap)
{
    byte hdr[4];
    size_t i;
    word payload_len;

    for (i = 0; i < sizeof(hdr); i++) {
        if (link_recv_byte(calc, &hdr[i], err, err_cap) != 0) {
            return -1;
        }
    }

    if (hdr[0] != LINK_CALC_MID_8P && hdr[0] != LINK_CALC_MID_83) {
        snprintf(err, err_cap,
                 "Silent Link unexpected machine ID 0x%02X (expected 0x73 or 0x83)", hdr[0]);
        return -1;
    }

    *out_cmd = hdr[1];
    payload_len = read_le16(hdr + 2);
    if (out_len) {
        *out_len = payload_len;
    }

    /* TI-83+/84+ Silent-Link control packets (ACK 0x56, CTS 0x09, ERR 0x5A)
     * have NO trailing payload or checksum bytes; bytes 2..3 may carry an
     * echoed length (e.g., 0x000D on CTS). */
    if (hdr[1] == LINK_CMD_ACK || hdr[1] == LINK_CMD_CTS || hdr[1] == LINK_CMD_ERR) {
        if (out_len) {
            *out_len = 0;
        }
        return 0;
    }

    if (payload_len > 0) {
        dword sum_actual = 0;
        byte csum[2];
        word sum_expected;

        for (i = 0; i < payload_len; i++) {
            byte b = 0;
            if (link_recv_byte(calc, &b, err, err_cap) != 0) {
                return -1;
            }
            sum_actual = (sum_actual + b) & 0xFFFFu;
            if (data_buf && i < data_cap) {
                data_buf[i] = b;
            }
        }
        if (link_recv_byte(calc, &csum[0], err, err_cap) != 0 ||
            link_recv_byte(calc, &csum[1], err, err_cap) != 0) {
            return -1;
        }
        sum_expected = read_le16(csum);
        if (sum_actual != sum_expected) {
            snprintf(err, err_cap,
                     "Silent Link packet checksum mismatch (expected=0x%04X, actual=0x%04X)",
                     (unsigned)sum_expected, (unsigned)sum_actual);
            return -1;
        }
    }
    return 0;
}

static int link_expect_ack(TilemCalc *calc, const char *stage, char *err, size_t err_cap)
{
    byte cmd = 0;
    byte extra[LINK_RX_BUF_MAX];
    size_t extra_len = 0;

    if (link_recv_packet(calc, &cmd, extra, sizeof(extra), &extra_len, err, err_cap) != 0) {
        return -1;
    }
    if (cmd == LINK_CMD_ACK) {
        return 0;
    }
    if (cmd == LINK_CMD_ERR) {
        snprintf(err, err_cap, "Silent Link %s rejected: CHECKSUM ERROR (0x5A)", stage);
        return -1;
    }
    if (cmd == LINK_CMD_EXIT) {
        (void)link_send_packet(calc, LINK_CMD_ACK, NULL, 0, err, err_cap);
        if (extra_len >= 1) {
            snprintf(err, err_cap,
                     "Silent Link %s rejected: SKIP/OUT OF MEMORY (0x36, reason=0x%02X)",
                     stage, extra[0]);
        } else {
            snprintf(err, err_cap, "Silent Link %s rejected: SKIP/OUT OF MEMORY (0x36)", stage);
        }
        return -1;
    }
    snprintf(err, err_cap,
             "Silent Link %s expected ACK (0x56), got 0x%02X", stage, cmd);
    return -1;
}

static int link_send_8xp(TilemCalc *calc, const Ti83fEntry *entry,
                         char *err, size_t err_cap)
{
    byte rts_payload[13];
    byte cmd = 0;
    byte extra[LINK_RX_BUF_MAX];
    size_t extra_len = 0;

    calc->linkport.linkemu = TILEM_LINK_EMULATOR_GRAY;
    tilem_linkport_graylink_reset(calc);

    /* TI-83+/84+ Silent-Link RTS (Request To Send) 13-byte payload:
     *   +0..1 : variable data length (LE, includes 2-byte program size prefix)
     *   +2    : variable type (0x05 = PRGM, 0x06 = PROT PRGM)
     *   +3..10: 8-byte name padded with 0x00
     *   +11   : version (0x00)
     *   +12   : archived flag (0x00 = RAM)
     */
    rts_payload[0] = (byte)(entry->var_data_len & 0xFFu);
    rts_payload[1] = (byte)((entry->var_data_len >> 8) & 0xFFu);
    rts_payload[2] = entry->var_type;
    memcpy(rts_payload + 3, entry->name, 8u);
    rts_payload[11] = entry->version;
    rts_payload[12] = entry->archived;

    if (link_send_packet(calc, LINK_CMD_RTS, rts_payload, sizeof(rts_payload), err, err_cap) != 0) {
        return -1;
    }
    if (link_expect_ack(calc, "after RTS", err, err_cap) != 0) {
        return -1;
    }

    if (link_recv_packet(calc, &cmd, extra, sizeof(extra), &extra_len, err, err_cap) != 0) {
        return -1;
    }
    if (cmd == LINK_CMD_EXIT) {
        char dummy[160];
        (void)link_send_packet(calc, LINK_CMD_ACK, NULL, 0, dummy, sizeof(dummy));
        if (extra_len >= 1) {
            snprintf(err, err_cap,
                     "Silent Link calculator returned SKIP/OUT OF MEMORY (0x36, reason=0x%02X)",
                     extra[0]);
        } else {
            snprintf(err, err_cap,
                     "Silent Link calculator returned SKIP/OUT OF MEMORY (0x36)");
        }
        return -1;
    }
    if (cmd == LINK_CMD_ERR) {
        snprintf(err, err_cap, "Silent Link calculator returned CHECKSUM ERROR (0x5A) for RTS");
        return -1;
    }
    if (cmd != LINK_CMD_CTS) {
        snprintf(err, err_cap,
                 "Silent Link expected CTS (0x09), got 0x%02X", cmd);
        return -1;
    }

    if (link_send_packet(calc, LINK_CMD_ACK, NULL, 0, err, err_cap) != 0) {
        return -1;
    }
    if (link_send_packet(calc, LINK_CMD_DATA, entry->var_data, entry->var_data_len, err, err_cap) != 0) {
        return -1;
    }
    if (link_expect_ack(calc, "after DATA", err, err_cap) != 0) {
        return -1;
    }
    if (link_send_packet(calc, LINK_CMD_EOT, NULL, 0, err, err_cap) != 0) {
        return -1;
    }
    /* Note: TI-84+ OS 2.55MP exits its Silent-Link receive loop immediately
     * upon receiving EOT (0x92) without sending a trailing ACK (0x56). */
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

/* Read a regular file safely into memory, enforcing TI84_MAX_VAR_FILE_SIZE.
 * On POSIX, O_NONBLOCK prevents hanging on FIFOs before fstat() checks S_ISREG().
 * On Windows, _stat checks _S_IFREG before opening in binary mode. */
static int read_regular_file(const char *path, byte **out_buf, size_t *out_size,
                             char *err, size_t err_cap)
{
#ifdef _WIN32
    struct _stat st;
    FILE *fp;
    size_t fsize;
    byte *buf;
    size_t total_read = 0;

    if (_stat(path, &st) != 0) {
        snprintf(err, err_cap, "cannot stat '%s': %s", path, strerror(errno));
        return -1;
    }
    if ((st.st_mode & _S_IFREG) == 0) {
        snprintf(err, err_cap, "'%s' is not a regular file", path);
        return -1;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > TI84_MAX_VAR_FILE_SIZE) {
        snprintf(err, err_cap, "'%s' exceeds maximum supported file size (%u bytes)",
                 path, (unsigned)TI84_MAX_VAR_FILE_SIZE);
        return -1;
    }
    fsize = (size_t)st.st_size;
    fp = fopen(path, "rb");
    if (!fp) {
        snprintf(err, err_cap, "cannot open '%s': %s", path, strerror(errno));
        return -1;
    }
    buf = (byte *)malloc(fsize > 0 ? fsize : 1);
    if (!buf) {
        snprintf(err, err_cap, "out of memory reading '%s'", path);
        fclose(fp);
        return -1;
    }
    while (total_read < fsize) {
        size_t n = fread(buf + total_read, 1, fsize - total_read, fp);
        if (n == 0) {
            if (ferror(fp)) {
                snprintf(err, err_cap, "read error on '%s': %s", path, strerror(errno));
                free(buf);
                fclose(fp);
                return -1;
            }
            break;
        }
        total_read += n;
    }
    fclose(fp);

    if (total_read != fsize) {
        snprintf(err, err_cap, "short read on '%s'", path);
        free(buf);
        return -1;
    }

    *out_buf = buf;
    *out_size = fsize;
    return 0;
#else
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
#endif
}

static int parse_ti83f_8xp(const byte *buf, size_t fsize, Ti84LoadResult *result,
                           Ti83fEntry *out_entry)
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

    memset(out_entry, 0, sizeof(*out_entry));
    out_entry->var_type = buf[TI83F_HEADER_SIZE + 4u];
    memcpy(out_entry->name, buf + TI83F_HEADER_SIZE + 5u, 8u);
    if (flag == 0x000Du) {
        out_entry->version = buf[TI83F_HEADER_SIZE + 13u];
        out_entry->archived = buf[TI83F_HEADER_SIZE + 14u];
    }
    out_entry->var_data = buf + var_data_off;
    out_entry->var_data_len = var_data_len;
    out_entry->payload = buf + var_data_off + 2u;
    out_entry->payload_len = payload_len;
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
        Ti83fEntry entry;
        size_t offset = 0;

        strncpy(result->format, "8xp", sizeof(result->format) - 1);
        if (parse_ti83f_8xp(buf, fsize, result, &entry) != 0) {
            free(buf);
            return -1;
        }

        result->raw_size = entry.payload_len;
        /* Detect TI-83+/84+ AsmPrgm header token (0xBB 0x6D) */
        if (entry.payload_len >= 2u && entry.payload[0] == 0xBBu && entry.payload[1] == 0x6Du) {
            result->is_asm = 1;
            offset = 2u;
        }

        result->payload_size = entry.payload_len - offset;
        result->load_addr = TI84_USER_MEM_ADDR;

        if (mode == TI84_LOAD_MODE_RAM) {
            write_mem_raw(calc, result->load_addr, entry.payload + offset, result->payload_size);
        } else {
            if (link_send_8xp(calc, &entry, result->error, sizeof(result->error)) != 0) {
                free(buf);
                return -1;
            }
        }

        free(buf);
        result->ok = 1;
        return 0;
    }
}
