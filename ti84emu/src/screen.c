#include "screen.h"

#include <errno.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    FILE * volatile fp = NULL;
    png_structp png_ptr = NULL;
    png_infop info_ptr = NULL;
    png_bytep volatile row = NULL;
    int w, h, y, x;
    volatile int rc = -1;

    frm = tilem_lcd_buffer_new();
    if (!frm) {
        return -1;
    }
    tilem_lcd_get_frame1(calc, frm);

    w = frm->width > 0 ? frm->width : calc->hw.lcdwidth;
    h = frm->height > 0 ? frm->height : calc->hw.lcdheight;

    fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "ti84emu: failed to open PNG output '%s': %s\n", path, strerror(errno));
        goto cleanup;
    }

    png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) {
        goto cleanup;
    }
    info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        goto cleanup;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        goto cleanup;
    }

    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr, (png_uint_32)w, (png_uint_32)h,
                 8, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png_ptr, info_ptr);

    row = (png_bytep)malloc((size_t)w);
    if (!row) {
        goto cleanup;
    }

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            byte px = (frm->data) ? frm->data[y * frm->rowstride + x] : 0;
            row[x] = px ? 0u : 255u; /* black pixel on light LCD background */
        }
        png_write_row(png_ptr, row);
    }

    png_write_end(png_ptr, NULL);
    rc = 0;

cleanup:
    free(row);
    if (png_ptr) {
        png_destroy_write_struct(&png_ptr, info_ptr ? &info_ptr : NULL);
    }
    if (fp && fclose(fp) != 0) {
        rc = -1;
    }
    tilem_lcd_buffer_free(frm);
    return rc;
}
