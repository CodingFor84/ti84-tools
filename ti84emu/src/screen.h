#ifndef _TI84EMU_SCREEN_H
#define _TI84EMU_SCREEN_H

#include <stdio.h>
#include <tilem.h>

#define TI84_TEXT_SHADOW_ADDR 0x8508u
#define TI84_TEXT_COLS        16
#define TI84_TEXT_ROWS        8
#define TI84_TEXT_SIZE        (TI84_TEXT_COLS * TI84_TEXT_ROWS)

/* Read the 16x8 textShadow grid ($8508-$8587) into rows[8][17] (NUL-terminated).
 * Maps printable TI-84+ ASCII codes directly and common TI glyph bytes to ASCII. */
void ti84_read_text_shadow(TilemCalc *calc, char rows[TI84_TEXT_ROWS][TI84_TEXT_COLS + 1]);

/* Write the current 96x64 monochrome LCD framebuffer as a binary PBM (P4) file.
 * Returns 0 on success, -1 on error. */
int ti84_write_lcd_pbm(TilemCalc *calc, const char *path);

/* Write the current 96x64 monochrome LCD framebuffer as an 8-bit grayscale PNG file.
 * Set pixels are rendered black (0), clear pixels white (255).
 * Returns 0 on success, -1 on error. */
int ti84_write_lcd_png(TilemCalc *calc, const char *path);

#define TI84_OCR_MAX_SPANS (TI84_TEXT_ROWS * TI84_TEXT_COLS)
/* Up to 4 UTF-8 bytes per cell + NUL terminator (each cell is 1 display column). */
#define TI84_OCR_ROW_BYTES (TI84_TEXT_COLS * 4 + 1)

typedef struct {
    int row;
    int col;
    char text[TI84_OCR_ROW_BYTES];
} Ti84OcrSpan;

typedef struct {
    char rows[TI84_TEXT_ROWS][TI84_OCR_ROW_BYTES];
    unsigned char inverted[TI84_TEXT_ROWS][TI84_TEXT_COLS];
    Ti84OcrSpan highlighted[TI84_OCR_MAX_SPANS];
    int highlighted_count;
} Ti84OcrResult;

/* Decode the current 96x64 monochrome LCD framebuffer into a fixed 16x8 UTF-8 grid
 * (1 display column per cell, strict exact 5x7 matching for normal and inverted video)
 * and collect contiguous highlighted (inverted-video) spans.
 * Returns 0 on success, -1 on error. */
int ti84_ocr_lcd(TilemCalc *calc, Ti84OcrResult *out);

#endif /* _TI84EMU_SCREEN_H */
