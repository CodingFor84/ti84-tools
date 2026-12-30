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

/* ---------- Buffer Disassembly Printer ---------- */

static void disasm_buffer(FILE *out, const uint8_t *data, size_t len, uint16_t org,
                          int page_num, const Ti84SymTable *syms, const BcallTable *bt,
                          int ti_macros)
{
    SliceReadCtx ctx = { data, len, org };
    size_t off = 0;

    while (off < len) {
        uint16_t pc = (uint16_t)(org + (uint16_t)off);
        char mnem[96], cmt[96], hex[24];
        uint8_t raw[6];
        int n;

        /* Emit bcall entry-point banners if disassembling a ROM page */
        if (bt && page_num >= 0) {
            size_t bi;
            for (bi = 0; bi < bt->count; bi++) {
                if (bt->entries[bi].target_page == (uint8_t)page_num &&
                    bt->entries[bi].target_addr == pc) {
                    if (bt->entries[bi].name) {
                        fprintf(out, "\n; === bcall(%s) [$%04X] ===\n%s:\n",
                                bt->entries[bi].name,
                                (unsigned)bt->entries[bi].bcall_id,
                                bt->entries[bi].name);
                    } else {
                        fprintf(out, "\n; === bcall($%04X) ===\nbcall_%04X:\n",
                                (unsigned)bt->entries[bi].bcall_id,
                                (unsigned)bt->entries[bi].bcall_id);
                    }
                }
            }
        }

        if (syms) {
            const char *sym = ti84_symtab_find_addr(syms, pc, 0);
            if (sym) {
                fprintf(out, "%s:\n", sym);
            }
        }

        /* Don't let multi-byte decode read past end of buffer */
        n = ti84_z80_disasm(pc, read_slice_byte, &ctx, syms, ti_macros,
                            mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
        if (off + (size_t)n > len) {
            /* Emit trailing truncated bytes as .db */
            fprintf(out, "  %04X: %02X             .db $%02X\n",
                    (unsigned)pc, (unsigned)data[off], (unsigned)data[off]);
            off++;
            continue;
        }
        format_hex_bytes(raw, n, hex, sizeof(hex));
        if (page_num >= 0) {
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
                      const Ti84SymTable *syms, int ti_macros)
{
    size_t pos;
    uint16_t var_data_len;
    const uint8_t *payload;
    size_t payload_len;
    uint16_t org = has_org ? org_override : 0x9D95u;
    char vname[9];

    if (len < 74 || memcmp(buf, "**TI83F*", 8) != 0) {
        fprintf(stderr, "ti84dis: invalid .8xp header\n");
        return 1;
    }
    /* Standard single-variable .8xp layout:
     * 0..54: 55-byte file header
     * 55..56: data section length
     * 57..58: entry header magic (0x000D or 0x000B)
     * 59..60: var data length
     * 61: type ID (5=prog, 6=prot prog)
     * 62..69: 8-char name
     * 70: version (if 0x000D), 71: flag (if 0x000D)
     * next 2 bytes: var data length copy
     * next 2 bytes: program token length (inside var data)
     * followed by program bytes
     */
    {
        uint16_t hdr_len = (uint16_t)(buf[57] | ((uint16_t)buf[58] << 8));
        size_t name_off = 62;
        memcpy(vname, buf + name_off, 8);
        vname[8] = '\0';
        pos = (hdr_len == 0x000Du) ? 72u : 70u;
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

    disasm_buffer(out, payload, payload_len, org, -1, syms, NULL, ti_macros);
    return 0;
}

static int disasm_8xk(FILE *out, const uint8_t *buf, size_t len,
                      int has_org, uint16_t org_override,
                      const Ti84SymTable *syms, int ti_macros)
{
    uint8_t *pages[64];
    size_t page_max[64];
    int n_pages_used = 0;
    uint32_t cur_page = 0;
    const char *p = (const char *)buf;
    const char *end = p + len;
    uint16_t org = has_org ? org_override : 0x4000u;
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
            disasm_buffer(out, pages[pg], page_max[pg], org, pg, syms, NULL, ti_macros);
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
                           const Ti84SymTable *syms, int ti_macros)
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
        disasm_buffer(pfp, pg, PAGE_SIZE, org, (int)p, syms, &bt, ti_macros);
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
                                  const Ti84SymTable *syms, int ti_macros)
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
    disasm_buffer(out, rom + (size_t)page * PAGE_SIZE, PAGE_SIZE, org, (int)page,
                  syms, &bt, ti_macros);
    bcall_table_free(&bt);
    free(rom);
    return 0;
}

int main(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *rom_path = NULL;
    const char *out_path = NULL;
    const char *sym_files[MAX_SYM_FILES];
    int n_sym_files = 0;
    int has_org = 0;
    uint16_t org_override = 0;
    int has_page = 0;
    uint32_t single_page = 0;
    int ti_macros = 1;
    Ti84SymTable syms;
    int i;
    int rc = 0;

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
            ti_macros = 0;
        } else if (strcmp(a, "--rom") == 0 && i + 1 < argc) {
            rom_path = argv[++i];
        } else if (strcmp(a, "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if ((strcmp(a, "--sym") == 0 || strcmp(a, "--inc") == 0) && i + 1 < argc) {
            if (n_sym_files >= MAX_SYM_FILES) {
                fprintf(stderr, "ti84dis: too many --sym/--inc files (max %d)\n", MAX_SYM_FILES);
                return 2;
            }
            sym_files[n_sym_files++] = argv[++i];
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

    for (i = 0; i < n_sym_files; i++) {
        char err[256];
        if (ti84_symtab_load_file(&syms, sym_files[i], err, sizeof(err)) < 0) {
            fprintf(stderr, "ti84dis: %s\n", err);
            ti84_symtab_free(&syms);
            return 1;
        }
    }

    if (rom_path) {
        if (has_page) {
            FILE *out = stdout;
            if (out_path) {
                out = fopen(out_path, "w");
                if (!out) {
                    fprintf(stderr, "ti84dis: cannot open '%s': %s\n", out_path, strerror(errno));
                    ti84_symtab_free(&syms);
                    return 1;
                }
            }
            rc = disasm_rom_single_page(rom_path, single_page, out, &syms, ti_macros);
            if (out_path) fclose(out);
        } else {
            if (!out_path) {
                fprintf(stderr, "ti84dis: --rom requires --out <dir> (or --page <hex>)\n");
                ti84_symtab_free(&syms);
                return 2;
            }
            rc = disasm_rom_full(rom_path, out_path, &syms, ti_macros);
        }
        ti84_symtab_free(&syms);
        return rc;
    }

    if (!input_path) {
        fprintf(stderr, "ti84dis: input file or --rom is required (use --help for usage)\n");
        ti84_symtab_free(&syms);
        return 2;
    }

    {
        size_t len = 0;
        uint8_t *buf = read_entire_file(input_path, &len);
        FILE *out = stdout;
        if (!buf) {
            fprintf(stderr, "ti84dis: cannot read '%s': %s\n", input_path, strerror(errno));
            ti84_symtab_free(&syms);
            return 1;
        }
        if (out_path) {
            out = fopen(out_path, "w");
            if (!out) {
                fprintf(stderr, "ti84dis: cannot open '%s': %s\n", out_path, strerror(errno));
                free(buf);
                ti84_symtab_free(&syms);
                return 1;
            }
        }

        if (len >= 8 && memcmp(buf, "**TI83F*", 8) == 0) {
            rc = disasm_8xp(out, buf, len, has_org, org_override, &syms, ti_macros);
        } else if (len >= 8 && memcmp(buf, "**TIFL**", 8) == 0) {
            rc = disasm_8xk(out, buf, len, has_org, org_override, &syms, ti_macros);
        } else {
            uint16_t org = has_org ? org_override : 0x0000u;
            fprintf(out, "; Raw binary (%zu bytes, org=$%04X)\n\n", len, (unsigned)org);
            disasm_buffer(out, buf, len, org, -1, &syms, NULL, ti_macros);
            rc = 0;
        }

        if (out_path) fclose(out);
        free(buf);
    }

    ti84_symtab_free(&syms);
    return rc;
}
