/*
 * ti84dis - Standalone cross-platform Z80 & TI-84+ disassembler CLI
 * Supports .8xp programs, .8xk Flash apps, raw .bin files, and full TI-OS .rom images.
 */

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <sys/stat.h>
#include <sys/types.h>
#include <strings.h>
#else
#include <direct.h>
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#endif

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "z80dis.h"

#define TI84DIS_VERSION "0.3.0"
#define MAX_SYM_FILES 16
#define MAX_ROM_PAGES 256
#define PAGE_SIZE 0x4000u

static void print_usage(FILE *out)
{
    fputs(
        "ti84dis " TI84DIS_VERSION " - Standalone Z80 & TI-84+ disassembler CLI\n"
        "\n"
        "Usage:\n"
        "  ti84dis <file.8xp|.8xk|.bin> [options]\n"
        "  ti84dis --rom <file.rom> --out <dir> [--inc ti83plus.inc] [--sym file.lab]\n"
        "  ti84dis --rom <file.rom> --page <hex> [--inc ti83plus.inc]\n"
        "\n"
        "Options:\n"
        "  --rom <path>          Disassemble a TI-83+/84+ ROM image (full directory or --page)\n"
        "  --page <hex>          With --rom, disassemble a single Flash page to stdout (e.g. 00, 1B)\n"
        "  --out <path>          Output file (single-file mode) or output directory (--rom mode)\n"
        "  --inc <path>          Load TI-OS equates (.inc, e.g. ti83plus.inc); repeatable\n"
        "  --sym <path>          Load symbols (.lab, .sym, .inc); repeatable\n"
        "  --org <addr>          Override base address in hex (default: $9D95 .8xp, $4000 .8xk, $0000 .bin)\n"
        "  --blk <path>          Load .blk control file (code/byte/word/ptr/text inclusive ranges)\n"
        "  --cfg                 Bounded recursive-descent CFG code/data separation (implies --labels, --strings)\n"
        "  --strings             Emit conservative null-terminated ASCII runs (>=4 chars) as .db \"...\",0\n"
        "  --spasm               Emit drop-in spasm-ng re-assemblable output (implies --labels)\n"
        "  --labels              Run 2-pass auto-labeling (L_XXXX:) for in-range targets\n"
        "  --xref                Emit ; XREF: caller comments above referenced labels\n"
        "  --no-macros           Disable TI-OS bcall/bjump macro expansion\n"
        "  --version             Print version and exit\n"
        "  -h, --help            Show this help text and exit\n",
        out);
}

static int parse_u32(const char *s, int default_base, uint32_t *out)
{
    char *end = NULL;
    unsigned long val;
    if (!s || !s[0] || s[0] == '-' || isspace((unsigned char)s[0])) {
        return -1;
    }
    if (s[0] == '$') {
        s++;
        default_base = 16;
    } else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        default_base = 16;
    }
    errno = 0;
    val = strtoul(s, &end, default_base);
    if (errno != 0 || end == s || *end != '\0') {
        return -1;
    }
    *out = (uint32_t)val;
    return 0;
}

static int make_dir_if_needed(const char *path)
{
#ifdef _WIN32
    if (_mkdir(path) == 0 || errno == EEXIST) {
        return 0;
    }
#else
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        return 0;
    }
#endif
    return -1;
}

static uint8_t *read_entire_file(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    uint8_t *buf;
    if (!fp) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[sz] = 0;
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
}

static void format_hex_bytes(const uint8_t *raw, int len, char *out, size_t cap)
{
    size_t pos = 0;
    int i;
    out[0] = '\0';
    for (i = 0; i < len && i < 6; i++) {
        int n = snprintf(out + pos, cap - pos, "%s%02X", i > 0 ? " " : "", raw[i]);
        if (n > 0 && (size_t)n < cap - pos) {
            pos += (size_t)n;
        }
    }
}

typedef struct {
    const uint8_t *data;
    size_t len;
    uint16_t org;
} SliceReadCtx;

static uint8_t read_slice_byte(uint16_t addr, void *ctx)
{
    const SliceReadCtx *sc = (const SliceReadCtx *)ctx;
    uint16_t off = (uint16_t)(addr - sc->org);
    return (off < sc->len) ? sc->data[off] : 0;
}

/* ---------- Bcall Jump Table Metadata (for ROM disassembly) ---------- */

typedef struct {
    uint16_t bcall_id;
    uint16_t target_addr;
    uint8_t target_page;
    const char *name; /* borrowed from Ti84SymTable or NULL */
} BcallEntry;

typedef struct {
    BcallEntry *entries;
    size_t count;
    size_t cap;
    int table_page;
} BcallTable;

static void bcall_table_init(BcallTable *bt)
{
    bt->entries = NULL;
    bt->count = 0;
    bt->cap = 0;
    bt->table_page = -1;
}

static void bcall_table_free(BcallTable *bt)
{
    free(bt->entries);
    bt->entries = NULL;
    bt->count = 0;
    bt->cap = 0;
    bt->table_page = -1;
}

static void bcall_table_add(BcallTable *bt, uint16_t id, uint16_t addr,
                            uint8_t page, const char *name)
{
    if (bt->count == bt->cap) {
        size_t ncap = bt->cap ? bt->cap * 2u : 512u;
        BcallEntry *ne = (BcallEntry *)realloc(bt->entries, ncap * sizeof(BcallEntry));
        if (!ne) return;
        bt->entries = ne;
        bt->cap = ncap;
    }
    bt->entries[bt->count].bcall_id = id;
    bt->entries[bt->count].target_addr = addr;
    bt->entries[bt->count].target_page = page;
    bt->entries[bt->count].name = name;
    bt->count++;
}

/* Locate and parse TI-83+/84+ bcall jump table (page 0x1B on TI-83+/84+, 0x3B/0x7B fallback). */
static void parse_rom_bcall_table(const uint8_t *rom, size_t rom_len,
                                  const Ti84SymTable *syms, BcallTable *bt)
{
    size_t num_pages = rom_len / PAGE_SIZE;
    static const size_t candidate_pages[] = { 0x1Bu, 0x3Bu, 0x7Bu };
    size_t ci;
    int chosen = -1;

    for (ci = 0; ci < sizeof(candidate_pages) / sizeof(candidate_pages[0]); ci++) {
        size_t p = candidate_pages[ci];
        if (p < num_pages) {
            const uint8_t *pg = rom + p * PAGE_SIZE;
            /* Check first 16 entries look like valid (addr_lo, addr_hi, page) triples */
            int valid = 0;
            int k;
            for (k = 0; k < 16; k++) {
                uint16_t a = (uint16_t)(pg[k * 3] | ((uint16_t)pg[k * 3 + 1] << 8));
                uint8_t tp = pg[k * 3 + 2];
                if (a < 0x8000u && tp < 0x80u) {
                    valid++;
                }
            }
            if (valid >= 12) {
                chosen = (int)p;
                break;
            }
        }
    }

    if (chosen < 0) {
        return;
    }
    bt->table_page = chosen;

    {
        const uint8_t *pg = rom + (size_t)chosen * PAGE_SIZE;
        size_t off;
        for (off = 0; off + 3 <= PAGE_SIZE; off += 3) {
            uint16_t a = (uint16_t)(pg[off] | ((uint16_t)pg[off + 1] << 8));
            uint8_t tp = pg[off + 2];
            uint16_t id = (uint16_t)(0x4000u + off);
            if (a == 0xFFFFu && tp == 0xFFu) {
                continue;
            }
            if (a == 0x0000u && tp == 0x00u) {
                continue;
            }
            if (tp >= 0x80u || a >= 0x8000u) {
                continue;
            }
            /* Unified TI-84+/SE OSes use 7-bit SE page numbers (e.g. $78 -> $38 on 1 MiB 84+). */
            {
                uint8_t phys_page = tp;
                if ((num_pages & (num_pages - 1u)) == 0) {
                    phys_page = (uint8_t)(tp & (num_pages - 1u));
                } else if (tp >= num_pages) {
                    continue;
                }
                const char *name = syms ? ti84_symtab_find_addr(syms, id, 1) : NULL;
                bcall_table_add(bt, id, a, phys_page, name);
            }
        }
    }
}

/* ---------- .blk Control Files & Region Kinds ---------- */

typedef enum {
    REG_AUTO = 0,
    REG_CODE = 1,
    REG_BYTE = 2,
    REG_WORD = 3,
    REG_PTR = 4,
    REG_TEXT = 5,
    REG_HEADER = 6
} RegionKind;

typedef struct {
    RegionKind kind;
    uint16_t start; /* inclusive */
    uint16_t end;   /* inclusive */
} BlkEntry;

typedef struct {
    BlkEntry *items;
    size_t count;
    size_t cap;
} BlkList;

static void blk_list_free(BlkList *bl)
{
    free(bl->items);
    bl->items = NULL;
    bl->count = 0;
    bl->cap = 0;
}

static int blk_list_add(BlkList *bl, RegionKind kind, uint16_t start, uint16_t end)
{
    if (bl->count == bl->cap) {
        size_t ncap = bl->cap ? bl->cap * 2u : 32u;
        BlkEntry *ni = (BlkEntry *)realloc(bl->items, ncap * sizeof(BlkEntry));
        if (!ni) return -1;
        bl->items = ni;
        bl->cap = ncap;
    }
    bl->items[bl->count].kind = kind;
    bl->items[bl->count].start = start;
    bl->items[bl->count].end = end;
    bl->count++;
    return 0;
}

/* Load a line-oriented .blk control file.
 * Directives (inclusive hex ranges): code, byte, word, ptr, text.
 * Supports ';' and '#' comments and blank lines. */
static int blk_list_load(BlkList *bl, const char *path, char *err, size_t err_cap)
{
    FILE *fp = fopen(path, "r");
    char line[512];
    int lineno = 0;

    if (!fp) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "cannot open .blk file '%s': %s", path, strerror(errno));
        }
        return -1;
    }

    while (fgets(line, sizeof(line), fp) != NULL) {
        char *p = line;
        char *semi, *hash;
        char *t1, *t2, *t3;
        uint32_t s = 0, e = 0;
        RegionKind kind = REG_AUTO;

        lineno++;
        semi = strchr(p, ';');
        if (semi) *semi = '\0';
        hash = strchr(p, '#');
        if (hash) *hash = '\0';

        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) continue;

        t1 = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
        while (*p && isspace((unsigned char)*p)) p++;
        t2 = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
        while (*p && isspace((unsigned char)*p)) p++;
        t3 = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';

        if (!t2[0] || !t3[0]) {
            if (err && err_cap > 0) {
                snprintf(err, err_cap, "%s:%d: expected '<directive> <start> <end>'", path, lineno);
            }
            fclose(fp);
            return -1;
        }

        if (strcasecmp(t1, "code") == 0) kind = REG_CODE;
        else if (strcasecmp(t1, "byte") == 0) kind = REG_BYTE;
        else if (strcasecmp(t1, "word") == 0) kind = REG_WORD;
        else if (strcasecmp(t1, "ptr") == 0) kind = REG_PTR;
        else if (strcasecmp(t1, "text") == 0) kind = REG_TEXT;
        else {
            if (err && err_cap > 0) {
                snprintf(err, err_cap, "%s:%d: unknown .blk directive '%.32s'", path, lineno, t1);
            }
            fclose(fp);
            return -1;
        }

        if (parse_u32(t2, 16, &s) != 0 || s > 0xFFFFu ||
            parse_u32(t3, 16, &e) != 0 || e > 0xFFFFu) {
            if (err && err_cap > 0) {
                snprintf(err, err_cap, "%s:%d: invalid hex address range '%s %s'", path, lineno, t2, t3);
            }
            fclose(fp);
            return -1;
        }
        if (s > e) {
            if (err && err_cap > 0) {
                snprintf(err, err_cap, "%s:%d: range start $%04X > end $%04X",
                         path, lineno, (unsigned)s, (unsigned)e);
            }
            fclose(fp);
            return -1;
        }
        if (blk_list_add(bl, kind, (uint16_t)s, (uint16_t)e) != 0) {
            if (err && err_cap > 0) {
                snprintf(err, err_cap, "%s:%d: out of memory", path, lineno);
            }
            fclose(fp);
            return -1;
        }
    }

    fclose(fp);
    return 0;
}

/* ---------- Disassembly Configuration & 2-Pass Label/Xref Map ---------- */

#define MAX_XREF_DISPLAY 8

typedef enum {
    INPUT_RAW = 0,
    INPUT_8XP = 1,
    INPUT_8XK = 2,
    INPUT_ROM = 3
} InputKind;

typedef struct {
    int ti_macros;
    int spasm_mode;
    int use_labels;
    int show_xref;
    int use_cfg;
    int use_strings;
    InputKind input_kind;
    const BlkList *blks;
    const char *const *inc_paths;
    int n_inc_paths;
} DisasmConfig;

static void emit_spasm_preamble(FILE *out, uint16_t org, const DisasmConfig *cfg)
{
    int i;
    if (!cfg || !cfg->spasm_mode) {
        return;
    }
    for (i = 0; i < cfg->n_inc_paths; i++) {
        fprintf(out, "#include \"%s\"\n", cfg->inc_paths[i]);
    }
    if (cfg->ti_macros) {
        fprintf(out, "#define bcall(addr) rst 28h \\ .dw addr\n");
        fprintf(out, "#define bjump(addr) call $0050 \\ .dw addr\n");
    }
    fprintf(out, ".org $%04X\n\n", (unsigned)org);
}

typedef struct {
    uint16_t *callers;
    size_t count;
    size_t cap;
} XrefList;

typedef struct {
    uint16_t org;
    size_t len;
    uint8_t *is_insn_boundary;
    uint8_t *is_referenced;
    XrefList *xrefs; /* indexed by offset into buffer; allocated when show_xref != 0 */
    const Ti84SymTable *syms;
    int spasm_mode;
    int show_xref;
    char label_buf[4][64];
    int label_buf_idx;
} LabelMap;

static void label_map_free(LabelMap *lm)
{
    if (!lm) return;
    if (lm->xrefs) {
        size_t i;
        for (i = 0; i < lm->len; i++) {
            free(lm->xrefs[i].callers);
        }
        free(lm->xrefs);
    }
    free(lm->is_insn_boundary);
    free(lm->is_referenced);
    memset(lm, 0, sizeof(*lm));
}

static int label_map_init(LabelMap *lm, uint16_t org, size_t len,
                          const Ti84SymTable *syms, int spasm_mode, int show_xref)
{
    memset(lm, 0, sizeof(*lm));
    lm->org = org;
    lm->len = len;
    lm->syms = syms;
    lm->spasm_mode = spasm_mode;
    lm->show_xref = show_xref;
    if (len == 0) {
        return 0;
    }
    lm->is_insn_boundary = (uint8_t *)calloc(len, 1);
    lm->is_referenced = (uint8_t *)calloc(len, 1);
    if (!lm->is_insn_boundary || !lm->is_referenced) {
        label_map_free(lm);
        return -1;
    }
    if (show_xref) {
        lm->xrefs = (XrefList *)calloc(len, sizeof(XrefList));
        if (!lm->xrefs) {
            label_map_free(lm);
            return -1;
        }
    }
    return 0;
}

static void label_map_add_xref(LabelMap *lm, size_t toff, uint16_t caller)
{
    XrefList *xl;
    if (!lm->xrefs || toff >= lm->len) {
        return;
    }
    xl = &lm->xrefs[toff];
    /* Skip immediate duplicate from the same caller */
    if (xl->count > 0 && xl->callers[xl->count - 1] == caller) {
        return;
    }
    if (xl->count == xl->cap) {
        size_t ncap = xl->cap ? xl->cap * 2u : 4u;
        uint16_t *nc = (uint16_t *)realloc(xl->callers, ncap * sizeof(uint16_t));
        if (!nc) {
            return;
        }
        xl->callers = nc;
        xl->cap = ncap;
    }
    xl->callers[xl->count++] = caller;
}

/* Return 1 if `addr` falls within [org, org + len) without uint16 wraparound bugs. */
static int addr_in_range(uint16_t addr, uint16_t org, size_t len, size_t *out_off)
{
    uint32_t end = (uint32_t)org + (uint32_t)len;
    if ((uint32_t)addr < (uint32_t)org || (uint32_t)addr >= end) {
        return 0;
    }
    if (out_off) {
        *out_off = (size_t)((uint32_t)addr - (uint32_t)org);
    }
    return 1;
}

/* ---------- .8xk Header Framing & .8xp Shell Stub Detection ---------- */

/* Find the end offset of a TI-83+/84+ Flash App header on page 0.
 * Recognizes the master field ($80 $0F) and scans for the end-of-header marker
 * ($80 $7F) within the first 0x100 bytes, consuming any trailing $00 padding.
 * Returns 0 if the buffer does not look like a Flash App header. */
static size_t find_8xk_header_end(const uint8_t *data, size_t len)
{
    size_t off;
    if (len < 0x10u || data[0] != 0x80u || data[1] != 0x0Fu) {
        return 0;
    }
    for (off = 6u; off + 2u <= len && off < 0x100u; off++) {
        if (data[off] == 0x80u && data[off + 1u] == 0x7Fu) {
            size_t end = off + 2u;
            /* Consume zero-byte signature/alignment padding after $80 $7F */
            while (end < len && end < 0x100u && data[end] == 0x00u) {
                end++;
            }
            return end;
        }
    }
    return 0;
}

static void emit_db_line(FILE *out, const uint8_t *data, size_t off, size_t count,
                         uint16_t pc, int page_num, int spasm_mode, const char *note)
{
    size_t i;
    char bytes_buf[64];
    size_t bpos = 0;

    bytes_buf[0] = '\0';
    for (i = 0; i < count; i++) {
        int n = snprintf(bytes_buf + bpos, sizeof(bytes_buf) - bpos,
                         "%s$%02X", i > 0 ? "," : "", (unsigned)data[off + i]);
        if (n > 0 && (size_t)n < sizeof(bytes_buf) - bpos) {
            bpos += (size_t)n;
        }
    }

    if (spasm_mode) {
        if (page_num >= 0) {
            fprintf(out, "    .db %-24s ; %02X:%04X%s%s\n",
                    bytes_buf, page_num, (unsigned)pc,
                    (note && note[0]) ? " ; " : "", note ? note : "");
        } else {
            fprintf(out, "    .db %-24s ; %04X%s%s\n",
                    bytes_buf, (unsigned)pc,
                    (note && note[0]) ? " ; " : "", note ? note : "");
        }
    } else if (page_num >= 0) {
        fprintf(out, "  %02X:%04X: .db %-24s%s%s\n",
                page_num, (unsigned)pc, bytes_buf,
                (note && note[0]) ? " ; " : "", note ? note : "");
    } else {
        fprintf(out, "  %04X: .db %-24s%s%s\n",
                (unsigned)pc, bytes_buf,
                (note && note[0]) ? " ; " : "", note ? note : "");
    }
}

/* Emit a parsed TI-83+/84+ Flash App header [0, hdr_end) as commented .db directives. */
static void emit_8xk_header(FILE *out, const uint8_t *data, size_t hdr_end,
                            uint16_t org, int page_num, int spasm_mode)
{
    size_t off = 0;
    fprintf(out, "; --- Flash App Header ($%04X..$%04X, %zu bytes) ---\n",
            (unsigned)org, (unsigned)(org + hdr_end - 1u), hdr_end);

    while (off < hdr_end) {
        uint16_t pc = (uint16_t)(org + (uint16_t)off);
        if (off + 6u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x0Fu) {
            uint32_t sz = ((uint32_t)data[off + 2u] << 24) |
                          ((uint32_t)data[off + 3u] << 16) |
                          ((uint32_t)data[off + 4u] << 8) |
                          (uint32_t)data[off + 5u];
            char note[64];
            snprintf(note, sizeof(note), "master field (size=$%08lX)", (unsigned long)sz);
            emit_db_line(out, data, off, 6u, pc, page_num, spasm_mode, note);
            off += 6u;
        } else if (off + 4u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x12u) {
            emit_db_line(out, data, off, 4u, pc, page_num, spasm_mode, "signing key ID");
            off += 4u;
        } else if (off + 3u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x21u) {
            char note[48];
            snprintf(note, sizeof(note), "revision %u", (unsigned)data[off + 2u]);
            emit_db_line(out, data, off, 3u, pc, page_num, spasm_mode, note);
            off += 3u;
        } else if (off + 3u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x31u) {
            char note[48];
            snprintf(note, sizeof(note), "build %u", (unsigned)data[off + 2u]);
            emit_db_line(out, data, off, 3u, pc, page_num, spasm_mode, note);
            off += 3u;
        } else if (off + 10u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x48u) {
            char name[9];
            char note[48];
            size_t k;
            for (k = 0; k < 8u; k++) {
                uint8_t c = data[off + 2u + k];
                name[k] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '.';
            }
            name[8] = '\0';
            snprintf(note, sizeof(note), "app name: \"%s\"", name);
            emit_db_line(out, data, off, 10u, pc, page_num, spasm_mode, note);
            off += 10u;
        } else if (off + 3u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x81u) {
            char note[48];
            snprintf(note, sizeof(note), "page count: %u", (unsigned)data[off + 2u]);
            emit_db_line(out, data, off, 3u, pc, page_num, spasm_mode, note);
            off += 3u;
        } else if (off + 2u <= hdr_end && data[off] == 0x80u && data[off + 1u] == 0x7Fu) {
            emit_db_line(out, data, off, 2u, pc, page_num, spasm_mode, "header end ($80 $7F)");
            off += 2u;
            while (off < hdr_end) {
                size_t chunk = (hdr_end - off > 8u) ? 8u : (hdr_end - off);
                emit_db_line(out, data, off, chunk, (uint16_t)(org + (uint16_t)off),
                             page_num, spasm_mode, "header padding");
                off += chunk;
            }
        } else {
            /* Unknown/signature TLV bytes before $80 $7F: emit up to 8 bytes per line,
             * stopping right before the next $80 $7F end marker. */
            size_t chunk = 0;
            while (off + chunk < hdr_end && chunk < 8u) {
                if (chunk > 0 && off + chunk + 1u < hdr_end &&
                    data[off + chunk] == 0x80u && data[off + chunk + 1u] == 0x7Fu) {
                    break;
                }
                chunk++;
            }
            emit_db_line(out, data, off, chunk, pc, page_num, spasm_mode, "header/signature");
            off += chunk;
        }
    }
    fprintf(out, "; --- End Flash App Header ---\n");
}

/* Detect common TI-83+/84+ .8xp shell stubs when --cfg is active.
 * Returns stub data start/end offsets so icons/descriptions aren't decoded as code. */
static void mark_8xp_shell_stub(uint8_t *region_kind, const uint8_t *data, size_t len,
                                size_t *extra_seed, int *has_extra_seed)
{
    size_t k;
    *has_extra_seed = 0;
    *extra_seed = 0;

    /* Ion stub: xor a (AF) ; jr nc, +d (30 d) -> icon/description bytes sit in [3, 3 + d) */
    if (len >= 4u && data[0] == 0xAFu && data[1] == 0x30u) {
        int8_t d = (int8_t)data[2];
        size_t tgt = (d > 0) ? (size_t)(3 + (int)d) : 0u;
        if (tgt > 3u && tgt < len) {
            for (k = 3u; k < tgt; k++) {
                if (region_kind[k] == REG_AUTO) region_kind[k] = REG_HEADER;
            }
            *extra_seed = tgt;
            *has_extra_seed = 1;
        }
        return;
    }

    /* MirageOS stub: ret (C9) ; .db 1 (01) -> icon/description follows */
    if (len >= 3u && data[0] == 0xC9u && data[1] == 0x01u) {
        if (region_kind[1] == REG_AUTO) region_kind[1] = REG_BYTE;
    }
}

/* ---------- Bounded Recursive-Descent CFG Worklist ---------- */

typedef struct {
    size_t *items;
    size_t head;
    size_t tail;
    size_t cap;
    uint8_t *seen;
    size_t len;
} CfgWorklist;

static int cfg_wl_init(CfgWorklist *wl, size_t len)
{
    memset(wl, 0, sizeof(*wl));
    wl->len = len;
    if (len == 0) return 0;
    wl->items = (size_t *)malloc(len * sizeof(size_t));
    wl->seen = (uint8_t *)calloc(len, 1);
    if (!wl->items || !wl->seen) {
        free(wl->items);
        free(wl->seen);
        memset(wl, 0, sizeof(*wl));
        return -1;
    }
    wl->cap = len;
    return 0;
}

static void cfg_wl_free(CfgWorklist *wl)
{
    free(wl->items);
    free(wl->seen);
    memset(wl, 0, sizeof(*wl));
}

static void cfg_wl_push(CfgWorklist *wl, size_t off)
{
    if (off >= wl->len || wl->seen[off]) return;
    if (wl->tail >= wl->cap) return;
    wl->seen[off] = 1;
    wl->items[wl->tail++] = off;
}

/* Return 1 if the decoded instruction bytes terminate linear fall-through. */
static int is_cfg_terminator(const uint8_t *raw, int n, int ti_macros)
{
    uint8_t op = raw[0];
    if (n <= 0) return 1;
    if (op == 0xC3u || op == 0x18u || op == 0xC9u || op == 0xE9u) {
        return 1; /* jp nn, jr d, ret, jp (hl) */
    }
    if (op == 0xCDu && ti_macros && n == 5 && raw[1] == 0x50u && raw[2] == 0x00u) {
        return 1; /* bjump(addr) */
    }
    if (op == 0xEDu && n >= 2 && (raw[1] == 0x45u || raw[1] == 0x4Du ||
                                  raw[1] == 0x55u || raw[1] == 0x5Du ||
                                  raw[1] == 0x65u || raw[1] == 0x6Du ||
                                  raw[1] == 0x75u || raw[1] == 0x7Du)) {
        return 1; /* reti / retn */
    }
    if ((op == 0xDDu || op == 0xFDu) && n >= 2 && raw[1] == 0xE9u) {
        return 1; /* jp (ix) / jp (iy) */
    }
    return 0;
}

/* Return 1 if opcode is a direct control-flow branch/call (excluding bcall/bjump). */
static int is_cfg_branch(const uint8_t *raw, int n, int ti_macros)
{
    uint8_t op = raw[0];
    if (op == 0xEFu && ti_macros) return 0; /* bcall: handled as returning OS call */
    if (op == 0xCDu && ti_macros && n == 5 && raw[1] == 0x50u && raw[2] == 0x00u) return 0; /* bjump */
    return (op == 0xC3u || op == 0x18u || op == 0x10u ||
            op == 0x20u || op == 0x28u || op == 0x30u || op == 0x38u ||
            op == 0xC2u || op == 0xCAu || op == 0xD2u || op == 0xDAu ||
            op == 0xE2u || op == 0xEAu || op == 0xF2u || op == 0xFAu ||
            op == 0xCDu ||
            op == 0xC4u || op == 0xCCu || op == 0xD4u || op == 0xDCu ||
            op == 0xE4u || op == 0xECu || op == 0xF4u || op == 0xFCu);
}

static int is_data_region(uint8_t rk)
{
    return (rk == REG_BYTE || rk == REG_WORD || rk == REG_PTR ||
            rk == REG_TEXT || rk == REG_HEADER);
}

/* Trace reachable code starting from entry point, jump-table slots, .blk code ranges,
 * and .blk ptr targets. Strictly bounded to O(len) via CfgWorklist dedup. */
static void cfg_trace_buffer(LabelMap *lm, const uint8_t *data, size_t len,
                             uint16_t org, const Ti84SymTable *syms,
                             const DisasmConfig *cfg,
                             uint8_t *region_kind,
                             uint8_t *is_code_start,
                             uint8_t *is_code_byte,
                             size_t entry_off,
                             size_t extra_seed,
                             int has_extra_seed)
{
    SliceReadCtx ctx = { data, len, org };
    CfgWorklist wl;
    size_t i;

    if (cfg_wl_init(&wl, len) != 0) return;

    /* 1. Seed entry point (post-header for .8xk page 0, $9D95 for .8xp, or --org). */
    if (entry_off < len && !is_data_region(region_kind[entry_off])) {
        cfg_wl_push(&wl, entry_off);
    }
    if (has_extra_seed && extra_seed < len && !is_data_region(region_kind[extra_seed])) {
        cfg_wl_push(&wl, extra_seed);
    }

    /* For .8xk Flash Apps, seed contiguous leading `jp $XXXX` jump-table slots at entry. */
    if (cfg->input_kind == INPUT_8XK && entry_off > 0) {
        size_t jt = entry_off;
        while (jt + 3u <= len && data[jt] == 0xC3u && !is_data_region(region_kind[jt])) {
            uint16_t tgt = (uint16_t)(data[jt + 1u] | ((uint16_t)data[jt + 2u] << 8));
            size_t toff = 0;
            if (!addr_in_range(tgt, org, len, &toff)) break;
            cfg_wl_push(&wl, jt);
            jt += 3u;
        }
    }

    /* 2. Seed all .blk `code` starts and in-range `ptr` targets. */
    if (cfg->blks) {
        for (i = 0; i < cfg->blks->count; i++) {
            const BlkEntry *be = &cfg->blks->items[i];
            size_t so = 0, eo = 0, off;
            if (addr_in_range(be->start, org, len, &so)) {
                if (be->kind == REG_CODE) {
                    cfg_wl_push(&wl, so);
                } else if (be->kind == REG_PTR) {
                    if (!addr_in_range(be->end, org, len, &eo)) eo = len - 1u;
                    for (off = so; off + 1u <= eo; off += 2u) {
                        uint16_t ptr_val = (uint16_t)(data[off] | ((uint16_t)data[off + 1u] << 8));
                        size_t toff = 0;
                        if (addr_in_range(ptr_val, org, len, &toff)) {
                            lm->is_referenced[toff] = 1;
                            if (lm->show_xref) {
                                label_map_add_xref(lm, toff, (uint16_t)(org + (uint16_t)off));
                            }
                            if (!is_data_region(region_kind[toff])) {
                                cfg_wl_push(&wl, toff);
                            }
                        }
                    }
                }
            }
        }
    }

    /* 3. Drain worklist with bounded per-offset linear fall-through. */
    while (wl.head < wl.tail) {
        size_t off = wl.items[wl.head++];
        while (off < len) {
            uint16_t pc = (uint16_t)(org + (uint16_t)off);
            Ti84DisasmOpts opts;
            char mnem[96];
            uint8_t raw[6];
            int n;
            size_t k;

            if (is_data_region(region_kind[off])) break;
            if (is_code_start[off]) break;

            memset(&opts, 0, sizeof(opts));
            opts.ti_macros = cfg->ti_macros;
            opts.spasm_safe = cfg->spasm_mode;

            n = ti84_z80_disasm_ex(pc, read_slice_byte, &ctx, syms, &opts,
                                   mnem, sizeof(mnem), NULL, 0, raw);
            if (off + (size_t)n > len) break;

            is_code_start[off] = 1;
            lm->is_insn_boundary[off] = 1;
            for (k = 0; k < (size_t)n; k++) {
                is_code_byte[off + k] = 1;
            }

            if (opts.ref_has_target) {
                size_t toff = 0;
                if (addr_in_range(opts.ref_target, org, len, &toff)) {
                    lm->is_referenced[toff] = 1;
                    if (lm->show_xref) {
                        label_map_add_xref(lm, toff, pc);
                    }
                    if (is_cfg_branch(raw, n, cfg->ti_macros) && !is_data_region(region_kind[toff])) {
                        cfg_wl_push(&wl, toff);
                    }
                }
            }

            if (is_cfg_terminator(raw, n, cfg->ti_macros)) {
                break;
            }
            off += (size_t)n;
        }
    }

    cfg_wl_free(&wl);
}

/* Pass 1 (linear mode): walk the buffer to record instruction boundaries and in-range targets. */
static void label_map_scan(LabelMap *lm, const uint8_t *data, size_t len,
                           uint16_t org, const Ti84SymTable *syms, const DisasmConfig *cfg,
                           const uint8_t *region_kind, size_t hdr_end)
{
    SliceReadCtx ctx = { data, len, org };
    size_t off = hdr_end;

    while (off < len) {
        uint16_t pc = (uint16_t)(org + (uint16_t)off);
        Ti84DisasmOpts opts;
        char mnem[96];
        int n;

        if (region_kind && is_data_region(region_kind[off])) {
            if (region_kind[off] == REG_PTR && off + 1u < len &&
                region_kind[off + 1u] == REG_PTR) {
                uint16_t ptr_val = (uint16_t)(data[off] | ((uint16_t)data[off + 1u] << 8));
                size_t toff = 0;
                if (addr_in_range(ptr_val, org, len, &toff)) {
                    lm->is_referenced[toff] = 1;
                    if (lm->show_xref) label_map_add_xref(lm, toff, pc);
                }
                off += 2u;
                continue;
            }
            off++;
            continue;
        }

        memset(&opts, 0, sizeof(opts));
        opts.ti_macros = cfg->ti_macros;
        opts.spasm_safe = cfg->spasm_mode;

        n = ti84_z80_disasm_ex(pc, read_slice_byte, &ctx, syms, &opts,
                               mnem, sizeof(mnem), NULL, 0, NULL);
        if (off + (size_t)n > len) {
            off++;
            continue;
        }
        lm->is_insn_boundary[off] = 1;
        if (opts.ref_has_target) {
            size_t toff = 0;
            if (addr_in_range(opts.ref_target, org, len, &toff)) {
                lm->is_referenced[toff] = 1;
                if (lm->show_xref) {
                    label_map_add_xref(lm, toff, pc);
                }
            }
        }
        off += (size_t)n;
    }
}

/* Pass 2 callback: substitute a safe user symbol or L_XXXX for referenced instruction/data starts.
 * Returns NULL for mid-instruction targets so raw hex is kept and spasm never errors. */
static const char *label_map_resolve(uint16_t addr, void *ctx)
{
    LabelMap *lm = (LabelMap *)ctx;
    size_t toff = 0;
    const char *user_sym;

    if (!lm || !addr_in_range(addr, lm->org, lm->len, &toff)) {
        return NULL;
    }
    if (!lm->is_insn_boundary[toff] || !lm->is_referenced[toff]) {
        return NULL;
    }
    if (lm->syms) {
        user_sym = ti84_symtab_find_addr_user(lm->syms, addr);
        if (user_sym && (!lm->spasm_mode || !ti84_symtab_is_inc_name(lm->syms, user_sym))) {
            return user_sym;
        }
    }
    {
        char *buf = lm->label_buf[lm->label_buf_idx & 3];
        lm->label_buf_idx++;
        snprintf(buf, sizeof(lm->label_buf[0]), "L_%04X", (unsigned)addr);
        return buf;
    }
}

static void emit_xref_comment(FILE *out, const LabelMap *lm, size_t off)
{
    const XrefList *xl;
    size_t i, limit;
    if (!lm->show_xref || !lm->xrefs || off >= lm->len) {
        return;
    }
    xl = &lm->xrefs[off];
    if (xl->count == 0) {
        return;
    }
    limit = (xl->count < MAX_XREF_DISPLAY) ? xl->count : MAX_XREF_DISPLAY;
    fprintf(out, "; XREF: ");
    for (i = 0; i < limit; i++) {
        fprintf(out, "%s$%04X", i > 0 ? ", " : "", (unsigned)xl->callers[i]);
    }
    if (xl->count > MAX_XREF_DISPLAY) {
        fprintf(out, " (+%zu more)", xl->count - MAX_XREF_DISPLAY);
    }
    fputc('\n', out);
}

/* ---------- Data / String Emitters ---------- */

static int is_printable_ascii(uint8_t b)
{
    return (b >= 0x20u && b <= 0x7Eu);
}

/* Detect a conservative null-terminated printable ASCII string run (>= 4 chars)
 * starting at `off`, ending before `limit` (region or next referenced label).
 * Returns total bytes including the trailing 0x00, or 0 if not a string. */
static size_t detect_ascii_string(const uint8_t *data, size_t off, size_t limit)
{
    size_t i = off;
    while (i < limit && is_printable_ascii(data[i])) {
        i++;
    }
    if (i - off >= 4u && i < limit && data[i] == 0x00u) {
        return (i - off) + 1u;
    }
    return 0;
}

/* Emit bytes [off, off+count) as .db string literals + hex bytes for non-printables.
 * Splits out '"' ($22) and '\\' ($5C) so spasm-ng never misinterprets escape sequences. */
static void emit_text_run(FILE *out, const uint8_t *data, size_t off, size_t count,
                          uint16_t org, int page_num, int spasm_mode)
{
    size_t pos = 0;
    while (pos < count) {
        uint16_t pc = (uint16_t)(org + (uint16_t)(off + pos));
        char line[128];
        size_t lpos = 0;
        int need_comma = 0;
        int in_quote = 0;

        line[0] = '\0';
        while (pos < count && lpos + 8u < sizeof(line)) {
            uint8_t b = data[off + pos];
            if (is_printable_ascii(b) && b != '"' && b != '\\') {
                if (!in_quote) {
                    if (need_comma && lpos + 2u < sizeof(line)) line[lpos++] = ',';
                    line[lpos++] = '"';
                    in_quote = 1;
                }
                line[lpos++] = (char)b;
                line[lpos] = '\0';
                need_comma = 1;
            } else {
                int n;
                if (in_quote) {
                    line[lpos++] = '"';
                    in_quote = 0;
                }
                n = snprintf(line + lpos, sizeof(line) - lpos,
                             "%s$%02X", need_comma ? "," : "", (unsigned)b);
                if (n > 0 && (size_t)n < sizeof(line) - lpos) {
                    lpos += (size_t)n;
                }
                need_comma = 1;
            }
            pos++;
            if (lpos >= 56u) break;
        }
        if (in_quote && lpos + 1u < sizeof(line)) {
            line[lpos++] = '"';
            line[lpos] = '\0';
        }

        if (spasm_mode) {
            if (page_num >= 0) {
                fprintf(out, "    .db %-24s ; %02X:%04X\n", line, page_num, (unsigned)pc);
            } else {
                fprintf(out, "    .db %-24s ; %04X\n", line, (unsigned)pc);
            }
        } else if (page_num >= 0) {
            fprintf(out, "  %02X:%04X: .db %s\n", page_num, (unsigned)pc, line);
        } else {
            fprintf(out, "  %04X: .db %s\n", (unsigned)pc, line);
        }
    }
}

static void emit_label_if_needed(FILE *out, size_t off, uint16_t pc,
                                 const Ti84SymTable *syms, const LabelMap *lm,
                                 int have_lm, const DisasmConfig *cfg,
                                 int *emitted_label)
{
    if (have_lm && cfg->show_xref && lm->is_referenced[off] && lm->is_insn_boundary[off]) {
        emit_xref_comment(out, lm, off);
    }

    if (cfg->spasm_mode) {
        const char *user_sym = syms ? ti84_symtab_find_addr_user(syms, pc) : NULL;
        const char *any_sym = syms ? ti84_symtab_find_addr(syms, pc, 0) : NULL;
        int need_ref_label = (have_lm && lm->is_referenced[off] && lm->is_insn_boundary[off]);
        if (user_sym && (!syms || !ti84_symtab_is_inc_name(syms, user_sym))) {
            fprintf(out, "%s:\n", user_sym);
            *emitted_label = 1;
        } else if (need_ref_label) {
            fprintf(out, "L_%04X:\n", (unsigned)pc);
            *emitted_label = 1;
        }
        /* Never emit a bare label that redefines an equate from --inc. */
        if (!*emitted_label && any_sym) {
            fprintf(out, "; %s\n", any_sym);
        }
    } else {
        const char *sym = syms ? ti84_symtab_find_addr(syms, pc, 0) : NULL;
        int need_ref_label = (have_lm && lm->is_referenced[off] && lm->is_insn_boundary[off]);
        if (sym) {
            fprintf(out, "%s:\n", sym);
            if (need_ref_label && (!syms || !ti84_symtab_find_addr_user(syms, pc))) {
                fprintf(out, "L_%04X:\n", (unsigned)pc);
            }
        } else if (need_ref_label) {
            fprintf(out, "L_%04X:\n", (unsigned)pc);
        }
    }
}

/* ---------- Buffer Disassembly Printer ---------- */

static void disasm_buffer(FILE *out, const uint8_t *data, size_t len, uint16_t org,
                          int page_num, const Ti84SymTable *syms, const BcallTable *bt,
                          const DisasmConfig *cfg)
{
    SliceReadCtx ctx = { data, len, org };
    LabelMap lm;
    int have_lm = 0;
    uint8_t *region_kind = NULL;
    uint8_t *is_code_start = NULL;
    uint8_t *is_code_byte = NULL;
    size_t hdr_end = 0;
    size_t extra_seed = 0;
    int has_extra_seed = 0;
    int use_ram_eq = (cfg->spasm_mode || cfg->use_cfg || (cfg->blks && cfg->blks->count > 0));
    size_t off = 0;

    if (len == 0) return;

    region_kind = (uint8_t *)calloc(len, 1);
    is_code_start = (uint8_t *)calloc(len, 1);
    is_code_byte = (uint8_t *)calloc(len, 1);
    if (!region_kind || !is_code_start || !is_code_byte) {
        free(region_kind);
        free(is_code_start);
        free(is_code_byte);
        return;
    }

    /* 1. Automatic .8xk page-0 Flash App header TLV framing. */
    if (cfg->input_kind == INPUT_8XK && page_num == 0) {
        hdr_end = find_8xk_header_end(data, len);
        if (hdr_end > 0) {
            size_t k;
            for (k = 0; k < hdr_end; k++) {
                region_kind[k] = REG_HEADER;
            }
        }
    } else if (cfg->input_kind == INPUT_8XP && cfg->use_cfg) {
        mark_8xp_shell_stub(region_kind, data, len, &extra_seed, &has_extra_seed);
    }

    /* 2. Apply .blk control file regions (always override heuristics and --cfg). */
    if (cfg->blks) {
        size_t i;
        for (i = 0; i < cfg->blks->count; i++) {
            const BlkEntry *be = &cfg->blks->items[i];
            uint32_t buf_start = (uint32_t)org;
            uint32_t buf_end = (uint32_t)org + (uint32_t)len;
            uint32_t s = (uint32_t)be->start;
            uint32_t e = (uint32_t)be->end + 1u; /* convert inclusive -> half-open */
            if (e <= buf_start || s >= buf_end) continue;
            if (s < buf_start) s = buf_start;
            if (e > buf_end) e = buf_end;
            {
                size_t k;
                for (k = (size_t)(s - buf_start); k < (size_t)(e - buf_start); k++) {
                    region_kind[k] = (uint8_t)be->kind;
                }
            }
        }
    }

    /* 3. Build LabelMap via bounded CFG tracing (--cfg) or linear scan (--labels/--spasm). */
    memset(&lm, 0, sizeof(lm));
    if (cfg->use_labels || cfg->use_cfg) {
        if (label_map_init(&lm, org, len, syms, cfg->spasm_mode, cfg->show_xref) == 0) {
            have_lm = 1;
            if (cfg->use_cfg) {
                cfg_trace_buffer(&lm, data, len, org, syms, cfg,
                                 region_kind, is_code_start, is_code_byte,
                                 hdr_end, extra_seed, has_extra_seed);
                /* Allow labels at any non-mid-instruction, non-header data offset referenced by code/ptr. */
                {
                    size_t k;
                    for (k = 0; k < len; k++) {
                        if (lm.is_referenced[k] && !is_code_byte[k] && region_kind[k] != REG_HEADER) {
                            lm.is_insn_boundary[k] = 1;
                        }
                    }
                }
            } else {
                label_map_scan(&lm, data, len, org, syms, cfg, region_kind, hdr_end);
                /* Allow labels at referenced offsets inside explicit .blk data regions (not framed headers). */
                {
                    size_t k;
                    for (k = 0; k < len; k++) {
                        if (lm.is_referenced[k] && is_data_region(region_kind[k]) &&
                            region_kind[k] != REG_HEADER) {
                            lm.is_insn_boundary[k] = 1;
                        }
                    }
                }
            }
        }
    }

    /* 4. Emit formatted Flash App header if present and not overridden by .blk. */
    if (hdr_end > 0) {
        int any_override = 0;
        size_t k;
        for (k = 0; k < hdr_end; k++) {
            if (region_kind[k] != REG_HEADER) {
                any_override = 1;
                break;
            }
        }
        if (!any_override) {
            emit_8xk_header(out, data, hdr_end, org, page_num, cfg->spasm_mode);
            off = hdr_end;
        }
    }

    /* 5. Emit code and data regions in address order. */
    while (off < len) {
        uint16_t pc = (uint16_t)(org + (uint16_t)off);
        int emitted_label = 0;
        uint8_t rk = region_kind[off];

        /* Emit bcall entry-point banners if disassembling a ROM page */
        if (bt && page_num >= 0) {
            size_t bi;
            for (bi = 0; bi < bt->count; bi++) {
                if (bt->entries[bi].target_page == (uint8_t)page_num &&
                    bt->entries[bi].target_addr == pc) {
                    if (bt->entries[bi].name) {
                        fprintf(out, "\n; === bcall(%s) [$%04X] ===\n",
                                bt->entries[bi].name,
                                (unsigned)bt->entries[bi].bcall_id);
                        if (cfg->spasm_mode && syms &&
                            ti84_symtab_is_inc_name(syms, bt->entries[bi].name)) {
                            fprintf(out, "bcall_%04X:\n", (unsigned)bt->entries[bi].bcall_id);
                        } else {
                            fprintf(out, "%s:\n", bt->entries[bi].name);
                        }
                    } else {
                        fprintf(out, "\n; === bcall($%04X) ===\nbcall_%04X:\n",
                                (unsigned)bt->entries[bi].bcall_id,
                                (unsigned)bt->entries[bi].bcall_id);
                    }
                    emitted_label = 1;
                }
            }
        }

        emit_label_if_needed(out, off, pc, syms, &lm, have_lm, cfg, &emitted_label);

        /* Determine whether this offset should be emitted as data or code. */
        {
            int emit_as_code = 0;
            if (rk == REG_CODE) {
                emit_as_code = 1;
            } else if (is_data_region(rk)) {
                emit_as_code = 0;
            } else if (cfg->use_cfg) {
                emit_as_code = is_code_start[off] ? 1 : 0;
            } else {
                emit_as_code = 1;
            }

            if (!emit_as_code) {
                size_t limit = off + 1u;
                /* Extend contiguous run with the same kind/state, stopping at any referenced label. */
                while (limit < len && region_kind[limit] == rk) {
                    if (cfg->use_cfg && rk == REG_AUTO && is_code_start[limit]) break;
                    if (have_lm && lm.is_referenced[limit] && lm.is_insn_boundary[limit]) break;
                    if (syms && ti84_symtab_find_addr_user(syms, (uint16_t)(org + (uint16_t)limit))) break;
                    limit++;
                }

                if (rk == REG_WORD || rk == REG_PTR) {
                    while (off + 1u < limit) {
                        uint16_t w = (uint16_t)(data[off] | ((uint16_t)data[off + 1u] << 8));
                        uint16_t wpc = (uint16_t)(org + (uint16_t)off);
                        const char *lbl = NULL;
                        if (rk == REG_PTR && have_lm) {
                            lbl = label_map_resolve(w, &lm);
                        }
                        if (lbl) {
                            if (cfg->spasm_mode) {
                                fprintf(out, "    .dw %-24s ; %04X: %02X %02X\n",
                                        lbl, (unsigned)wpc, (unsigned)data[off], (unsigned)data[off + 1u]);
                            } else {
                                fprintf(out, "  %04X: .dw %s\n", (unsigned)wpc, lbl);
                            }
                        } else if (cfg->spasm_mode) {
                            fprintf(out, "    .dw $%04X                    ; %04X: %02X %02X\n",
                                    (unsigned)w, (unsigned)wpc, (unsigned)data[off], (unsigned)data[off + 1u]);
                        } else {
                            fprintf(out, "  %04X: .dw $%04X\n", (unsigned)wpc, (unsigned)w);
                        }
                        off += 2u;
                        if (off < limit && have_lm && lm.is_referenced[off]) break;
                    }
                    if (off < limit) {
                        emit_db_line(out, data, off, 1u, (uint16_t)(org + (uint16_t)off),
                                     page_num, cfg->spasm_mode, NULL);
                        off++;
                    }
                    continue;
                }

                if (rk == REG_TEXT) {
                    emit_text_run(out, data, off, limit - off, org, page_num, cfg->spasm_mode);
                    off = limit;
                    continue;
                }

                /* REG_BYTE, REG_HEADER, or unreached REG_AUTO bytes. */
                if (cfg->use_strings && rk == REG_AUTO) {
                    size_t slen = detect_ascii_string(data, off, limit);
                    if (slen > 0) {
                        emit_text_run(out, data, off, slen, org, page_num, cfg->spasm_mode);
                        off += slen;
                        continue;
                    }
                }
                {
                    size_t chunk = (limit - off > 8u) ? 8u : (limit - off);
                    emit_db_line(out, data, off, chunk, pc, page_num, cfg->spasm_mode, NULL);
                    off += chunk;
                }
                continue;
            }
        }

        /* Emit one Z80 instruction. */
        {
            Ti84DisasmOpts opts;
            char mnem[96], cmt[96], hex[24];
            uint8_t raw[6];
            int n;

            memset(&opts, 0, sizeof(opts));
            opts.ti_macros = cfg->ti_macros;
            opts.spasm_safe = cfg->spasm_mode;
            opts.use_ram_equates = use_ram_eq;
            if (have_lm) {
                opts.resolve_label = label_map_resolve;
                opts.resolve_label_ctx = &lm;
            }

            n = ti84_z80_disasm_ex(pc, read_slice_byte, &ctx, syms, &opts,
                                   mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
            if (off + (size_t)n > len) {
                emit_db_line(out, data, off, 1u, pc, page_num, cfg->spasm_mode, NULL);
                off++;
                continue;
            }
            format_hex_bytes(raw, n, hex, sizeof(hex));
            if (cfg->spasm_mode) {
                if (page_num >= 0) {
                    fprintf(out, "    %-24s ; %02X:%04X: %s%s%s\n",
                            mnem, page_num, (unsigned)pc, hex,
                            cmt[0] ? " ; " : "", cmt);
                } else {
                    fprintf(out, "    %-24s ; %04X: %s%s%s\n",
                            mnem, (unsigned)pc, hex,
                            cmt[0] ? " ; " : "", cmt);
                }
            } else if (page_num >= 0) {
                fprintf(out, "  %02X:%04X: %-14s %-24s%s%s\n",
                        page_num, (unsigned)pc, hex, mnem,
                        cmt[0] ? " ; " : "", cmt);
            } else {
                fprintf(out, "  %04X: %-14s %-24s%s%s\n",
                        (unsigned)pc, hex, mnem,
                        cmt[0] ? " ; " : "", cmt);
            }
            off += (size_t)n;
        }
    }

    free(region_kind);
    free(is_code_start);
    free(is_code_byte);
    if (have_lm) {
        label_map_free(&lm);
    }
}

/* ---------- .8xp & .8xk Parsing ---------- */

static int parse_hex_byte_pair(const char *p)
{
    int hi, lo;
    if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) {
        return -1;
    }
    hi = isdigit((unsigned char)p[0]) ? p[0] - '0' : (toupper((unsigned char)p[0]) - 'A' + 10);
    lo = isdigit((unsigned char)p[1]) ? p[1] - '0' : (toupper((unsigned char)p[1]) - 'A' + 10);
    return (hi << 4) | lo;
}

static int disasm_8xp(FILE *out, const uint8_t *buf, size_t len,
                      int has_org, uint16_t org_override,
                      const Ti84SymTable *syms, const DisasmConfig *cfg)
{
    size_t pos;
    uint16_t var_data_len;
    const uint8_t *payload;
    size_t payload_len;
    uint16_t org = has_org ? org_override : 0x9D95u;
    char vname[9];

    if (len < 72 || memcmp(buf, "**TI83F*", 8) != 0) {
        fprintf(stderr, "ti84dis: invalid .8xp header\n");
        return 1;
    }
    /* Standard single-variable .8xp (TI-83F) layout:
     * 0..52:  53-byte file signature + comment
     * 53..54: data section length
     * 55..56: entry header length (0x000D or 0x000B)
     * 57..58: var data length
     * 59:     type ID (5=prog, 6=prot prog)
     * 60..67: 8-char program name
     * 68..69: version and flag (only if entry header length == 0x000D)
     * next 2 bytes: var data length copy (offset 70 if 0x000D, 68 if 0x000B)
     * next 2 bytes: program token length (inside var data)
     * followed by program bytes
     */
    {
        uint16_t hdr_len = (uint16_t)(buf[55] | ((uint16_t)buf[56] << 8));
        size_t name_off = 60u;
        memcpy(vname, buf + name_off, 8);
        vname[8] = '\0';
        pos = (hdr_len == 0x000Du) ? 70u : 68u;
    }
    if (pos + 4 > len) {
        fprintf(stderr, "ti84dis: truncated .8xp variable entry\n");
        return 1;
    }
    var_data_len = (uint16_t)(buf[pos] | ((uint16_t)buf[pos + 1] << 8));
    pos += 2;
    if (pos + var_data_len > len || var_data_len < 2) {
        fprintf(stderr, "ti84dis: truncated .8xp payload\n");
        return 1;
    }
    /* Skip 2-byte program length prefix inside var data */
    payload = buf + pos + 2;
    payload_len = (size_t)var_data_len - 2u;

    fprintf(out, "; TI-83+/84+ .8xp Program: %s (%zu bytes)\n", vname, payload_len);
    if (payload_len >= 2 && payload[0] == 0xBB && payload[1] == 0x6D) {
        fprintf(out, "; Type: AsmPrgm (BB 6D prefix stripped), org=$%04X\n\n", (unsigned)org);
        payload += 2;
        payload_len -= 2;
    } else {
        fprintf(out, "; Warning: no BB 6D AsmPrgm header; disassembling raw bytes at org=$%04X\n\n",
                (unsigned)org);
    }

    emit_spasm_preamble(out, org, cfg);
    disasm_buffer(out, payload, payload_len, org, -1, syms, NULL, cfg);
    return 0;
}

static int disasm_8xk(FILE *out, const uint8_t *buf, size_t len,
                      int has_org, uint16_t org_override,
                      const Ti84SymTable *syms, const DisasmConfig *cfg)
{
    uint8_t *pages[64];
    size_t page_max[64];
    int n_pages_used = 0;
    uint32_t cur_page = 0;
    const char *p = (const char *)buf;
    const char *end = p + len;
    uint16_t org = has_org ? org_override : 0x4000u;
    int emitted_preamble = 0;
    int pg;

    memset(pages, 0, sizeof(pages));
    memset(page_max, 0, sizeof(page_max));

    /* Find first Intel HEX record ':' after **TIFL** header */
    while (p < end) {
        int rec_len, hi, lo, rec_type;
        uint16_t addr;
        int k;

        while (p < end && *p != ':') p++;
        if (p >= end) break;
        p++; /* skip ':' */
        if (p + 8 > end) break;

        rec_len = parse_hex_byte_pair(p);
        hi = parse_hex_byte_pair(p + 2);
        lo = parse_hex_byte_pair(p + 4);
        rec_type = parse_hex_byte_pair(p + 6);
        if (rec_len < 0 || hi < 0 || lo < 0 || rec_type < 0) {
            continue;
        }
        p += 8;
        if (p + (size_t)rec_len * 2u + 2u > end) break;
        addr = (uint16_t)(((uint16_t)hi << 8) | (uint16_t)lo);

        if (rec_type == 0x01) {
            break; /* EOF */
        } else if (rec_type == 0x02 && rec_len == 2) {
            int p_hi = parse_hex_byte_pair(p);
            int p_lo = parse_hex_byte_pair(p + 2);
            if (p_hi >= 0 && p_lo >= 0) {
                cur_page = (uint32_t)(((uint32_t)p_hi << 8) | (uint32_t)p_lo);
            }
        } else if (rec_type == 0x00 && cur_page < 64) {
            if (!pages[cur_page]) {
                pages[cur_page] = (uint8_t *)malloc(PAGE_SIZE);
                if (!pages[cur_page]) {
                    for (pg = 0; pg < 64; pg++) free(pages[pg]);
                    return 1;
                }
                memset(pages[cur_page], 0xFF, PAGE_SIZE);
                n_pages_used++;
            }
            for (k = 0; k < rec_len; k++) {
                int b = parse_hex_byte_pair(p + k * 2);
                uint32_t off = (uint32_t)(addr + (uint16_t)k);
                if (off >= 0x4000u && off < 0x8000u) {
                    off -= 0x4000u;
                }
                if (b >= 0 && off < PAGE_SIZE) {
                    pages[cur_page][off] = (uint8_t)b;
                    if (off + 1u > page_max[cur_page]) {
                        page_max[cur_page] = off + 1u;
                    }
                }
            }
        }
        p += (size_t)rec_len * 2u + 2u;
    }

    if (n_pages_used == 0) {
        fprintf(stderr, "ti84dis: no Intel HEX data records found in .8xk\n");
        return 1;
    }

    fprintf(out, "; TI-83+/84+ .8xk Flash App (%d page(s))\n", n_pages_used);
    for (pg = 0; pg < 64; pg++) {
        if (pages[pg] && page_max[pg] > 0) {
            fprintf(out, "\n; ==================== App Page %d ($%04X..$%04X) ====================\n",
                    pg, (unsigned)org, (unsigned)(org + page_max[pg] - 1u));
            if (!emitted_preamble) {
                emit_spasm_preamble(out, org, cfg);
                emitted_preamble = 1;
            } else if (cfg->spasm_mode) {
                fprintf(out, ".org $%04X\n\n", (unsigned)org);
            }
            disasm_buffer(out, pages[pg], page_max[pg], org, pg, syms, NULL, cfg);
        }
        free(pages[pg]);
    }
    return 0;
}

static int is_page_erased(const uint8_t *pg)
{
    size_t i;
    for (i = 0; i < PAGE_SIZE; i++) {
        if (pg[i] != 0xFF) return 0;
    }
    return 1;
}

static int disasm_rom_full(const char *rom_path, const char *out_dir,
                           const Ti84SymTable *syms, const DisasmConfig *cfg)
{
    size_t rom_len = 0;
    uint8_t *rom = read_entire_file(rom_path, &rom_len);
    size_t num_pages;
    BcallTable bt;
    size_t p;
    size_t written_pages = 0;
    size_t named_bcalls = 0;
    char path_buf[512];
    FILE *idx_fp;

    if (!rom) {
        fprintf(stderr, "ti84dis: cannot read ROM '%s': %s\n", rom_path, strerror(errno));
        return 1;
    }
    if (rom_len < PAGE_SIZE || (rom_len % PAGE_SIZE) != 0) {
        fprintf(stderr, "ti84dis: ROM size %zu is not a multiple of 16 KiB\n", rom_len);
        free(rom);
        return 1;
    }
    if (make_dir_if_needed(out_dir) != 0) {
        fprintf(stderr, "ti84dis: cannot create output directory '%s': %s\n",
                out_dir, strerror(errno));
        free(rom);
        return 1;
    }

    num_pages = rom_len / PAGE_SIZE;
    bcall_table_init(&bt);
    parse_rom_bcall_table(rom, rom_len, syms, &bt);

    /* Write bcall_table.txt */
    snprintf(path_buf, sizeof(path_buf), "%s/bcall_table.txt", out_dir);
    {
        FILE *bfp = fopen(path_buf, "w");
        if (bfp) {
            size_t i;
            fprintf(bfp, "# TI-OS bcall Jump Table (source page $%02X, %zu entries)\n",
                    bt.table_page >= 0 ? bt.table_page : 0, bt.count);
            fprintf(bfp, "# ID     Target     Name\n");
            for (i = 0; i < bt.count; i++) {
                if (bt.entries[i].name) named_bcalls++;
                fprintf(bfp, "$%04X  %02X:%04X  %s\n",
                        (unsigned)bt.entries[i].bcall_id,
                        (unsigned)bt.entries[i].target_page,
                        (unsigned)bt.entries[i].target_addr,
                        bt.entries[i].name ? bt.entries[i].name : "");
            }
            fclose(bfp);
        }
    }

    /* Disassemble each non-erased page */
    for (p = 0; p < num_pages; p++) {
        const uint8_t *pg = rom + p * PAGE_SIZE;
        uint16_t org = (p == 0) ? 0x0000u : 0x4000u;
        FILE *pfp;

        if (is_page_erased(pg)) {
            continue;
        }
        snprintf(path_buf, sizeof(path_buf), "%s/page_%02X.asm", out_dir, (unsigned)p);
        pfp = fopen(path_buf, "w");
        if (!pfp) {
            fprintf(stderr, "ti84dis: cannot write '%s': %s\n", path_buf, strerror(errno));
            bcall_table_free(&bt);
            free(rom);
            return 1;
        }
        fprintf(pfp, "; TI-83+/84+ ROM Page $%02X (org=$%04X, 16384 bytes)\n",
                (unsigned)p, (unsigned)org);
        if ((int)p == bt.table_page) {
            fprintf(pfp, "; Note: This page contains the TI-OS bcall jump table (see bcall_table.txt)\n");
        }
        fputc('\n', pfp);
        emit_spasm_preamble(pfp, org, cfg);
        disasm_buffer(pfp, pg, PAGE_SIZE, org, (int)p, syms, &bt, cfg);
        fclose(pfp);
        written_pages++;
    }

    /* Write INDEX.md */
    snprintf(path_buf, sizeof(path_buf), "%s/INDEX.md", out_dir);
    idx_fp = fopen(path_buf, "w");
    if (idx_fp) {
        fprintf(idx_fp, "# TI-OS ROM Disassembly Index\n\n");
        fprintf(idx_fp, "- **ROM size:** %zu bytes (%zu Flash pages)\n", rom_len, num_pages);
        fprintf(idx_fp, "- **Non-empty pages disassembled:** %zu\n", written_pages);
        if (bt.table_page >= 0) {
            fprintf(idx_fp, "- **bcall jump table:** Page `$%02X` (`%zu` entries, `%zu` matched to `--inc` names; see `./bcall_table.txt`)\n",
                    bt.table_page, bt.count, named_bcalls);
        }
        fprintf(idx_fp, "\n## Pages\n\n");
        for (p = 0; p < num_pages; p++) {
            const uint8_t *pg = rom + p * PAGE_SIZE;
            if (is_page_erased(pg)) {
                fprintf(idx_fp, "- Page `$%02X`: *(erased / 0xFF)*\n", (unsigned)p);
            } else {
                const char *note = "";
                if (p == 0) note = " — Boot/OS fixed bank 0 (`$0000..$3FFF`)";
                else if ((int)p == bt.table_page) note = " — TI-OS `bcall` jump table";
                else if (p == num_pages - 1) note = " — Boot code";
                fprintf(idx_fp, "- Page `$%02X`: `page_%02X.asm`%s\n",
                        (unsigned)p, (unsigned)p, note);
            }
        }
        fclose(idx_fp);
    }

    printf("Disassembled %zu/%zu ROM pages into %s (%zu bcalls, %zu named)\n",
           written_pages, num_pages, out_dir, bt.count, named_bcalls);

    bcall_table_free(&bt);
    free(rom);
    return 0;
}

static int disasm_rom_single_page(const char *rom_path, uint32_t page, FILE *out,
                                  const Ti84SymTable *syms, const DisasmConfig *cfg)
{
    size_t rom_len = 0;
    uint8_t *rom = read_entire_file(rom_path, &rom_len);
    size_t num_pages;
    BcallTable bt;
    uint16_t org;

    if (!rom) {
        fprintf(stderr, "ti84dis: cannot read ROM '%s': %s\n", rom_path, strerror(errno));
        return 1;
    }
    num_pages = rom_len / PAGE_SIZE;
    if (page >= num_pages) {
        fprintf(stderr, "ti84dis: page $%02X out of range (ROM has %zu pages)\n",
                (unsigned)page, num_pages);
        free(rom);
        return 1;
    }
    bcall_table_init(&bt);
    parse_rom_bcall_table(rom, rom_len, syms, &bt);
    org = (page == 0) ? 0x0000u : 0x4000u;
    fprintf(out, "; TI-83+/84+ ROM Page $%02X (org=$%04X)\n\n", (unsigned)page, (unsigned)org);
    emit_spasm_preamble(out, org, cfg);
    disasm_buffer(out, rom + (size_t)page * PAGE_SIZE, PAGE_SIZE, org, (int)page,
                  syms, &bt, cfg);
    bcall_table_free(&bt);
    free(rom);
    return 0;
}

int main(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *rom_path = NULL;
    const char *out_path = NULL;
    const char *blk_path = NULL;
    const char *sym_files[MAX_SYM_FILES];
    const char *inc_paths[MAX_SYM_FILES];
    int n_sym_files = 0;
    int n_inc_paths = 0;
    int has_org = 0;
    uint16_t org_override = 0;
    int has_page = 0;
    uint32_t single_page = 0;
    DisasmConfig cfg;
    Ti84SymTable syms;
    BlkList blks;
    int i;
    int rc = 0;

    memset(&cfg, 0, sizeof(cfg));
    memset(&blks, 0, sizeof(blks));
    cfg.ti_macros = 1;
    ti84_symtab_init(&syms);

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            puts("ti84dis " TI84DIS_VERSION);
            return 0;
        } else if (strcmp(a, "--no-macros") == 0) {
            cfg.ti_macros = 0;
        } else if (strcmp(a, "--spasm") == 0) {
            cfg.spasm_mode = 1;
            cfg.use_labels = 1;
        } else if (strcmp(a, "--labels") == 0) {
            cfg.use_labels = 1;
        } else if (strcmp(a, "--xref") == 0) {
            cfg.show_xref = 1;
        } else if (strcmp(a, "--cfg") == 0) {
            cfg.use_cfg = 1;
            cfg.use_labels = 1;
            cfg.use_strings = 1;
        } else if (strcmp(a, "--strings") == 0) {
            cfg.use_strings = 1;
        } else if (strcmp(a, "--blk") == 0 && i + 1 < argc) {
            blk_path = argv[++i];
        } else if (strcmp(a, "--rom") == 0 && i + 1 < argc) {
            rom_path = argv[++i];
        } else if (strcmp(a, "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if ((strcmp(a, "--sym") == 0 || strcmp(a, "--inc") == 0) && i + 1 < argc) {
            const char *p = argv[++i];
            if (n_sym_files >= MAX_SYM_FILES) {
                fprintf(stderr, "ti84dis: too many --sym/--inc files (max %d)\n", MAX_SYM_FILES);
                return 2;
            }
            sym_files[n_sym_files++] = p;
            if (strcmp(a, "--inc") == 0) {
                inc_paths[n_inc_paths++] = p;
            }
        } else if (strcmp(a, "--org") == 0 && i + 1 < argc) {
            uint32_t v = 0;
            if (parse_u32(argv[++i], 16, &v) != 0 || v > 0xFFFFu) {
                fprintf(stderr, "ti84dis: invalid --org address\n");
                return 2;
            }
            has_org = 1;
            org_override = (uint16_t)v;
        } else if (strcmp(a, "--page") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], 16, &single_page) != 0 || single_page >= MAX_ROM_PAGES) {
                fprintf(stderr, "ti84dis: invalid --page value\n");
                return 2;
            }
            has_page = 1;
        } else if (a[0] != '-' && !input_path) {
            input_path = a;
        } else {
            fprintf(stderr, "ti84dis: unknown option or unexpected argument: %s\n", a);
            print_usage(stderr);
            return 2;
        }
    }

    cfg.inc_paths = inc_paths;
    cfg.n_inc_paths = n_inc_paths;

    if (blk_path) {
        char err[256];
        if (blk_list_load(&blks, blk_path, err, sizeof(err)) != 0) {
            fprintf(stderr, "ti84dis: %s\n", err);
            blk_list_free(&blks);
            ti84_symtab_free(&syms);
            return 1;
        }
        cfg.blks = &blks;
    }

    for (i = 0; i < n_sym_files; i++) {
        char err[256];
        if (ti84_symtab_load_file(&syms, sym_files[i], err, sizeof(err)) < 0) {
            fprintf(stderr, "ti84dis: %s\n", err);
            blk_list_free(&blks);
            ti84_symtab_free(&syms);
            return 1;
        }
    }

    if (rom_path) {
        cfg.input_kind = INPUT_ROM;
        if (has_page) {
            FILE *out = stdout;
            if (out_path) {
                out = fopen(out_path, "w");
                if (!out) {
                    fprintf(stderr, "ti84dis: cannot open '%s': %s\n", out_path, strerror(errno));
                    blk_list_free(&blks);
                    ti84_symtab_free(&syms);
                    return 1;
                }
            }
            rc = disasm_rom_single_page(rom_path, single_page, out, &syms, &cfg);
            if (out_path) fclose(out);
        } else {
            if (!out_path) {
                fprintf(stderr, "ti84dis: --rom requires --out <dir> (or --page <hex>)\n");
                blk_list_free(&blks);
                ti84_symtab_free(&syms);
                return 2;
            }
            rc = disasm_rom_full(rom_path, out_path, &syms, &cfg);
        }
        blk_list_free(&blks);
        ti84_symtab_free(&syms);
        return rc;
    }

    if (!input_path) {
        fprintf(stderr, "ti84dis: input file or --rom is required (use --help for usage)\n");
        blk_list_free(&blks);
        ti84_symtab_free(&syms);
        return 2;
    }

    {
        size_t len = 0;
        uint8_t *buf = read_entire_file(input_path, &len);
        FILE *out = stdout;
        if (!buf) {
            fprintf(stderr, "ti84dis: cannot read '%s': %s\n", input_path, strerror(errno));
            blk_list_free(&blks);
            ti84_symtab_free(&syms);
            return 1;
        }
        if (out_path) {
            out = fopen(out_path, "w");
            if (!out) {
                fprintf(stderr, "ti84dis: cannot open '%s': %s\n", out_path, strerror(errno));
                free(buf);
                blk_list_free(&blks);
                ti84_symtab_free(&syms);
                return 1;
            }
        }

        if (len >= 8 && memcmp(buf, "**TI83F*", 8) == 0) {
            cfg.input_kind = INPUT_8XP;
            rc = disasm_8xp(out, buf, len, has_org, org_override, &syms, &cfg);
        } else if (len >= 8 && memcmp(buf, "**TIFL**", 8) == 0) {
            cfg.input_kind = INPUT_8XK;
            rc = disasm_8xk(out, buf, len, has_org, org_override, &syms, &cfg);
        } else {
            uint16_t org = has_org ? org_override : 0x0000u;
            cfg.input_kind = INPUT_RAW;
            fprintf(out, "; Raw binary (%zu bytes, org=$%04X)\n\n", len, (unsigned)org);
            emit_spasm_preamble(out, org, &cfg);
            disasm_buffer(out, buf, len, org, -1, &syms, NULL, &cfg);
            rc = 0;
        }

        if (out_path) fclose(out);
        free(buf);
    }

    blk_list_free(&blks);
    ti84_symtab_free(&syms);
    return rc;
}
