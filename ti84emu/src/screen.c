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

/* ============================================================================
 * Clean-room fixed-grid 6x8 LCD OCR (5x7 glyph core + inverted video)
 * ============================================================================ */

#define TI84_CELL_W 6
#define TI84_CELL_H 8
#define TI84_GLYPH_W 5
#define TI84_GLYPH_H 7
#define TI84_GLYPH_PIXELS (TI84_GLYPH_W * TI84_GLYPH_H)

/* Black-pixel count in the 5x7 core at or above which a cell is treated as a solid block/cursor. */
#define TI84_OCR_SOLID_THRESHOLD 34

typedef struct {
    const char *text; /* 1-column UTF-8 string (ASCII or single-codepoint symbol) */
    unsigned char rows[TI84_GLYPH_H]; /* 5 LSBs per row: bit 4 = left (x=0), bit 0 = right (x=4) */
} FontGlyph5x7;

/* Clean-room 5x7 monospace bitmap font covering 0-9, A-Z, a-z, punctuation,
 * directly typable TI-84+ keyboard symbols, and common menu/catalog math symbols. */
static const FontGlyph5x7 k_font5x7[] = {
    /* Digits 0-9 */
    { "0", { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
    { "1", { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { "2", { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
    { "3", { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
    { "4", { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
    { "5", { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { "6", { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
    { "7", { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { "8", { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
    { "9", { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },

    /* Uppercase A-Z */
    { "A", { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { "B", { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { "C", { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
    { "D", { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
    { "E", { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
    { "F", { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { "G", { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
    { "H", { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { "I", { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { "J", { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
    { "K", { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
    { "L", { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { "M", { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { "N", { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 } },
    { "O", { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { "P", { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { "Q", { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
    { "R", { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { "S", { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
    { "T", { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { "U", { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { "V", { 0x11, 0x11, 0x11, 0x11, 0x0A, 0x0A, 0x04 } },
    { "W", { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } },
    { "X", { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
    { "Y", { 0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04 } },
    { "Y", { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
    { "Z", { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },

    /* Lowercase a-z */
    { "a", { 0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F } },
    { "b", { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E } },
    { "c", { 0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E } },
    { "d", { 0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F } },
    { "e", { 0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E } },
    { "e", { 0x00, 0x00, 0x0E, 0x11, 0x1E, 0x10, 0x0C } }, /* Euler's e */
    { "f", { 0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08 } },
    { "g", { 0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E } },
    { "h", { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11 } },
    { "i", { 0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E } },
    { "i", { 0x08, 0x00, 0x18, 0x08, 0x08, 0x0A, 0x04 } }, /* imaginary unit i */
    { "j", { 0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C } },
    { "k", { 0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12 } },
    { "l", { 0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { "m", { 0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11 } },
    { "n", { 0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11 } },
    { "o", { 0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E } },
    { "p", { 0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10 } },
    { "q", { 0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01 } },
    { "r", { 0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10 } },
    { "s", { 0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E } },
    { "t", { 0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06 } },
    { "u", { 0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D } },
    { "v", { 0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { "w", { 0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A } },
    { "x", { 0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11 } },
    { "y", { 0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E } },
    { "z", { 0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F } },

    /* Common punctuation and brackets */
    { ":", { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } },
    { "(", { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 } },
    { ")", { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 } },
    { ".", { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
    { ",", { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 } },
    { "-", { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { "-", { 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00 } }, /* unary negative (-) */
    { "+", { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 } },
    { "+", { 0x00, 0x00, 0x00, 0x04, 0x0E, 0x04, 0x00 } }, /* small plot cross */
    { "*", { 0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00 } },
    { "/", { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 } },
    { "=", { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 } },
    { "!", { 0x04, 0x04, 0x04, 0x04, 0x00, 0x04, 0x04 } },
    { "!", { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 } },
    { "?", { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 } },
    { "\"", { 0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00 } },
    { "'", { 0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0x00 } },
    { "'", { 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 } },
    { "_", { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F } },
    { "^", { 0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00 } },
    { "<", { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 } },
    { ">", { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 } },
    { "[", { 0x06, 0x04, 0x04, 0x04, 0x04, 0x04, 0x06 } },
    { "[", { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E } },
    { "]", { 0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0C } },
    { "]", { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E } },
    { "{", { 0x03, 0x04, 0x04, 0x08, 0x04, 0x04, 0x03 } },
    { "}", { 0x18, 0x04, 0x04, 0x02, 0x04, 0x04, 0x18 } },
    { "#", { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A } },
    { "%", { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 } },
    { "&", { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D } },

    /* Scientific notation small E (2ND+,) */
    { "E", { 0x00, 0x00, 0x0F, 0x08, 0x0E, 0x08, 0x0F } },

    /* TI-84+ math, keyboard, and catalog symbols (1-column UTF-8) */
    { "\xC2\xB2", { 0x0C, 0x02, 0x04, 0x08, 0x0E, 0x00, 0x00 } }, /* superscript 2 */
    { "\xC2\xB3", { 0x0C, 0x02, 0x04, 0x02, 0x0C, 0x00, 0x00 } }, /* superscript 3 */
    { "\xC2\xB3", { 0x0C, 0x02, 0x0C, 0x02, 0x0C, 0x00, 0x00 } }, /* superscript 3 (cube root) */
    { "\xE2\x81\xBB", { 0x03, 0x01, 0x19, 0x01, 0x01, 0x00, 0x00 } }, /* superscript -1 (reciprocal) */
    { "\xE2\x88\x9A", { 0x07, 0x04, 0x04, 0x04, 0x14, 0x0C, 0x04 } }, /* square root */
    { "\xCF\x80", { 0x00, 0x00, 0x1F, 0x0A, 0x0A, 0x0A, 0x13 } }, /* pi */
    { "\xE2\x86\x92", { 0x00, 0x04, 0x02, 0x1F, 0x02, 0x04, 0x00 } }, /* STO arrow -> */
    { "\xE2\x8F\xA8", { 0x00, 0x00, 0x17, 0x15, 0x15, 0x15, 0x17 } }, /* decimal exponent 10 */
    { "\xE2\x89\xA0", { 0x02, 0x02, 0x1F, 0x04, 0x1F, 0x08, 0x08 } }, /* not equal != */
    { "\xE2\x89\xA4", { 0x01, 0x06, 0x18, 0x06, 0x01, 0x00, 0x1F } }, /* less than or equal <= */
    { "\xE2\x89\xA5", { 0x10, 0x0C, 0x03, 0x0C, 0x10, 0x00, 0x1F } }, /* greater than or equal >= */
    { "\xC2\xB0", { 0x0C, 0x12, 0x12, 0x0C, 0x00, 0x00, 0x00 } }, /* degree */
    { "\xCA\xB3", { 0x16, 0x18, 0x10, 0x10, 0x00, 0x00, 0x00 } }, /* radian superscript r */
    { "\xE1\xB5\x80", { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x00, 0x00 } }, /* transpose superscript T */
    { "\xCB\xA3", { 0x05, 0x02, 0x05, 0x00, 0x00, 0x00, 0x00 } }, /* x-th root superscript x */
    { "\xCE\xB8", { 0x06, 0x09, 0x11, 0x1F, 0x11, 0x12, 0x0C } }, /* Greek theta */
    { "\xCF\x87", { 0x10, 0x09, 0x0A, 0x04, 0x0A, 0x12, 0x01 } }, /* Greek chi */
    { "\xCE\x94", { 0x00, 0x00, 0x00, 0x04, 0x0A, 0x11, 0x1F } }, /* Greek Delta */
    { "\xCE\xA3", { 0x1F, 0x08, 0x04, 0x02, 0x04, 0x08, 0x1F } }, /* Greek Sigma */
    { "\xCF\x83", { 0x00, 0x00, 0x0F, 0x12, 0x12, 0x12, 0x0C } }, /* Greek sigma */
    { "x\xCC\x84", { 0x1F, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11 } }, /* x-bar (sample mean) */
    { "y\xCC\x84", { 0x1F, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E } }, /* y-bar (sample mean) */
    { "p\xCC\x82", { 0x04, 0x0A, 0x1E, 0x11, 0x1E, 0x10, 0x10 } }, /* p-hat (proportion) */
    { "F", { 0x1F, 0x11, 0x14, 0x1C, 0x14, 0x10, 0x10 } },         /* serif F-statistic */
    { "\xE2\x80\xA6", { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x15 } }, /* ellipsis ... */
    { "\xE2\x96\xA1", { 0x00, 0x00, 0x00, 0x0E, 0x0A, 0x0E, 0x00 } }, /* plot square marker */
    { "\xC2\xB7", { 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00 } }, /* plot dot marker */

    /* Subscript digits 1-7 (L1-L6, Y1-Y7) */
    { "\xE2\x82\x81", { 0x00, 0x00, 0x04, 0x0C, 0x04, 0x04, 0x04 } },
    { "\xE2\x82\x82", { 0x00, 0x00, 0x0C, 0x02, 0x04, 0x08, 0x0E } },
    { "\xE2\x82\x83", { 0x00, 0x00, 0x0C, 0x02, 0x04, 0x02, 0x0C } },
    { "\xE2\x82\x84", { 0x00, 0x00, 0x08, 0x0A, 0x0E, 0x02, 0x02 } },
    { "\xE2\x82\x85", { 0x00, 0x00, 0x0E, 0x08, 0x0C, 0x02, 0x0C } },
    { "\xE2\x82\x86", { 0x00, 0x00, 0x06, 0x08, 0x0E, 0x0A, 0x0E } },
    { "\xE2\x82\x87", { 0x00, 0x00, 0x0E, 0x02, 0x04, 0x08, 0x08 } },

    /* Menu scroll and selection arrows mapped to ASCII fallbacks */
    { ">", { 0x00, 0x08, 0x0C, 0x0E, 0x0C, 0x08, 0x00 } },
    { "<", { 0x00, 0x04, 0x0C, 0x1C, 0x0C, 0x04, 0x00 } },
    { "v", { 0x04, 0x04, 0x04, 0x04, 0x15, 0x0E, 0x04 } },
    { "^", { 0x04, 0x0E, 0x15, 0x04, 0x04, 0x04, 0x04 } }
};

static int sample_window_5x7(const TilemLCDBuffer *frm,
                             int w,
                             int h,
                             int x0,
                             int y0,
                             unsigned char out_rows[TI84_GLYPH_H])
{
    int dy, dx;
    int black = 0;

    for (dy = 0; dy < TI84_GLYPH_H; dy++) {
        unsigned char bits = 0;
        int y = y0 + dy;
        if (frm->data && y >= 0 && y < h) {
            for (dx = 0; dx < TI84_GLYPH_W; dx++) {
                int x = x0 + dx;
                if (x >= 0 && x < w && frm->data[y * frm->rowstride + x]) {
                    bits |= (unsigned char)(1u << (TI84_GLYPH_W - 1 - dx));
                    black++;
                }
            }
        }
        out_rows[dy] = bits;
    }
    return black;
}

static int glyph_exact_match(const unsigned char win[TI84_GLYPH_H],
                             const unsigned char glyph[TI84_GLYPH_H],
                             int inverted)
{
    int y;
    for (y = 0; y < TI84_GLYPH_H; y++) {
        unsigned int expected = (unsigned int)(glyph[y] & 0x1Fu);
        if (inverted) {
            expected ^= 0x1Fu;
        }
        if ((unsigned int)(win[y] & 0x1Fu) != expected) {
            return 0;
        }
    }
    return 1;
}

static const char *match_cell_5x7(const TilemLCDBuffer *frm,
                                  int w,
                                  int h,
                                  int x0,
                                  int y0,
                                  int *out_inverted,
                                  int *out_is_solid)
{
    unsigned char win[TI84_GLYPH_H];
    int core_black;
    size_t s, i;
    /* Try unshifted cell first, then +/-1px framebuffer shifts (e.g. right-aligned "Done" at x0-1). */
    static const int shifts[5][2] = { {0, 0}, {-1, 0}, {1, 0}, {0, 1}, {0, -1} };
    size_t n_glyphs = sizeof(k_font5x7) / sizeof(k_font5x7[0]);

    *out_is_solid = 0;
    *out_inverted = 0;

    core_black = sample_window_5x7(frm, w, h, x0, y0, win);

    /* Fast path: blank white 5x7 core (ignores any 1px border in column 5 or row 7). */
    if (core_black == 0) {
        return " ";
    }

    /* Fast path: solid black cursor or inverted space block.
     * Also match the 5x6 TI-84+ blinking homescreen block cursor (top row blank, rows 1..6 solid). */
    if (core_black >= TI84_OCR_SOLID_THRESHOLD || (core_black == 30 && win[0] == 0x00)) {
        *out_is_solid = 1;
        return " ";
    }

    for (s = 0; s < 5; s++) {
        if (s > 0) {
            sample_window_5x7(frm, w, h, x0 + shifts[s][0], y0 + shifts[s][1], win);
        }
        for (i = 0; i < n_glyphs; i++) {
            int inv;
            for (inv = 0; inv <= 1; inv++) {
                if (glyph_exact_match(win, k_font5x7[i].rows, inv)) {
                    *out_inverted = inv;
                    return k_font5x7[i].text;
                }
            }
        }
    }

    /* Strict matching: output '?' rather than guessing a misleading "closest" glyph. */
    return "?";
}

int ti84_ocr_lcd(TilemCalc *calc, Ti84OcrResult *out)
{
    TilemLCDBuffer *frm;
    int r, c, w, h;
    unsigned char solid[TI84_TEXT_ROWS][TI84_TEXT_COLS];
    const char *cells[TI84_TEXT_ROWS][TI84_TEXT_COLS];

    if (!calc || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    memset(solid, 0, sizeof(solid));

    frm = tilem_lcd_buffer_new();
    if (!frm) {
        return -1;
    }
    tilem_lcd_get_frame1(calc, frm);

    w = frm->width > 0 ? frm->width : calc->hw.lcdwidth;
    h = frm->height > 0 ? frm->height : calc->hw.lcdheight;

    /* Step 1: Decode each 6x8 cell using exact 5x7 matching (with +/-1px framebuffer shifts). */
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        size_t pos = 0;
        for (c = 0; c < TI84_TEXT_COLS; c++) {
            int inv = 0;
            int is_solid = 0;
            const char *sym = match_cell_5x7(frm, w, h,
                                             c * TI84_CELL_W, r * TI84_CELL_H,
                                             &inv, &is_solid);
            size_t slen = strlen(sym);
            cells[r][c] = sym;
            if (pos + slen < TI84_OCR_ROW_BYTES) {
                memcpy(out->rows[r] + pos, sym, slen);
                pos += slen;
            }
            out->inverted[r][c] = (unsigned char)inv;
            solid[r][c] = (unsigned char)is_solid;
        }
        out->rows[r][pos] = '\0';
    }

    tilem_lcd_buffer_free(frm);

    /* Step 2: Collect contiguous inverted-video spans per row.
     * Standalone solid-black cursor blocks are never reported as highlighted text.
     * Solid-black cells strictly between two inverted glyphs (e.g. the space in
     * an inverted menu title bar like "MY MENU") bridge the span as a space. */
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        c = 0;
        while (c < TI84_TEXT_COLS) {
            int start, end, len, k;
            if (!out->inverted[r][c]) {
                c++;
                continue;
            }
            start = c;
            end = c;
            while (c < TI84_TEXT_COLS) {
                if (out->inverted[r][c]) {
                    end = c;
                    c++;
                } else if (solid[r][c]) {
                    /* Look ahead for another inverted glyph across solid-black inverted space(s). */
                    int look = c;
                    while (look < TI84_TEXT_COLS && solid[r][look]) {
                        look++;
                    }
                    if (look < TI84_TEXT_COLS && out->inverted[r][look]) {
                        c = look;
                    } else {
                        break;
                    }
                } else {
                    break;
                }
            }

            len = end - start + 1;
            if (len > 0 && out->highlighted_count < TI84_OCR_MAX_SPANS) {
                Ti84OcrSpan *sp = &out->highlighted[out->highlighted_count++];
                size_t spos = 0;
                sp->row = r;
                sp->col = start;
                for (k = 0; k < len; k++) {
                    const char *sym = cells[r][start + k];
                    size_t slen = strlen(sym);
                    if (spos + slen < TI84_OCR_ROW_BYTES) {
                        memcpy(sp->text + spos, sym, slen);
                        spos += slen;
                    }
                }
                sp->text[spos] = '\0';
            }
        }
    }

    return 0;
}
