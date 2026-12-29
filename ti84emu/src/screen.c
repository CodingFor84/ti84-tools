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

/* Maximum weighted Hamming distance accepted for a glyph match (out of 35 px). */
#define TI84_OCR_MAX_DIST 7
/* Penalty added when matching a glyph shifted by 1 pixel in X or Y so unshifted matches win ties. */
#define TI84_OCR_SHIFT_PENALTY 2
/* Black-pixel count in the 5x7 core at or above which a cell is treated as a solid block/cursor. */
#define TI84_OCR_SOLID_THRESHOLD 34

typedef struct {
    char ch;
    unsigned char rows[TI84_GLYPH_H]; /* 5 LSBs per row: bit 4 = left (x=0), bit 0 = right (x=4) */
} FontGlyph5x7;

/* Clean-room 5x7 monospace bitmap font covering 0-9, A-Z, a-z, common punctuation,
 * and basic up/down menu arrows mapped to '^' and 'v'. */
static const FontGlyph5x7 k_font5x7[] = {
    /* Digits 0-9 */
    { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
    { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
    { '3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
    { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
    { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
    { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
    { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },

    /* Uppercase A-Z */
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
    { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
    { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
    { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
    { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { 'J', { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
    { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
    { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { 'N', { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
    { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11 } },
    { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
    { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
    { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },

    /* Lowercase a-z */
    { 'a', { 0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F } },
    { 'b', { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E } },
    { 'c', { 0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E } },
    { 'd', { 0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F } },
    { 'e', { 0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E } },
    { 'f', { 0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08 } },
    { 'g', { 0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E } },
    { 'h', { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11 } },
    { 'i', { 0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E } },
    { 'j', { 0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C } },
    { 'k', { 0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12 } },
    { 'l', { 0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { 'm', { 0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11 } },
    { 'n', { 0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11 } },
    { 'o', { 0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E } },
    { 'p', { 0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10 } },
    { 'q', { 0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01 } },
    { 'r', { 0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10 } },
    { 's', { 0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E } },
    { 't', { 0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06 } },
    { 'u', { 0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D } },
    { 'v', { 0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { 'w', { 0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A } },
    { 'x', { 0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11 } },
    { 'y', { 0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E } },
    { 'z', { 0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F } },

    /* Common punctuation */
    { ':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } },
    { '(', { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 } },
    { ')', { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 } },
    { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
    { ',', { 0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08 } },
    { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { '+', { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 } },
    { '*', { 0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00 } },
    { '/', { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 } },
    { '=', { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 } },
    { '!', { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 } },
    { '?', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 } },
    { '"', { 0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00 } },
    { '\'', { 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 } },
    { '_', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F } },
    { '^', { 0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00 } },
    { '<', { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 } },
    { '>', { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 } },
    { '[', { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E } },
    { ']', { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E } },
    { '#', { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A } },
    { '%', { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 } },
    { '&', { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D } },

    /* Menu scroll arrows mapped to ASCII fallbacks */
    { 'v', { 0x04, 0x04, 0x04, 0x04, 0x15, 0x0E, 0x04 } },
    { '^', { 0x04, 0x0E, 0x15, 0x04, 0x04, 0x04, 0x04 } }
};

static int popcount5(unsigned int v)
{
    int n = 0;
    v &= 0x1Fu;
    while (v) {
        n += (int)(v & 1u);
        v >>= 1;
    }
    return n;
}

static int glyph_distance(const unsigned char cell[TI84_GLYPH_H],
                          const unsigned char glyph[TI84_GLYPH_H],
                          int inverted,
                          int dx,
                          int dy)
{
    int dist = 0;
    int y;
    unsigned int bg = inverted ? 0x1Fu : 0x00u;

    for (y = 0; y < TI84_GLYPH_H; y++) {
        int gy = y - dy;
        unsigned int expected = bg;
        if (gy >= 0 && gy < TI84_GLYPH_H) {
            unsigned int row = (unsigned int)(glyph[gy] & 0x1Fu);
            if (dx > 0) {
                row = (row >> dx) & 0x1Fu;
            } else if (dx < 0) {
                row = (row << (-dx)) & 0x1Fu;
            }
            expected = inverted ? (row ^ 0x1Fu) : row;
        }
        dist += popcount5((unsigned int)(cell[y] ^ expected));
    }
    return dist;
}

static char match_cell_5x7(const unsigned char cell[TI84_GLYPH_H],
                           int core_black,
                           int *out_inverted,
                           int *out_is_solid)
{
    size_t i;
    int best_score = TI84_OCR_MAX_DIST + 1;
    char best_ch = '?';
    int best_inv = 0;
    static const int shifts[5][2] = { {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
    size_t n_glyphs = sizeof(k_font5x7) / sizeof(k_font5x7[0]);

    *out_is_solid = 0;
    *out_inverted = 0;

    /* Fast path: blank white 5x7 core (ignores any 1px border in column 5 or row 7). */
    if (core_black == 0) {
        return ' ';
    }

    /* Fast path: solid black cursor or inverted space block.
     * Also match the 5x6 TI-84+ blinking homescreen block cursor (top row blank, rows 1..6 solid). */
    if (core_black >= TI84_OCR_SOLID_THRESHOLD || (core_black == 30 && cell[0] == 0x00)) {
        *out_is_solid = 1;
        return ' ';
    }

    for (i = 0; i < n_glyphs; i++) {
        int inv;
        for (inv = 0; inv <= 1; inv++) {
            size_t s;
            for (s = 0; s < 5; s++) {
                int dx = shifts[s][0];
                int dy = shifts[s][1];
                int penalty = (dx != 0 || dy != 0) ? TI84_OCR_SHIFT_PENALTY : 0;
                int score = glyph_distance(cell, k_font5x7[i].rows, inv, dx, dy) + penalty;
                if (score < best_score) {
                    best_score = score;
                    best_ch = k_font5x7[i].ch;
                    best_inv = inv;
                    if (best_score == 0) {
                        *out_inverted = best_inv;
                        return best_ch;
                    }
                }
            }
        }
    }

    if (best_score <= TI84_OCR_MAX_DIST) {
        *out_inverted = best_inv;
        return best_ch;
    }

    return '?';
}

int ti84_ocr_lcd(TilemCalc *calc, Ti84OcrResult *out)
{
    TilemLCDBuffer *frm;
    int r, c, w, h;
    unsigned char solid[TI84_TEXT_ROWS][TI84_TEXT_COLS];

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

    /* Step 1: Decode each 6x8 cell using its 5x7 glyph core (x=0..4, y=0..6). */
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        for (c = 0; c < TI84_TEXT_COLS; c++) {
            unsigned char core[TI84_GLYPH_H];
            int core_black = 0;
            int dy, dx;
            int inv = 0;
            int is_solid = 0;

            for (dy = 0; dy < TI84_GLYPH_H; dy++) {
                unsigned char bits = 0;
                int y = r * TI84_CELL_H + dy;
                if (frm->data && y < h) {
                    for (dx = 0; dx < TI84_GLYPH_W; dx++) {
                        int x = c * TI84_CELL_W + dx;
                        if (x < w && frm->data[y * frm->rowstride + x]) {
                            bits |= (unsigned char)(1u << (TI84_GLYPH_W - 1 - dx));
                            core_black++;
                        }
                    }
                }
                core[dy] = bits;
            }

            out->rows[r][c] = match_cell_5x7(core, core_black, &inv, &is_solid);
            out->inverted[r][c] = (unsigned char)inv;
            solid[r][c] = (unsigned char)is_solid;
        }
        out->rows[r][TI84_TEXT_COLS] = '\0';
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
                sp->row = r;
                sp->col = start;
                for (k = 0; k < len; k++) {
                    sp->text[k] = out->rows[r][start + k];
                }
                sp->text[len] = '\0';
            }
        }
    }

    return 0;
}
