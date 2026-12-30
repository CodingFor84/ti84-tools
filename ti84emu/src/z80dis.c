#include "z80dis.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dup_str(const char *s)
{
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) {
        memcpy(p, s, n + 1);
    }
    return p;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ci_contains(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    const char *p;
    if (nlen == 0) return 1;
    for (p = haystack; *p; p++) {
        size_t i = 0;
        while (p[i] && i < nlen &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int ci_ends_with(const char *s, const char *suffix)
{
    size_t slen = strlen(s);
    size_t xlen = strlen(suffix);
    if (slen < xlen) return 0;
    return ci_eq(s + slen - xlen, suffix);
}

void ti84_symtab_init(Ti84SymTable *tab)
{
    tab->items = NULL;
    tab->count = 0;
    tab->cap = 0;
    tab->flags = NULL;
    tab->flag_count = 0;
    tab->flag_cap = 0;
    tab->flag_groups = NULL;
    tab->flag_group_count = 0;
    tab->flag_group_cap = 0;
}

void ti84_symtab_free(Ti84SymTable *tab)
{
    size_t i;
    if (!tab) return;
    for (i = 0; i < tab->count; i++) {
        free(tab->items[i].name);
    }
    free(tab->items);
    for (i = 0; i < tab->flag_count; i++) {
        free(tab->flags[i].group_name);
        free(tab->flags[i].bit_name);
    }
    free(tab->flags);
    for (i = 0; i < tab->flag_group_count; i++) {
        free(tab->flag_groups[i].group_name);
    }
    free(tab->flag_groups);
    memset(tab, 0, sizeof(*tab));
}

static void symtab_add_ex(Ti84SymTable *tab, const char *name, uint16_t addr,
                          int is_bcall, int allow_addr_lookup, int from_inc)
{
    if (!tab || !name || !name[0]) return;
    if (tab->count == tab->cap) {
        size_t ncap = tab->cap ? tab->cap * 2u : 128u;
        Ti84Symbol *nitems = (Ti84Symbol *)realloc(tab->items, ncap * sizeof(Ti84Symbol));
        if (!nitems) return;
        tab->items = nitems;
        tab->cap = ncap;
    }
    tab->items[tab->count].name = dup_str(name);
    if (!tab->items[tab->count].name) return;
    tab->items[tab->count].addr = addr;
    tab->items[tab->count].is_bcall = is_bcall ? 1 : 0;
    tab->items[tab->count].allow_addr_lookup = allow_addr_lookup ? 1 : 0;
    tab->items[tab->count].from_inc = from_inc ? 1 : 0;
    tab->count++;
}

void ti84_symtab_add(Ti84SymTable *tab, const char *name, uint16_t addr, int is_bcall)
{
    symtab_add_ex(tab, name, addr, is_bcall, 1, 0);
}

static int has_inc_ext(const char *path)
{
    size_t len;
    if (!path) return 0;
    len = strlen(path);
    return (len >= 4 && ci_eq(path + len - 4, ".inc")) ? 1 : 0;
}

static int parse_num_token(const char *tok, uint16_t *out)
{
    char buf[64];
    size_t len;
    unsigned long val = 0;
    char *end = NULL;
    int base = 10;
    const char *p = tok;

    if (!tok || !tok[0]) return -1;
    len = strlen(tok);
    if (len >= sizeof(buf)) return -1;
    memcpy(buf, tok, len + 1);

    /* Strip trailing comma/semicolon */
    while (len > 0 && (buf[len - 1] == ',' || buf[len - 1] == ';')) {
        buf[--len] = '\0';
    }
    if (len == 0) return -1;

    p = buf;
    if (p[0] == '$') {
        p++;
        base = 16;
    } else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        base = 16;
    } else if (len >= 2 && (buf[len - 1] == 'h' || buf[len - 1] == 'H')) {
        buf[len - 1] = '\0';
        base = 16;
    } else if (len >= 2 && (buf[len - 1] == 'b' || buf[len - 1] == 'B')) {
        /* Distinguish binary literal from hex only if all 0/1 */
        size_t i;
        int all_bin = 1;
        for (i = 0; i < len - 1; i++) {
            if (buf[i] != '0' && buf[i] != '1') {
                all_bin = 0;
                break;
            }
        }
        if (all_bin) {
            buf[len - 1] = '\0';
            base = 2;
        }
    }

    if (!p[0]) return -1;
    val = strtoul(p, &end, base);
    if (!end || *end != '\0' || val > 0xFFFFul) return -1;
    *out = (uint16_t)val;
    return 0;
}

static int parse_hex_plain(const char *tok, uint32_t *out)
{
    char *end = NULL;
    unsigned long val;
    if (!tok || !tok[0]) return -1;
    val = strtoul(tok, &end, 16);
    if (!end || *end != '\0') return -1;
    *out = (uint32_t)val;
    return 0;
}

static int is_flag_group_name(const char *name)
{
    if (!name || !name[0]) return 0;
    return ci_contains(name, "flag") || ci_contains(name, "flg") ||
           ci_eq(name, "newDispF") || ci_eq(name, "numMode") ||
           ci_eq(name, "fmtOverride");
}

static void symtab_add_flag_group(Ti84SymTable *tab, int8_t offset, const char *group_name)
{
    size_t i;
    if (!tab || !group_name || !group_name[0]) return;
    for (i = 0; i < tab->flag_group_count; i++) {
        if (tab->flag_groups[i].offset == offset &&
            ci_eq(tab->flag_groups[i].group_name, group_name)) {
            return;
        }
    }
    if (tab->flag_group_count == tab->flag_group_cap) {
        size_t ncap = tab->flag_group_cap ? tab->flag_group_cap * 2u : 64u;
        Ti84FlagGroup *ng = (Ti84FlagGroup *)realloc(tab->flag_groups, ncap * sizeof(Ti84FlagGroup));
        if (!ng) return;
        tab->flag_groups = ng;
        tab->flag_group_cap = ncap;
    }
    tab->flag_groups[tab->flag_group_count].offset = offset;
    tab->flag_groups[tab->flag_group_count].group_name = dup_str(group_name);
    if (!tab->flag_groups[tab->flag_group_count].group_name) return;
    tab->flag_group_count++;
}

static void symtab_add_flag_bit(Ti84SymTable *tab, int8_t offset, uint8_t bit,
                                const char *group_name, const char *bit_name)
{
    size_t i;
    char *gdup, *bdup;
    if (!tab || !group_name || !group_name[0] || !bit_name || !bit_name[0] || bit > 7u) return;
    /* Prefer the first bit name recorded for a given (offset, bit) pair. */
    for (i = 0; i < tab->flag_count; i++) {
        if (tab->flags[i].offset == offset && tab->flags[i].bit == bit) {
            return;
        }
    }
    if (tab->flag_count == tab->flag_cap) {
        size_t ncap = tab->flag_cap ? tab->flag_cap * 2u : 128u;
        Ti84FlagBit *nf = (Ti84FlagBit *)realloc(tab->flags, ncap * sizeof(Ti84FlagBit));
        if (!nf) return;
        tab->flags = nf;
        tab->flag_cap = ncap;
    }
    gdup = dup_str(group_name);
    bdup = dup_str(bit_name);
    if (!gdup || !bdup) {
        free(gdup);
        free(bdup);
        return;
    }
    tab->flags[tab->flag_count].offset = offset;
    tab->flags[tab->flag_count].bit = bit;
    tab->flags[tab->flag_count].group_name = gdup;
    tab->flags[tab->flag_count].bit_name = bdup;
    tab->flag_count++;
}

int ti84_symtab_load_file(Ti84SymTable *tab, const char *path, char *err, size_t err_cap)
{
    FILE *fp;
    char line[512];
    int loaded = 0;
    int is_inc_file = has_inc_ext(path);
    int have_flag_group = 0;
    int8_t cur_flag_off = 0;
    char cur_flag_name[64];

    cur_flag_name[0] = '\0';

    fp = fopen(path, "r");
    if (!fp) {
        if (err && err_cap > 0) {
            snprintf(err, err_cap, "cannot open symbol file '%s': %s", path, strerror(errno));
        }
        return -1;
    }

    while (fgets(line, sizeof(line), fp) != NULL) {
        char *semi = strchr(line, ';');
        char *t1, *t2, *t3;
        char *p = line;
        uint16_t addr = 0;
        uint32_t zds_addr = 0;

        if (semi) *semi = '\0';

        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#' || *p == '.') continue;

        /* Tokenize up to 3 whitespace-separated tokens */
        t1 = p;
        while (*p && !isspace((unsigned char)*p) && *p != '=') p++;
        if (!*p) continue;

        if (*p == '=') {
            *p++ = '\0';
            while (*p && isspace((unsigned char)*p)) p++;
            t2 = "=";
            t3 = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            *p = '\0';
        } else {
            *p++ = '\0';
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) continue;
            t2 = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            if (!*p) continue;
            *p++ = '\0';
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) continue;
            t3 = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            *p = '\0';
        }

        /* Strip optional trailing colon on t1 */
        {
            size_t n1 = strlen(t1);
            if (n1 > 0 && t1[n1 - 1] == ':') t1[n1 - 1] = '\0';
        }
        if (!t1[0]) continue;

        /* Format 1: spasm .lab / .inc: NAME = $4C29  or  NAME equ 4A9Bh  or  NAME .equ 4A9Bh */
        if (strcmp(t2, "=") == 0 || ci_eq(t2, "equ") || ci_eq(t2, ".equ")) {
            if (parse_num_token(t3, &addr) == 0) {
                int is_bc = (t1[0] == '_' && addr >= 0x4000u && addr <= 0x80FFu) ? 1 : 0;
                /* For .inc files, ignore small flag/token/port constants (< $8000) in reverse lookup. */
                int allow_rev = is_inc_file ? (is_bc || addr >= 0x8000u) : 1;
                symtab_add_ex(tab, t1, addr, is_bc, allow_rev, is_inc_file);
                loaded++;

                /* Track TI-OS (iy + flagGroup) definitions and subsequent bit indices (0..7). */
                if (is_inc_file) {
                    if (is_flag_group_name(t1) && addr <= 127u && !is_bc) {
                        have_flag_group = 1;
                        cur_flag_off = (int8_t)addr;
                        snprintf(cur_flag_name, sizeof(cur_flag_name), "%s", t1);
                        symtab_add_flag_group(tab, cur_flag_off, cur_flag_name);
                    } else if (have_flag_group && addr <= 7u &&
                               !ci_ends_with(t1, "mask") && !ci_ends_with(t1, "shift")) {
                        symtab_add_flag_bit(tab, cur_flag_off, (uint8_t)addr, cur_flag_name, t1);
                    } else if (addr > 7u) {
                        have_flag_group = 0;
                    }
                }
            }
            continue;
        }

        /* Format 2: ZDS .sym: NAME X 00004C29 */
        if ((strcmp(t2, "X") == 0 || strcmp(t2, "L") == 0) && parse_hex_plain(t3, &zds_addr) == 0 &&
            zds_addr <= 0xFFFFu) {
            int is_bc = (t1[0] == '_' && zds_addr >= 0x4000u && zds_addr <= 0x80FFu) ? 1 : 0;
            symtab_add_ex(tab, t1, (uint16_t)zds_addr, is_bc, 1, is_inc_file);
            loaded++;
            continue;
        }
    }

    fclose(fp);
    return loaded;
}

const char *ti84_symtab_find_addr(const Ti84SymTable *tab, uint16_t addr, int want_bcall)
{
    size_t i;
    if (!tab) return NULL;
    for (i = 0; i < tab->count; i++) {
        if (tab->items[i].addr == addr && tab->items[i].allow_addr_lookup) {
            if (want_bcall) {
                if (tab->items[i].is_bcall) return tab->items[i].name;
            } else {
                if (!tab->items[i].is_bcall) return tab->items[i].name;
            }
        }
    }
    return NULL;
}

const char *ti84_symtab_find_addr_user(const Ti84SymTable *tab, uint16_t addr)
{
    size_t i;
    if (!tab) return NULL;
    for (i = 0; i < tab->count; i++) {
        if (tab->items[i].addr == addr && tab->items[i].allow_addr_lookup &&
            !tab->items[i].is_bcall && !tab->items[i].from_inc) {
            return tab->items[i].name;
        }
    }
    return NULL;
}

int ti84_symtab_is_inc_name(const Ti84SymTable *tab, const char *name)
{
    size_t i;
    if (!tab || !name || !name[0]) return 0;
    for (i = 0; i < tab->count; i++) {
        if (tab->items[i].from_inc && ci_eq(tab->items[i].name, name)) {
            return 1;
        }
    }
    return 0;
}

int ti84_symtab_find_name(const Ti84SymTable *tab, const char *name, uint16_t *out_addr)
{
    size_t i;
    if (!tab || !name || !name[0]) return -1;
    for (i = 0; i < tab->count; i++) {
        if (ci_eq(tab->items[i].name, name)) {
            if (out_addr) *out_addr = tab->items[i].addr;
            return 0;
        }
    }
    return -1;
}

int ti84_symtab_find_flag(const Ti84SymTable *tab, int8_t offset, uint8_t bit,
                          const char **out_group, const char **out_bit)
{
    size_t i;
    const char *unique_group = NULL;
    int group_matches = 0;

    if (!tab || offset < 0 || bit > 7u) return 0;

    /* Exact (offset, bit) match wins first. */
    for (i = 0; i < tab->flag_count; i++) {
        if (tab->flags[i].offset == offset && tab->flags[i].bit == bit) {
            if (out_group) *out_group = tab->flags[i].group_name;
            if (out_bit) *out_bit = tab->flags[i].bit_name;
            return 1;
        }
    }

    /* Fall back to the flag group name only when it is unique for this offset. */
    for (i = 0; i < tab->flag_group_count; i++) {
        if (tab->flag_groups[i].offset == offset) {
            unique_group = tab->flag_groups[i].group_name;
            group_matches++;
        }
    }
    if (group_matches == 1 && unique_group) {
        if (out_group) *out_group = unique_group;
        if (out_bit) *out_bit = NULL;
        return 1;
    }
    return 0;
}

/* --- Full Z80 + TI-83+/84+ Disassembler --- */

typedef struct {
    uint16_t pc;
    Ti84ReadByteFn read_byte;
    void *ctx;
    const Ti84SymTable *syms;
    Ti84DisasmOpts *opts;
    uint8_t raw[6];
    int len;
} DisReader;

static uint8_t rd8(DisReader *r)
{
    uint8_t b = r->read_byte((uint16_t)(r->pc + r->len), r->ctx);
    if (r->len < 6) r->raw[r->len] = b;
    r->len++;
    return b;
}

static uint16_t rd16(DisReader *r)
{
    uint8_t lo = rd8(r);
    uint8_t hi = rd8(r);
    return (uint16_t)(lo | ((uint16_t)hi << 8));
}

static void fmt_disp(char *buf, size_t cap, const char *ixy, int8_t d)
{
    if (d >= 0) {
        snprintf(buf, cap, "(%s+$%02X)", ixy, (unsigned)(uint8_t)d);
    } else {
        snprintf(buf, cap, "(%s-$%02X)", ixy, (unsigned)(-(int)d));
    }
}

/* Format a 16-bit branch/call or memory/immediate target operand.
 * Records reference metadata in r->opts (when present) for 2-pass auto-labeling
 * and cross-reference collection, substitutes a resolved local label name when
 * r->opts->resolve_label returns one, and falls back to TI-OS RAM equates
 * (>= $8000) for non-branch operands when r->opts->use_ram_equates is enabled. */
static void fmt_addr_operand(DisReader *r, uint16_t addr, int is_branch, char *buf, size_t cap)
{
    if (r->opts) {
        r->opts->ref_has_target = 1;
        r->opts->ref_target = addr;
        r->opts->ref_is_branch = is_branch ? 1 : 0;
        if (r->opts->resolve_label) {
            const char *lbl = r->opts->resolve_label(addr, r->opts->resolve_label_ctx);
            if (lbl && lbl[0]) {
                snprintf(buf, cap, "%s", lbl);
                return;
            }
        }
        if (r->opts->use_ram_equates && !is_branch && addr >= 0x8000u && r->syms) {
            const char *eq = ti84_symtab_find_addr(r->syms, addr, 0);
            if (eq && eq[0]) {
                snprintf(buf, cap, "%s", eq);
                return;
            }
        }
    }
    snprintf(buf, cap, "$%04X", (unsigned)addr);
}

static void note_sym(char *comment, size_t comment_cap, const Ti84SymTable *syms, uint16_t addr)
{
    const char *s;
    if (!comment || comment_cap == 0 || !syms) return;
    if (addr < 0x0100u) return; /* avoid annotating tiny constants/ports as labels */
    s = ti84_symtab_find_addr(syms, addr, 0);
    if (s) {
        snprintf(comment, comment_cap, "%s", s);
    }
}

static const char *const kReg8[8] = {"b", "c", "d", "e", "h", "l", "(hl)", "a"};
static const char *const kReg16[4] = {"bc", "de", "hl", "sp"};
static const char *const kReg16AF[4] = {"bc", "de", "hl", "af"};
static const char *const kCC[8] = {"nz", "z", "nc", "c", "po", "pe", "p", "m"};
static const char *const kAlu[8] = {"add a,", "adc a,", "sub ", "sbc a,", "and ", "xor ", "or ", "cp "};
static const char *const kRot[8] = {"rlc", "rrc", "rl", "rr", "sla", "sra", "sll", "srl"};

static void reg8_name(int idx, const char *ixy, int has_disp, int8_t d, char *buf, size_t cap)
{
    if (!ixy) {
        snprintf(buf, cap, "%s", kReg8[idx]);
        return;
    }
    if (idx == 6) {
        fmt_disp(buf, cap, ixy, d);
    } else if (!has_disp && idx == 4) {
        snprintf(buf, cap, "%sh", ixy);
    } else if (!has_disp && idx == 5) {
        snprintf(buf, cap, "%sl", ixy);
    } else {
        snprintf(buf, cap, "%s", kReg8[idx]);
    }
}

static int disasm_cb(DisReader *r, const char *ixy, char *out, size_t out_cap,
                     char *comment, size_t comment_cap)
{
    int8_t d = 0;
    uint8_t op;
    int x, y, z;
    int spasm_safe = (r->opts && r->opts->spasm_safe) ? 1 : 0;
    int is_iy = (ixy && strcmp(ixy, "iy") == 0);
    char target[48];
    const char *flag_grp = NULL;
    const char *flag_bit = NULL;
    int have_flag = 0;

    if (ixy) {
        d = (int8_t)rd8(r);
        op = rd8(r);
        fmt_disp(target, sizeof(target), ixy, d);
    } else {
        op = rd8(r);
        snprintf(target, sizeof(target), "%s", kReg8[op & 7]);
    }

    x = (op >> 6) & 3;
    y = (op >> 3) & 7;
    z = op & 7;

    /* Symbolic TI-OS (iy + flagGroup) / bit-name decoding for bit/res/set on IY. */
    if (is_iy && d >= 0 && r->syms && (x == 1 || (x >= 2 && z == 6))) {
        have_flag = ti84_symtab_find_flag(r->syms, d, (uint8_t)y, &flag_grp, &flag_bit);
    }

    if (x == 0) {
        if (ixy && z != 6) {
            if (spasm_safe) {
                /* spasm-ng rejects 3-operand DD/FD CB compound rotate/shift ops */
                snprintf(out, out_cap, ".db $%02X,$%02X,$%02X,$%02X",
                         (unsigned)r->raw[0], (unsigned)r->raw[1],
                         (unsigned)r->raw[2], (unsigned)r->raw[3]);
                if (comment && comment_cap > 0) {
                    snprintf(comment, comment_cap, "%s %s,%s", kRot[y], target, kReg8[z]);
                }
            } else {
                snprintf(out, out_cap, "%s %s,%s", kRot[y], target, kReg8[z]);
            }
        } else {
            snprintf(out, out_cap, "%s %s", kRot[y], target);
        }
    } else if (x == 1) {
        if (have_flag) {
            if (flag_bit) {
                snprintf(out, out_cap, "bit %s,(iy+%s)", flag_bit, flag_grp);
            } else {
                snprintf(out, out_cap, "bit %d,(iy+%s)", y, flag_grp);
            }
        } else {
            snprintf(out, out_cap, "bit %d,%s", y, target);
        }
    } else if (x == 2) {
        if (ixy && z != 6) {
            if (spasm_safe) {
                /* spasm-ng rejects 3-operand DD/FD CB compound res ops */
                snprintf(out, out_cap, ".db $%02X,$%02X,$%02X,$%02X",
                         (unsigned)r->raw[0], (unsigned)r->raw[1],
                         (unsigned)r->raw[2], (unsigned)r->raw[3]);
                if (comment && comment_cap > 0) {
                    snprintf(comment, comment_cap, "res %d,%s,%s", y, target, kReg8[z]);
                }
            } else {
                snprintf(out, out_cap, "res %d,%s,%s", y, target, kReg8[z]);
            }
        } else if (have_flag) {
            if (flag_bit) {
                snprintf(out, out_cap, "res %s,(iy+%s)", flag_bit, flag_grp);
            } else {
                snprintf(out, out_cap, "res %d,(iy+%s)", y, flag_grp);
            }
        } else {
            snprintf(out, out_cap, "res %d,%s", y, target);
        }
    } else {
        if (ixy && z != 6) {
            if (spasm_safe) {
                /* spasm-ng rejects 3-operand DD/FD CB compound set ops */
                snprintf(out, out_cap, ".db $%02X,$%02X,$%02X,$%02X",
                         (unsigned)r->raw[0], (unsigned)r->raw[1],
                         (unsigned)r->raw[2], (unsigned)r->raw[3]);
                if (comment && comment_cap > 0) {
                    snprintf(comment, comment_cap, "set %d,%s,%s", y, target, kReg8[z]);
                }
            } else {
                snprintf(out, out_cap, "set %d,%s,%s", y, target, kReg8[z]);
            }
        } else if (have_flag) {
            if (flag_bit) {
                snprintf(out, out_cap, "set %s,(iy+%s)", flag_bit, flag_grp);
            } else {
                snprintf(out, out_cap, "set %d,(iy+%s)", y, flag_grp);
            }
        } else {
            snprintf(out, out_cap, "set %d,%s", y, target);
        }
    }
    return r->len;
}

static int disasm_ed(DisReader *r, const Ti84SymTable *syms, char *out, size_t out_cap,
                     char *comment, size_t comment_cap)
{
    uint8_t op = rd8(r);
    int x = (op >> 6) & 3;
    int y = (op >> 3) & 7;
    int z = op & 7;
    int p = (y >> 1) & 3;
    int q = y & 1;
    int spasm_safe = (r->opts && r->opts->spasm_safe) ? 1 : 0;

    if (x == 1) {
        switch (z) {
        case 0:
            if (y == 6) {
                if (spasm_safe) {
                    /* spasm-ng rejects undocumented "in (c)" (ED 70) */
                    snprintf(out, out_cap, ".db $ED,$%02X", (unsigned)op);
                    if (comment && comment_cap > 0) snprintf(comment, comment_cap, "in (c)");
                } else {
                    snprintf(out, out_cap, "in (c)");
                }
            } else {
                snprintf(out, out_cap, "in %s,(c)", kReg8[y]);
            }
            return r->len;
        case 1:
            if (y == 6) snprintf(out, out_cap, "out (c),0");
            else snprintf(out, out_cap, "out (c),%s", kReg8[y]);
            return r->len;
        case 2:
            snprintf(out, out_cap, "%s hl,%s", q ? "adc" : "sbc", kReg16[p]);
            return r->len;
        case 3: {
            uint16_t nn = rd16(r);
            char opnd[64];
            fmt_addr_operand(r, nn, 0, opnd, sizeof(opnd));
            if (q == 0) snprintf(out, out_cap, "ld (%s),%s", opnd, kReg16[p]);
            else snprintf(out, out_cap, "ld %s,(%s)", kReg16[p], opnd);
            note_sym(comment, comment_cap, syms, nn);
            return r->len;
        }
        case 4:
            snprintf(out, out_cap, "neg");
            return r->len;
        case 5:
            snprintf(out, out_cap, "%s", y == 1 ? "reti" : "retn");
            return r->len;
        case 6: {
            static const char *const kIM[8] = {"0", "0/1", "1", "2", "0", "0/1", "1", "2"};
            if (spasm_safe && (y == 1 || y == 5)) {
                /* spasm-ng rejects undocumented "im 0/1" (ED 4E / ED 6E) */
                snprintf(out, out_cap, ".db $ED,$%02X", (unsigned)op);
                if (comment && comment_cap > 0) snprintf(comment, comment_cap, "im %s", kIM[y]);
            } else {
                snprintf(out, out_cap, "im %s", kIM[y]);
            }
            return r->len;
        }
        case 7: {
            static const char *const kEdMisc[8] = {
                "ld i,a", "ld r,a", "ld a,i", "ld a,r", "rrd", "rld", "nop", "nop"
            };
            snprintf(out, out_cap, "%s", kEdMisc[y]);
            return r->len;
        }
        }
    } else if (x == 2 && z <= 3 && y >= 4) {
        static const char *const kBlk[4][4] = {
            {"ldi", "cpi", "ini", "outi"},
            {"ldd", "cpd", "ind", "outd"},
            {"ldir", "cpir", "inir", "otir"},
            {"lddr", "cpdr", "indr", "otdr"},
        };
        snprintf(out, out_cap, "%s", kBlk[y - 4][z]);
        return r->len;
    }

    snprintf(out, out_cap, ".db $ED,$%02X", op);
    return r->len;
}

int ti84_z80_disasm_ex(uint16_t pc,
                       Ti84ReadByteFn read_byte,
                       void *ctx,
                       const Ti84SymTable *syms,
                       Ti84DisasmOpts *opts,
                       char *out,
                       size_t out_cap,
                       char *comment,
                       size_t comment_cap,
                       uint8_t raw_out[6])
{
    DisReader r;
    uint8_t op;
    const char *ixy = NULL;
    const char *hl_name = "hl";
    int ti_macros = opts ? opts->ti_macros : 1;
    int x, y, z, p, q;
    char opnd[64];

    memset(&r, 0, sizeof(r));
    r.pc = pc;
    r.read_byte = read_byte;
    r.ctx = ctx;
    r.syms = syms;
    r.opts = opts;

    if (opts) {
        opts->ref_has_target = 0;
        opts->ref_target = 0;
        opts->ref_is_branch = 0;
    }

    if (comment && comment_cap > 0) comment[0] = '\0';

    op = rd8(&r);
    if (op == 0xDDu || op == 0xFDu) {
        ixy = (op == 0xDDu) ? "ix" : "iy";
        hl_name = ixy;
        op = rd8(&r);
        /* Redundant prefix or ED after DD/FD */
        if (op == 0xDDu || op == 0xFDu || op == 0xEDu) {
            r.len = 1;
            snprintf(out, out_cap, ".db $%02X", r.raw[0]);
            goto done;
        }
        if (op == 0xCBu) {
            disasm_cb(&r, ixy, out, out_cap, comment, comment_cap);
            goto done;
        }
    } else if (op == 0xCBu) {
        disasm_cb(&r, NULL, out, out_cap, comment, comment_cap);
        goto done;
    } else if (op == 0xEDu) {
        disasm_ed(&r, syms, out, out_cap, comment, comment_cap);
        goto done;
    }

    /* TI-83+/84+ bcall (rst 28h ; .dw id) and bjump (call 0050h ; .dw id) */
    if (!ixy && ti_macros && op == 0xEFu) {
        uint16_t id = rd16(&r);
        const char *sname = syms ? ti84_symtab_find_addr(syms, id, 1) : NULL;
        if (sname) {
            snprintf(out, out_cap, "bcall(%s)", sname);
            if (comment && comment_cap > 0) snprintf(comment, comment_cap, "$%04X", id);
        } else {
            snprintf(out, out_cap, "bcall($%04X)", id);
        }
        goto done;
    }
    if (!ixy && ti_macros && op == 0xCDu) {
        uint16_t target = rd16(&r);
        if (target == 0x0050u) {
            uint16_t id = rd16(&r);
            const char *sname = syms ? ti84_symtab_find_addr(syms, id, 1) : NULL;
            if (sname) {
                snprintf(out, out_cap, "bjump(%s)", sname);
                if (comment && comment_cap > 0) snprintf(comment, comment_cap, "$%04X", id);
            } else {
                snprintf(out, out_cap, "bjump($%04X)", id);
            }
            goto done;
        }
        fmt_addr_operand(&r, target, 1, opnd, sizeof(opnd));
        snprintf(out, out_cap, "call %s", opnd);
        note_sym(comment, comment_cap, syms, target);
        goto done;
    }

    x = (op >> 6) & 3;
    y = (op >> 3) & 7;
    z = op & 7;
    p = (y >> 1) & 3;
    q = y & 1;

    if (x == 0) {
        switch (z) {
        case 0:
            switch (y) {
            case 0: snprintf(out, out_cap, "nop"); break;
            case 1: snprintf(out, out_cap, "ex af,af'"); break;
            case 2: {
                int8_t d = (int8_t)rd8(&r);
                uint16_t tgt = (uint16_t)(pc + r.len + d);
                fmt_addr_operand(&r, tgt, 1, opnd, sizeof(opnd));
                snprintf(out, out_cap, "djnz %s", opnd);
                note_sym(comment, comment_cap, syms, tgt);
                break;
            }
            case 3: {
                int8_t d = (int8_t)rd8(&r);
                uint16_t tgt = (uint16_t)(pc + r.len + d);
                fmt_addr_operand(&r, tgt, 1, opnd, sizeof(opnd));
                snprintf(out, out_cap, "jr %s", opnd);
                note_sym(comment, comment_cap, syms, tgt);
                break;
            }
            default: {
                int8_t d = (int8_t)rd8(&r);
                uint16_t tgt = (uint16_t)(pc + r.len + d);
                fmt_addr_operand(&r, tgt, 1, opnd, sizeof(opnd));
                snprintf(out, out_cap, "jr %s,%s", kCC[y - 4], opnd);
                note_sym(comment, comment_cap, syms, tgt);
                break;
            }
            }
            break;
        case 1:
            if (q == 0) {
                uint16_t nn = rd16(&r);
                const char *rp = (p == 2) ? hl_name : kReg16[p];
                fmt_addr_operand(&r, nn, 0, opnd, sizeof(opnd));
                snprintf(out, out_cap, "ld %s,%s", rp, opnd);
                note_sym(comment, comment_cap, syms, nn);
            } else {
                const char *rp = (p == 2) ? hl_name : kReg16[p];
                snprintf(out, out_cap, "add %s,%s", hl_name, rp);
            }
            break;
        case 2:
            if (q == 0) {
                switch (p) {
                case 0: snprintf(out, out_cap, "ld (bc),a"); break;
                case 1: snprintf(out, out_cap, "ld (de),a"); break;
                case 2: {
                    uint16_t nn = rd16(&r);
                    fmt_addr_operand(&r, nn, 0, opnd, sizeof(opnd));
                    snprintf(out, out_cap, "ld (%s),%s", opnd, hl_name);
                    note_sym(comment, comment_cap, syms, nn);
                    break;
                }
                case 3: {
                    uint16_t nn = rd16(&r);
                    fmt_addr_operand(&r, nn, 0, opnd, sizeof(opnd));
                    snprintf(out, out_cap, "ld (%s),a", opnd);
                    note_sym(comment, comment_cap, syms, nn);
                    break;
                }
                }
            } else {
                switch (p) {
                case 0: snprintf(out, out_cap, "ld a,(bc)"); break;
                case 1: snprintf(out, out_cap, "ld a,(de)"); break;
                case 2: {
                    uint16_t nn = rd16(&r);
                    fmt_addr_operand(&r, nn, 0, opnd, sizeof(opnd));
                    snprintf(out, out_cap, "ld %s,(%s)", hl_name, opnd);
                    note_sym(comment, comment_cap, syms, nn);
                    break;
                }
                case 3: {
                    uint16_t nn = rd16(&r);
                    fmt_addr_operand(&r, nn, 0, opnd, sizeof(opnd));
                    snprintf(out, out_cap, "ld a,(%s)", opnd);
                    note_sym(comment, comment_cap, syms, nn);
                    break;
                }
                }
            }
            break;
        case 3: {
            const char *rp = (p == 2) ? hl_name : kReg16[p];
            snprintf(out, out_cap, "%s %s", q ? "dec" : "inc", rp);
            break;
        }
        case 4:
        case 5: {
            char rn[24];
            int8_t d = (ixy && y == 6) ? (int8_t)rd8(&r) : 0;
            reg8_name(y, ixy, (ixy && y == 6), d, rn, sizeof(rn));
            snprintf(out, out_cap, "%s %s", (z == 4) ? "inc" : "dec", rn);
            break;
        }
        case 6: {
            char rn[24];
            int8_t d = (ixy && y == 6) ? (int8_t)rd8(&r) : 0;
            uint8_t n = rd8(&r);
            reg8_name(y, ixy, (ixy && y == 6), d, rn, sizeof(rn));
            snprintf(out, out_cap, "ld %s,$%02X", rn, n);
            break;
        }
        case 7: {
            static const char *const kAcc[8] = {
                "rlca", "rrca", "rla", "rra", "daa", "cpl", "scf", "ccf"
            };
            snprintf(out, out_cap, "%s", kAcc[y]);
            break;
        }
        }
    } else if (x == 1) {
        if (y == 6 && z == 6) {
            snprintf(out, out_cap, "halt");
        } else {
            char dst[24], src[24];
            int has_d = (ixy && (y == 6 || z == 6)) ? 1 : 0;
            int8_t d = has_d ? (int8_t)rd8(&r) : 0;
            reg8_name(y, ixy, has_d, d, dst, sizeof(dst));
            reg8_name(z, ixy, has_d, d, src, sizeof(src));
            snprintf(out, out_cap, "ld %s,%s", dst, src);
        }
    } else if (x == 2) {
        char src[24];
        int has_d = (ixy && z == 6) ? 1 : 0;
        int8_t d = has_d ? (int8_t)rd8(&r) : 0;
        reg8_name(z, ixy, has_d, d, src, sizeof(src));
        snprintf(out, out_cap, "%s%s", kAlu[y], src);
    } else { /* x == 3 */
        switch (z) {
        case 0:
            snprintf(out, out_cap, "ret %s", kCC[y]);
            break;
        case 1:
            if (q == 0) {
                const char *rp = (p == 2) ? hl_name : kReg16AF[p];
                snprintf(out, out_cap, "pop %s", rp);
            } else {
                switch (p) {
                case 0: snprintf(out, out_cap, "ret"); break;
                case 1: snprintf(out, out_cap, "exx"); break;
                case 2: snprintf(out, out_cap, "jp (%s)", hl_name); break;
                case 3: snprintf(out, out_cap, "ld sp,%s", hl_name); break;
                }
            }
            break;
        case 2: {
            uint16_t nn = rd16(&r);
            fmt_addr_operand(&r, nn, 1, opnd, sizeof(opnd));
            snprintf(out, out_cap, "jp %s,%s", kCC[y], opnd);
            note_sym(comment, comment_cap, syms, nn);
            break;
        }
        case 3:
            switch (y) {
            case 0: {
                uint16_t nn = rd16(&r);
                fmt_addr_operand(&r, nn, 1, opnd, sizeof(opnd));
                snprintf(out, out_cap, "jp %s", opnd);
                note_sym(comment, comment_cap, syms, nn);
                break;
            }
            case 2: {
                uint8_t n = rd8(&r);
                snprintf(out, out_cap, "out ($%02X),a", n);
                break;
            }
            case 3: {
                uint8_t n = rd8(&r);
                snprintf(out, out_cap, "in a,($%02X)", n);
                break;
            }
            case 4: snprintf(out, out_cap, "ex (sp),%s", hl_name); break;
            case 5: snprintf(out, out_cap, "ex de,hl"); break;
            case 6: snprintf(out, out_cap, "di"); break;
            case 7: snprintf(out, out_cap, "ei"); break;
            default: snprintf(out, out_cap, ".db $%02X", op); break;
            }
            break;
        case 4: {
            uint16_t nn = rd16(&r);
            fmt_addr_operand(&r, nn, 1, opnd, sizeof(opnd));
            snprintf(out, out_cap, "call %s,%s", kCC[y], opnd);
            note_sym(comment, comment_cap, syms, nn);
            break;
        }
        case 5:
            if (q == 0) {
                const char *rp = (p == 2) ? hl_name : kReg16AF[p];
                snprintf(out, out_cap, "push %s", rp);
            } else {
                uint16_t nn = rd16(&r);
                fmt_addr_operand(&r, nn, 1, opnd, sizeof(opnd));
                snprintf(out, out_cap, "call %s", opnd);
                note_sym(comment, comment_cap, syms, nn);
            }
            break;
        case 6: {
            uint8_t n = rd8(&r);
            snprintf(out, out_cap, "%s$%02X", kAlu[y], n);
            break;
        }
        case 7:
            snprintf(out, out_cap, "rst $%02X", y * 8);
            break;
        }
    }

done:
    if (raw_out) {
        int i;
        for (i = 0; i < 6; i++) {
            raw_out[i] = (i < r.len) ? r.raw[i] : 0;
        }
    }
    return r.len;
}

int ti84_z80_disasm(uint16_t pc,
                    Ti84ReadByteFn read_byte,
                    void *ctx,
                    const Ti84SymTable *syms,
                    int ti_macros,
                    char *out,
                    size_t out_cap,
                    char *comment,
                    size_t comment_cap,
                    uint8_t raw_out[6])
{
    Ti84DisasmOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.ti_macros = ti_macros;
    return ti84_z80_disasm_ex(pc, read_byte, ctx, syms, &opts,
                              out, out_cap, comment, comment_cap, raw_out);
}
