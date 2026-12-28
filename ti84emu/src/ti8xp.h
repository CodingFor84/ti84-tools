#ifndef _TI84EMU_TI8XP_H
#define _TI84EMU_TI8XP_H

#include <stddef.h>
#include <stdio.h>
#include <tilem.h>

#define TI84_USER_MEM_ADDR 0x9D95u

typedef enum {
    TI84_LOAD_MODE_RAM = 0,  /* Direct-RAM injection of .8xp payload at $9D95 (userMem) */
    TI84_LOAD_MODE_LINK = 1  /* Virtual GrayLink byte queue transfer */
} Ti84LoadMode;

typedef struct {
    char var_name[16];
    char format[16];
    size_t raw_size;
    size_t payload_size;
    dword load_addr;
    int is_asm;
    int mode;
    int ok;
    char error[128];
} Ti84LoadResult;

/* Initialize and shut down libtifiles2 once per process. */
void ti84_loader_init(void);
void ti84_loader_exit(void);

/* Load a .8xp or .8xk file into the calculator using libtifiles2 (with raw TI-83F fallback).
 * Returns 0 on success, -1 on error (details in result->error). */
int ti84_load_file(TilemCalc *calc, const char *path, Ti84LoadMode mode, Ti84LoadResult *result);

#endif /* _TI84EMU_TI8XP_H */
