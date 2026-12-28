#include "ti8xp.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <tifiles.h>

static int has_ext_ci(const char *path, const char *ext)
{
    size_t lp = strlen(path);
    size_t le = strlen(ext);
    if (lp < le) {
        return 0;
    }
    return strcasecmp(path + lp - le, ext) == 0;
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
            /* Advance a small burst of cycles so link assist can consume the previous byte */
            int remaining = 0;
            tilem_z80_run(calc, 50000, &remaining);
        }
        if (tilem_linkport_graylink_send_byte(calc, data[i]) != 0) {
            return -1;
        }
    }
    return 0;
}

/* Fallback parser for raw **TI83F* .8xp files if libtifiles rejects a synthetic header. */
static int parse_raw_ti83f(const char *path, byte **out_data, size_t *out_len, char *var_name, size_t var_cap)
{
    FILE *fp = fopen(path, "rb");
    long fsize;
    byte *buf;
    size_t data_len;

    if (!fp) {
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0 || (fsize = ftell(fp)) < 74 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }
    buf = (byte *)malloc((size_t)fsize);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    if (fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        free(buf);
        fclose(fp);
        return -1;
    }
    fclose(fp);

    if (memcmp(buf, "**TI83F*", 8) != 0) {
        free(buf);
        return -1;
    }
    /* Entry starts at offset 55:
     *   +0..1: flag (0x0D/0x0B)
     *   +2..3: var_data_len (LE)
     *   +4:    type (0x05=PRGM, 0x06=PROTPRGM)
     *   +5..12: 8-byte name
     *   +13:   version
     *   +14:   archived flag
     *   +15..16: var_data_len copy (LE)
     *   +17..18: payload size word (LE)
     *   +19..: payload bytes
     */
    if (var_name && var_cap > 0) {
        size_t i;
        size_t n = 0;
        for (i = 0; i < 8 && n + 1 < var_cap; i++) {
            byte ch = buf[55 + 5 + i];
            if (ch == 0) {
                break;
            }
            var_name[n++] = (char)ch;
        }
        var_name[n] = '\0';
    }
    if ((size_t)fsize < 55 + 19) {
        free(buf);
        return -1;
    }
    data_len = (size_t)buf[55 + 17] | ((size_t)buf[55 + 18] << 8);
    if (55 + 19 + data_len > (size_t)fsize) {
        free(buf);
        return -1;
    }
    *out_data = (byte *)malloc(data_len);
    if (!*out_data) {
        free(buf);
        return -1;
    }
    memcpy(*out_data, buf + 55 + 19, data_len);
    *out_len = data_len;
    free(buf);
    return 0;
}

static int g_tifiles_initialized = 0;

void ti84_loader_init(void)
{
    if (!g_tifiles_initialized) {
        tifiles_library_init();
        g_tifiles_initialized = 1;
    }
}

void ti84_loader_exit(void)
{
    if (g_tifiles_initialized) {
        tifiles_library_exit();
        g_tifiles_initialized = 0;
    }
}

static void copy_var_name(char *dst, size_t cap, const char *src)
{
    size_t n;
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

int ti84_load_file(TilemCalc *calc, const char *path, Ti84LoadMode mode, Ti84LoadResult *result)
{
    FILE *probe;
    memset(result, 0, sizeof(*result));
    result->mode = (int)mode;

    if (!path || !path[0]) {
        snprintf(result->error, sizeof(result->error), "empty file path");
        return -1;
    }

    /* Check readability before calling libtifiles2 to avoid its double-free bug
     * on missing/unreadable files. */
    probe = fopen(path, "rb");
    if (!probe) {
        snprintf(result->error, sizeof(result->error), "cannot open '%s': %s", path, strerror(errno));
        return -1;
    }
    fclose(probe);

    ti84_loader_init();

    if (has_ext_ci(path, ".8xk")) {
        FlashContent *fc = tifiles_content_create_flash(CALC_TI84P);
        strncpy(result->format, "8xk", sizeof(result->format) - 1);
        if (!fc) {
            snprintf(result->error, sizeof(result->error), "failed to allocate FlashContent");
            return -1;
        }
        if (tifiles_file_read_flash(path, fc) != 0) {
            snprintf(result->error, sizeof(result->error), "libtifiles failed to read .8xk '%s'", path);
            tifiles_content_delete_flash(fc);
            return -1;
        }
        copy_var_name(result->var_name, sizeof(result->var_name), fc->name);
        result->raw_size = (size_t)fc->data_length;
        result->payload_size = (size_t)fc->data_length;
        if (mode == TI84_LOAD_MODE_LINK && fc->data_part && fc->data_length > 0) {
            if (queue_graylink_bytes(calc, fc->data_part, (size_t)fc->data_length) != 0) {
                snprintf(result->error, sizeof(result->error), "GrayLink send failed for .8xk");
                tifiles_content_delete_flash(fc);
                return -1;
            }
        }
        result->ok = 1;
        tifiles_content_delete_flash(fc);
        return 0;
    }

    /* .8xp (or TI-83F variable file) */
    strncpy(result->format, "8xp", sizeof(result->format) - 1);
    {
        FileContent *fc = tifiles_content_create_regular(CALC_TI84P);
        byte *payload = NULL;
        size_t payload_len = 0;
        size_t offset = 0;

        if (fc && tifiles_file_read_regular(path, fc) == 0 && fc->num_entries > 0 && fc->entries[0]) {
            VarEntry *ve = fc->entries[0];
            copy_var_name(result->var_name, sizeof(result->var_name), ve->name);
            if (ve->size > 2 && ve->data) {
                /* First 2 bytes of .8xp var data are the little-endian payload length */
                size_t declared = (size_t)ve->data[0] | ((size_t)ve->data[1] << 8);
                if (declared + 2 <= (size_t)ve->size) {
                    payload_len = declared;
                    payload = (byte *)malloc(payload_len);
                    if (payload) {
                        memcpy(payload, ve->data + 2, payload_len);
                    }
                } else {
                    payload_len = (size_t)ve->size;
                    payload = (byte *)malloc(payload_len);
                    if (payload) {
                        memcpy(payload, ve->data, payload_len);
                    }
                }
            }
            tifiles_content_delete_regular(fc);
        } else {
            if (fc) {
                tifiles_content_delete_regular(fc);
            }
            if (parse_raw_ti83f(path, &payload, &payload_len, result->var_name, sizeof(result->var_name)) != 0) {
                snprintf(result->error, sizeof(result->error),
                         "failed to parse .8xp '%s' via libtifiles or raw TI-83F parser", path);
                return -1;
            }
        }

        result->raw_size = payload_len;
        if (!payload || payload_len == 0) {
            free(payload);
            snprintf(result->error, sizeof(result->error), "empty .8xp payload in '%s'", path);
            return -1;
        }

        /* Detect TI-83+/84+ AsmPrgm header token (0xBB 0x6D) */
        if (payload_len >= 2 && payload[0] == 0xBB && payload[1] == 0x6D) {
            result->is_asm = 1;
            offset = 2;
        }

        result->payload_size = payload_len - offset;
        result->load_addr = TI84_USER_MEM_ADDR;

        if (mode == TI84_LOAD_MODE_RAM) {
            write_mem_raw(calc, result->load_addr, payload + offset, result->payload_size);
        } else {
            if (queue_graylink_bytes(calc, payload + offset, result->payload_size) != 0) {
                free(payload);
                snprintf(result->error, sizeof(result->error), "GrayLink send failed for .8xp");
                return -1;
            }
        }

        free(payload);
        result->ok = 1;
        return 0;
    }
}
