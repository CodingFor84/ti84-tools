#ifndef TI84_Z80DIS_H
#define TI84_Z80DIS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *name;
    uint16_t addr;
    int is_bcall;          /* 1 if name starts with '_' (TI-OS bcall/bjump equate) */
    int allow_addr_lookup; /* 1 if eligible for reverse addr->name disassembly annotation */
} Ti84Symbol;

typedef struct {
    Ti84Symbol *items;
    size_t count;
    size_t cap;
} Ti84SymTable;

void ti84_symtab_init(Ti84SymTable *tab);
void ti84_symtab_free(Ti84SymTable *tab);
void ti84_symtab_add(Ti84SymTable *tab, const char *name, uint16_t addr, int is_bcall);

/* Load symbols from a .lab (spasm -L), .sym (ZDS), or .inc (ti83plus.inc) file.
 * Returns number of symbols loaded, or -1 on file open error. */
int ti84_symtab_load_file(Ti84SymTable *tab, const char *path, char *err, size_t err_cap);

/* Lookup exact address -> symbol name (returns NULL if not found).
 * If want_bcall != 0, matches TI-OS bcall symbols (leading '_');
 * otherwise prefers non-bcall symbols (labels/RAM equates) and falls back to any. */
const char *ti84_symtab_find_addr(const Ti84SymTable *tab, uint16_t addr, int want_bcall);

/* Lookup symbol name (case-insensitive) -> address. Returns 0 on match, -1 if not found. */
int ti84_symtab_find_name(const Ti84SymTable *tab, const char *name, uint16_t *out_addr);

/* Byte-reader callback for disassembling from live Z80 memory, Flash pages, or buffers. */
typedef uint8_t (*Ti84ReadByteFn)(uint16_t addr, void *ctx);

/* Disassemble one Z80 instruction at `pc` using `read_byte`.
 * Recognizes TI-83+/84+ `rst 28h ; .dw id` as `bcall($XXXX)` (or `bcall(_Name)`)
 * and `call 0050h ; .dw id` as `bjump($XXXX)` (or `bjump(_Name)`) when `ti_macros != 0`.
 * Writes null-terminated mnemonic into `out` (and optional annotation into `comment` if non-NULL).
 * If `raw_out` is non-NULL, stores the consumed instruction bytes (up to 6 bytes).
 * Returns number of bytes consumed (1..6). */
int ti84_z80_disasm(uint16_t pc,
                    Ti84ReadByteFn read_byte,
                    void *ctx,
                    const Ti84SymTable *syms,
                    int ti_macros,
                    char *out,
                    size_t out_cap,
                    char *comment,
                    size_t comment_cap,
                    uint8_t raw_out[6]);

#ifdef __cplusplus
}
#endif

#endif /* TI84_Z80DIS_H */
