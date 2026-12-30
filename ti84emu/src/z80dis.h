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
    int from_inc;          /* 1 if loaded from a .inc file (e.g. ti83plus.inc) */
} Ti84Symbol;

typedef struct {
    int8_t offset;         /* byte displacement in (iy + offset) */
    uint8_t bit;           /* bit index 0..7 */
    char *group_name;      /* e.g. "textFlags" */
    char *bit_name;        /* e.g. "textInverse" */
} Ti84FlagBit;

typedef struct {
    int8_t offset;         /* byte displacement in (iy + offset) */
    char *group_name;      /* e.g. "asm_Flag1" */
} Ti84FlagGroup;

typedef struct {
    Ti84Symbol *items;
    size_t count;
    size_t cap;
    Ti84FlagBit *flags;
    size_t flag_count;
    size_t flag_cap;
    Ti84FlagGroup *flag_groups;
    size_t flag_group_count;
    size_t flag_group_cap;
} Ti84SymTable;

void ti84_symtab_init(Ti84SymTable *tab);
void ti84_symtab_free(Ti84SymTable *tab);
void ti84_symtab_add(Ti84SymTable *tab, const char *name, uint16_t addr, int is_bcall);

/* Load symbols from a .lab (spasm -L), .sym (ZDS), or .inc (ti83plus.inc) file.
 * Returns number of symbols loaded, or -1 on file open error. */
int ti84_symtab_load_file(Ti84SymTable *tab, const char *path, char *err, size_t err_cap);

/* Lookup exact address -> symbol name (returns NULL if not found).
 * If want_bcall != 0, matches only TI-OS bcall symbols (leading '_');
 * otherwise matches only non-bcall symbols (labels/RAM equates). */
const char *ti84_symtab_find_addr(const Ti84SymTable *tab, uint16_t addr, int want_bcall);

/* Lookup exact address -> non-bcall symbol name loaded from a non-.inc source
 * (returns NULL if none). Useful to avoid emitting duplicate labels for .inc equates. */
const char *ti84_symtab_find_addr_user(const Ti84SymTable *tab, uint16_t addr);

/* Returns 1 if any symbol with the given name (case-insensitive) came from a .inc file. */
int ti84_symtab_is_inc_name(const Ti84SymTable *tab, const char *name);

/* Lookup symbol name (case-insensitive) -> address. Returns 0 on match, -1 if not found. */
int ti84_symtab_find_name(const Ti84SymTable *tab, const char *name, uint16_t *out_addr);

/* Lookup TI-OS (iy + offset) flag group and bit name loaded from a .inc file.
 * Returns 1 if an exact (offset, bit) entry or a unique group for `offset` exists;
 * sets *out_group (always non-NULL on return 1) and *out_bit (may be NULL). */
int ti84_symtab_find_flag(const Ti84SymTable *tab, int8_t offset, uint8_t bit,
                          const char **out_group, const char **out_bit);

/* Byte-reader callback for disassembling from live Z80 memory, Flash pages, or buffers. */
typedef uint8_t (*Ti84ReadByteFn)(uint16_t addr, void *ctx);

/* Options and per-instruction output metadata for ti84_z80_disasm_ex(). */
typedef struct {
    int ti_macros;            /* 1: expand rst 28h / call 0050h into bcall/bjump */
    int spasm_safe;           /* 1: emit .db for undocumented opcodes rejected by spasm-ng */
    int use_ram_equates;      /* 1: substitute TI-OS RAM equates (>= $8000) when no local label owns addr */
    /* Optional callback mapping a 16-bit target address to a label name.
     * When non-NULL and returning a non-empty string, replaces $XXXX in operands. */
    const char *(*resolve_label)(uint16_t addr, void *ctx);
    void *resolve_label_ctx;
    /* Output fields populated by ti84_z80_disasm_ex() for 2-pass labeling and xref. */
    int ref_has_target;
    uint16_t ref_target;
    int ref_is_branch;
} Ti84DisasmOpts;

/* Extended disassembler entry point supporting spasm-safe emission, custom label
 * resolution, and referenced-address extraction. */
int ti84_z80_disasm_ex(uint16_t pc,
                       Ti84ReadByteFn read_byte,
                       void *ctx,
                       const Ti84SymTable *syms,
                       Ti84DisasmOpts *opts,
                       char *out,
                       size_t out_cap,
                       char *comment,
                       size_t comment_cap,
                       uint8_t raw_out[6]);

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
