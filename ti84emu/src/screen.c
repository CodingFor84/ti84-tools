#include "screen.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb_image_write.h"

static char ti84_char_to_ascii(byte c)
{
    if (c == 0x00 || c == ' ') {
        return ' ';
    }
    if (c >= 0x20 && c <= 0x7E) {
        return (char)c;
    }
    /* Common TI-83+/84+ large-font glyphs */
    switch (c) {
        case 0x10: return '-';  /* unary minus */
        case 0x1A: return '-';  /* negative sign */
        case 0x05: return '>';  /* right triangle / arrow */
        case 0x18: return '^';  /* exponent */
        case 0xC1: return '*';  /* multiplication dot */
        case 0x82: return '/';  /* division */
        default:   return '.';
    }
}

void ti84_read_text_shadow(TilemCalc *calc, char rows[TI84_TEXT_ROWS][TI84_TEXT_COLS + 1])
{
    int r, c;
    dword total_mem = calc->hw.romsize + calc->hw.ramsize;

    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        for (c = 0; c < TI84_TEXT_COLS; c++) {
            dword laddr = TI84_TEXT_SHADOW_ADDR + (dword)(r * TI84_TEXT_COLS + c);
            dword paddr = calc->hw.mem_ltop(calc, laddr);
            byte val = (paddr < total_mem) ? calc->mem[paddr] : 0x00;
            rows[r][c] = ti84_char_to_ascii(val);
        }
        rows[r][TI84_TEXT_COLS] = '\0';
    }
}

int ti84_write_lcd_pbm(TilemCalc *calc, const char *path)
{
    TilemLCDBuffer *frm;
    FILE *fp;
    int y, x;
    int w, h, row_bytes;
    byte *rowbuf;

    frm = tilem_lcd_buffer_new();
    if (!frm) {
        return -1;
    }
    tilem_lcd_get_frame1(calc, frm);

    w = frm->width > 0 ? frm->width : calc->hw.lcdwidth;
    h = frm->height > 0 ? frm->height : calc->hw.lcdheight;
    row_bytes = (w + 7) / 8;

    fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "ti84emu: failed to open PBM output '%s': %s\n", path, strerror(errno));
        tilem_lcd_buffer_free(frm);
        return -1;
    }

    rowbuf = (byte *)calloc((size_t)row_bytes, 1);
    if (!rowbuf) {
        fclose(fp);
        tilem_lcd_buffer_free(frm);
        return -1;
    }

    fprintf(fp, "P4\n%d %d\n", w, h);
    for (y = 0; y < h; y++) {
        memset(rowbuf, 0, (size_t)row_bytes);
        if (frm->data) {
            for (x = 0; x < w; x++) {
                byte px = frm->data[y * frm->rowstride + x];
                if (px) {
                    rowbuf[x >> 3] |= (byte)(0x80u >> (x & 7));
                }
            }
        }
        if (fwrite(rowbuf, 1, (size_t)row_bytes, fp) != (size_t)row_bytes) {
            free(rowbuf);
            fclose(fp);
            tilem_lcd_buffer_free(frm);
            return -1;
        }
    }

    free(rowbuf);
    if (fclose(fp) != 0) {
        tilem_lcd_buffer_free(frm);
        return -1;
    }
    tilem_lcd_buffer_free(frm);
    return 0;
}

int ti84_write_lcd_png(TilemCalc *calc, const char *path)
{
    TilemLCDBuffer *frm;
    byte *pixels = NULL;
    int w, h, y, x;
    int rc = -1;

    frm = tilem_lcd_buffer_new();
    if (!frm) {
        return -1;
    }
    tilem_lcd_get_frame1(calc, frm);

    w = frm->width > 0 ? frm->width : calc->hw.lcdwidth;
    h = frm->height > 0 ? frm->height : calc->hw.lcdheight;
    if (w <= 0 || h <= 0) {
        goto cleanup;
    }

    pixels = (byte *)malloc((size_t)w * (size_t)h);
    if (!pixels) {
        goto cleanup;
    }

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            byte px = (frm->data) ? frm->data[y * frm->rowstride + x] : 0;
            /* Set pixels render black (0), clear pixels white (255) on light LCD background. */
            pixels[y * w + x] = px ? 0u : 255u;
        }
    }

    if (!stbi_write_png(path, w, h, 1, pixels, w)) {
        fprintf(stderr, "ti84emu: failed to write PNG output '%s'\n", path);
        goto cleanup;
    }
    rc = 0;

cleanup:
    free(pixels);
    tilem_lcd_buffer_free(frm);
    return rc;
}
