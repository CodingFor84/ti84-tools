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

#endif /* _TI84EMU_SCREEN_H */
