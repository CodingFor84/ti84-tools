/*
 * ti84emu - Headless cross-platform TI-84+ (monochrome Z80) emulator CLI
 * Built on TilEm2 libtilemcore (LGPL-2.1+).
 */

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#else
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#ifndef strdup
#define strdup _strdup
#endif
#ifndef strtok_r
#define strtok_r strtok_s
#endif
#endif

#include <tilem.h>

#include "keys.h"
#include "screen.h"
#include "ti8xp.h"
#include "z80dis.h"

#define TI84EMU_VERSION "0.3.0"
#define DEFAULT_HOLD_MS 50
#define DEFAULT_WAIT_IDLE_MS 5000u
#define WAIT_IDLE_SLICE_MS 20u
#define WAIT_IDLE_CONSECUTIVE_SLICES 3
#define MAX_BREAKPOINTS 64
#define MAX_SYM_FILES 16
#define DEFAULT_TRACE_CAP 64u
#define MAX_TRACE_CAP 65536u
#define DEFAULT_BREAK_LOG_MAX 32u
#define MAX_BREAK_LOG_MAX 1024u
#define DEFAULT_DISASM_COUNT 16u
#define MAX_DISASM_COUNT 4096u
#define DEFAULT_STACK_WORDS 8u
#define MAX_STACK_WORDS 64u

static int g_quiet = 0;

/* Required allocator hooks for libtilemcore */
void *tilem_malloc(size_t size)
{
    void *p = malloc(size ? size : 1);
    if (!p) {
        fputs("ti84emu: out of memory\n", stderr);
        abort();
    }
    return p;
}

void *tilem_malloc0(size_t size)
{
    void *p = calloc(size ? size : 1, 1);
    if (!p) {
        fputs("ti84emu: out of memory\n", stderr);
        abort();
    }
    return p;
}

void *tilem_malloc_atomic(size_t size)
{
    return tilem_malloc(size);
}

void *tilem_try_malloc(size_t size)
{
    return malloc(size ? size : 1);
}

void *tilem_try_malloc0(size_t size)
{
    return calloc(size ? size : 1, 1);
}

void *tilem_try_malloc_atomic(size_t size)
{
    return malloc(size ? size : 1);
}

void *tilem_realloc(void *ptr, size_t size)
{
    void *p = realloc(ptr, size ? size : 1);
    if (!p) {
        fputs("ti84emu: out of memory\n", stderr);
        abort();
    }
    return p;
}

void tilem_free(void *ptr)
{
    free(ptr);
}

/* Required logging hooks for libtilemcore */
void tilem_message(TilemCalc *calc, const char *msg, ...)
{
    va_list ap;
    (void)calc;
    if (g_quiet) {
        return;
    }
    va_start(ap, msg);
    fputs("[tilem] ", stderr);
    vfprintf(stderr, msg, ap);
    fputc('\n', stderr);
    va_end(ap);
}

void tilem_warning(TilemCalc *calc, const char *msg, ...)
{
    va_list ap;
    (void)calc;
    if (g_quiet) {
        return;
    }
    va_start(ap, msg);
    fputs("[tilem WARN] ", stderr);
    vfprintf(stderr, msg, ap);
    fputc('\n', stderr);
    va_end(ap);
}

void tilem_internal(TilemCalc *calc, const char *msg, ...)
{
    va_list ap;
    (void)calc;
    va_start(ap, msg);
    fputs("[tilem INTERNAL] ", stderr);
    vfprintf(stderr, msg, ap);
    fputc('\n', stderr);
    va_end(ap);
}

typedef enum {
    ACT_LOAD,
    ACT_LOAD_MODE,
    ACT_RESET,
    ACT_SAVE_STATE,
    ACT_BREAK,
    ACT_BREAK_LOG,
    ACT_CLEAR_BREAKS,
    ACT_RUN_CYCLES,
    ACT_RUN_MS,
    ACT_WAIT_IDLE,
    ACT_KEY,
    ACT_KEY_DOWN,
    ACT_KEY_UP,
    ACT_KEYS,
    ACT_SCREEN_TEXT,
    ACT_SCREEN_OCR,
    ACT_SCREEN_PBM,
    ACT_SCREEN_PNG,
    ACT_REGS,
    ACT_MEM,
    ACT_DISASM,
    ACT_DISASM_PAGE,
    ACT_DUMP_TRACE,
    ACT_STACK,
    ACT_SEARCH_ASCII,
    ACT_SEARCH_HEX
} ActionKind;

typedef struct {
    ActionKind kind;
    const char *arg;
} Action;

static void print_usage(FILE *out)
{
    fputs(
        "ti84emu " TI84EMU_VERSION " - Headless cross-platform TI-84+ (Z80) emulator CLI\n"
        "\n"
        "Usage:\n"
        "  ti84emu --rom <path> [options] [actions...]\n"
        "\n"
        "Global options:\n"
        "  --rom <path>            TI-84+ ROM image (.rom)\n"
        "  --sav <path>            Optional TilEm .sav state file\n"
        "  --model <id|name>       Model: ti84p (default, '4'), ti84pse ('z'),\n"
        "                          ti83p ('p'), ti83pse ('s'), ti83 ('3')\n"
        "  --sym <path>            Load symbols (.lab, .sym, .inc); repeatable\n"
        "  --trace [N]             Record last N executed instructions in a ring buffer\n"
        "                          (default: 64, max: 65536; auto-dumped on crash)\n"
        "  --hold-ms <ms>          Default key tap hold duration in ms (default: 50)\n"
        "  --auto-wait             Wait until idle (up to 5000 ms) after each --key/--keys step\n"
        "  --allow-crash           Report crashes/RAM resets but exit 0 (ok=true in JSON)\n"
        "  --json                  Emit structured JSON output\n"
        "  --quiet                 Suppress libtilemcore warning logs on stderr\n"
        "  --list-keys             List all supported hardware key names and exit\n"
        "  --version               Print version and exit\n"
        "  -h, --help              Show this help text and exit\n"
        "\n"
        "Ordered actions (repeatable, executed in CLI order):\n"
        "  --load-mode <ram|link>  Set .8xp/.8xk load mode for subsequent --load actions\n"
        "  --load <file.8xp|.8xk>  Load program/app file\n"
        "  --reset                 Reset calculator CPU & hardware\n"
        "  --save-state <path>     Save TilEm .sav state file (RAM, LCD, CPU, hardware)\n"
        "  --break <addr|sym>      Add PC execution breakpoint (hex, symbol, or PC/HL/SP/IX/IY)\n"
        "  --break-log <a|s>[:max] Log hits at address/symbol without stopping (default max: 32)\n"
        "  --clear-breaks          Remove all active breakpoints and break-log hooks\n"
        "  --run-cycles <N>        Run up to N CPU clock cycles (or until breakpoint)\n"
        "  --run-ms <ms>           Run up to <ms> milliseconds (or until breakpoint)\n"
        "  --wait-idle [max-ms]    Run in 20 ms slices until halted & LCD unchanged\n"
        "                          for 3 slices (60 ms), breakpoint, or timeout (default: 5000)\n"
        "  --key <name>            Tap key (key-down, run hold-ms, key-up)\n"
        "  --key-down <name>       Press and hold hardware key (port $01 / ON)\n"
        "  --key-up <name>         Release hardware key\n"
        "  --keys <seq>            Comma-separated key sequence; use '+' for chords\n"
        "                          (e.g. UP,ENTER or 2ND+UP,CLEAR)\n"
        "  --screen-text           Dump 16x8 ASCII textShadow ($8508-$8587)\n"
        "  --screen-ocr            Decode 96x64 LCD to 16x8 ASCII grid + highlighted spans\n"
        "  --screen-pbm <path>     Save 96x64 monochrome LCD as PBM (P4)\n"
        "  --screen-png <path>     Save 96x64 monochrome LCD as PNG\n"
        "  --regs                  Dump Z80 registers, flags, pages, and instruction at PC\n"
        "  --mem <addr|sym>:<len>  Hex + ASCII dump of Z80 address space\n"
        "  --disasm <a|s>[:count]  Disassemble live mapped Z80 memory (default count: 16)\n"
        "  --disasm-page <p>:<a>[:n] Disassemble Flash page p at addr a (default count: 16)\n"
        "  --dump-trace [K]        Dump last K instructions from --trace ring buffer\n"
        "  --stack [N]             Dump top N 16-bit stack words from SP (default: 8)\n"
        "  --search <str>          Search Flash ROM and RAM pages (prefix hex: for bytes)\n"
        "  --search-hex <bytes>    Search Flash ROM and RAM pages for hex byte pattern\n"
        "\n"
        "Example:\n"
        "  ti84emu --rom test.rom --run-cycles 50000 --key-down UP --run-cycles 10000 \\\n"
        "          --screen-text --screen-png screen.png --regs --json\n",
        out);
}

static char parse_model(const char *s)
{
    if (!s || !s[0]) {
        return TILEM_CALC_TI84P;
    }
    if (strlen(s) == 1) {
        return s[0];
    }
    if (strcasecmp(s, "ti84p") == 0 || strcasecmp(s, "84p") == 0) {
        return TILEM_CALC_TI84P;
    }
    if (strcasecmp(s, "ti84pse") == 0 || strcasecmp(s, "84pse") == 0) {
        return TILEM_CALC_TI84P_SE;
    }
    if (strcasecmp(s, "ti83p") == 0 || strcasecmp(s, "83p") == 0) {
        return TILEM_CALC_TI83P;
    }
    if (strcasecmp(s, "ti83pse") == 0 || strcasecmp(s, "83pse") == 0) {
        return TILEM_CALC_TI83P_SE;
    }
    if (strcasecmp(s, "ti83") == 0 || strcasecmp(s, "83") == 0) {
        return TILEM_CALC_TI83;
    }
    if (strcasecmp(s, "ti73") == 0) {
        return TILEM_CALC_TI73;
    }
    if (strcasecmp(s, "ti85") == 0) {
        return TILEM_CALC_TI85;
    }
    if (strcasecmp(s, "ti86") == 0) {
        return TILEM_CALC_TI86;
    }
    return '\0';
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

static int parse_hex_bytes(const char *s, byte **out, size_t *out_len)
{
    size_t cap = strlen(s) / 2 + 1;
    byte *buf = (byte *)malloc(cap);
    size_t n = 0;
    const char *p = s;

    if (!buf) {
        return -1;
    }
    while (*p) {
        int hi, lo;
        while (*p == ' ' || *p == ':' || *p == '-' || *p == ',' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) {
            free(buf);
            return -1;
        }
        hi = isdigit((unsigned char)p[0]) ? p[0] - '0' : (toupper((unsigned char)p[0]) - 'A' + 10);
        lo = isdigit((unsigned char)p[1]) ? p[1] - '0' : (toupper((unsigned char)p[1]) - 'A' + 10);
        buf[n++] = (byte)((hi << 4) | lo);
        p += 2;
    }
    if (n == 0) {
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = n;
    return 0;
}

static void json_escape(FILE *out, const char *s)
{
    fputc('"', out);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
            case '"':  fputs("\\\"", out); break;
            case '\\': fputs("\\\\", out); break;
            case '\b': fputs("\\b", out); break;
            case '\f': fputs("\\f", out); break;
            case '\n': fputs("\\n", out); break;
            case '\r': fputs("\\r", out); break;
            case '\t': fputs("\\t", out); break;
            default:
                if (c < 0x20) {
                    fprintf(out, "\\u%04x", c);
                } else {
                    fputc(c, out);
                }
        }
    }
    fputc('"', out);
}

#define CRASH_STOP_MASK (TILEM_STOP_EXCEPTION | TILEM_STOP_INVALID_INST | TILEM_STOP_UNDOCUMENTED_INST)
#define WAIT_STOP_MASK  (TILEM_STOP_BREAKPOINT | CRASH_STOP_MASK)

typedef struct {
    int detected;
    int ram_reset;
    char reason[128];
    word pc;
} CrashState;

static int is_execution_action(ActionKind kind)
{
    switch (kind) {
        case ACT_RUN_CYCLES:
        case ACT_RUN_MS:
        case ACT_WAIT_IDLE:
        case ACT_KEY:
        case ACT_KEY_DOWN:
        case ACT_KEY_UP:
        case ACT_KEYS:
            return 1;
        default:
            return 0;
    }
}

static const char *stop_reason_str(dword reason)
{
    if (reason == TILEM_STOP_TIMEOUT) {
        return "timeout";
    }
    if (reason & TILEM_STOP_BREAKPOINT) {
        return "breakpoint";
    }
    if (reason & TILEM_STOP_INVALID_INST) {
        return "invalid_instruction";
    }
    if (reason & TILEM_STOP_UNDOCUMENTED_INST) {
        return "undocumented_instruction";
    }
    if (reason & TILEM_STOP_EXCEPTION) {
        return "exception";
    }
    return "other";
}

/* Format stop and hardware exception bits into a descriptive label such as
 * "exception:ram_exec" or "exception:flash_exec,instruction". */
static const char *format_exception_reason(dword stop, dword exc, char *buf, size_t n)
{
    if (!buf || n == 0) {
        return stop_reason_str(stop);
    }
    if (stop & TILEM_STOP_EXCEPTION) {
        static const struct {
            dword bit;
            const char *name;
        } exc_names[] = {
            { TILEM_EXC_RAM_EXEC,    "ram_exec" },
            { TILEM_EXC_FLASH_EXEC,  "flash_exec" },
            { TILEM_EXC_FLASH_WRITE, "flash_write" },
            { TILEM_EXC_INSTRUCTION, "instruction" }
        };
        size_t pos = 0;
        size_t i;
        int count = 0;
        int written = snprintf(buf, n, "exception:");
        if (written > 0 && (size_t)written < n) {
            pos = (size_t)written;
        } else {
            buf[n - 1] = '\0';
            return buf;
        }
        for (i = 0; i < sizeof(exc_names) / sizeof(exc_names[0]); i++) {
            if (exc & exc_names[i].bit) {
                written = snprintf(buf + pos, n - pos, "%s%s",
                                   count > 0 ? "," : "", exc_names[i].name);
                if (written > 0 && (size_t)written < n - pos) {
                    pos += (size_t)written;
                }
                count++;
            }
        }
        if (count == 0) {
            snprintf(buf + pos, n - pos, "unknown");
        }
        return buf;
    }
    snprintf(buf, n, "%s", stop_reason_str(stop));
    return buf;
}

static void record_crash(CrashState *cs, const char *reason, word pc, int is_ram_reset)
{
    if (!cs || cs->detected) {
        return;
    }
    cs->detected = 1;
    cs->ram_reset = is_ram_reset ? 1 : 0;
    cs->pc = pc;
    snprintf(cs->reason, sizeof(cs->reason), "%s", reason ? reason : "unknown");
    /* Always emit crash banner to stderr even under --quiet. */
    fprintf(stderr, "ti84emu: CRASH DETECTED (%s, PC=%04X)\n", cs->reason, (unsigned)cs->pc);
}

/* Portable ASCII case-insensitive substring check (no strcasestr dependency). */
static int str_contains_ci(const char *haystack, const char *needle)
{
    size_t nlen;
    if (!haystack || !needle) {
        return 0;
    }
    nlen = strlen(needle);
    if (nlen == 0) {
        return 1;
    }
    for (; *haystack; haystack++) {
        size_t i;
        for (i = 0; i < nlen; i++) {
            if (haystack[i] == '\0') {
                return 0;
            }
            if (tolower((unsigned char)haystack[i]) != tolower((unsigned char)needle[i])) {
                break;
            }
        }
        if (i == nlen) {
            return 1;
        }
    }
    return 0;
}

static int check_lcd_ram_reset(TilemCalc *calc, int *booted_context, CrashState *cs)
{
    Ti84OcrResult ocr;
    int r;
    int has_ram_cleared = 0;
    int has_non_blank = 0;

    if (!booted_context || !cs || cs->detected) {
        return cs ? cs->detected : 0;
    }
    if (ti84_ocr_lcd(calc, &ocr) != 0) {
        return 0;
    }
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        const char *p = ocr.rows[r];
        if (str_contains_ci(p, "RAM cleared")) {
            has_ram_cleared = 1;
        }
        for (; *p; p++) {
            if (*p != ' ') {
                has_non_blank = 1;
                break;
            }
        }
    }
    if (has_ram_cleared) {
        if (*booted_context) {
            record_crash(cs, "ram_reset", calc->z80.r.pc.w.l, 1);
            return 1;
        }
    } else if (has_non_blank) {
        *booted_context = 1;
    }
    return 0;
}

static int check_exec_crash(TilemCalc *calc, dword stop, dword exc,
                            int *booted_context, CrashState *cs)
{
    if (cs && !cs->detected && (stop & CRASH_STOP_MASK)) {
        char reason[128];
        format_exception_reason(stop, exc, reason, sizeof(reason));
        record_crash(cs, reason, calc->z80.r.pc.w.l, 0);
        return 1;
    }
    return check_lcd_ram_reset(calc, booted_context, cs);
}

/* ---------- Disassembler, Trace Ring Buffer & Break-Log Helpers ---------- */

static uint8_t read_z80_byte(uint16_t addr, void *ctx)
{
    TilemCalc *calc = (TilemCalc *)ctx;
    dword total_mem = calc->hw.romsize + calc->hw.ramsize;
    dword pa = calc->hw.mem_ltop(calc, addr);
    return (pa < total_mem) ? calc->mem[pa] : 0;
}

typedef struct {
    const TilemCalc *calc;
    uint32_t page;
    uint16_t base_addr;
} FlashPageReadCtx;

static uint8_t read_flash_page_byte(uint16_t addr, void *ctx)
{
    const FlashPageReadCtx *fc = (const FlashPageReadCtx *)ctx;
    uint32_t off = (uint32_t)((uint16_t)(addr - fc->base_addr)) & 0x3FFFu;
    dword pa = (fc->page << 14) + off;
    if (pa < fc->calc->hw.romsize) {
        return fc->calc->mem[pa];
    }
    return 0xFF;
}

typedef struct {
    uint16_t base_pc;
    const uint8_t *bytes;
    size_t len;
} BufReadCtx;

static uint8_t read_buf_byte(uint16_t addr, void *ctx)
{
    const BufReadCtx *bc = (const BufReadCtx *)ctx;
    uint16_t off = (uint16_t)(addr - bc->base_pc);
    return (off < bc->len) ? bc->bytes[off] : 0;
}

/* Resolve an address expression: $XXXX / 0xXXXX / symbol name / PC,SP,HL,IX,IY,@BC,@DE / bare hex. */
static int resolve_addr_or_sym(const char *s, const TilemCalc *calc,
                               const Ti84SymTable *syms, uint32_t *out)
{
    uint16_t sym_addr = 0;
    if (!s || !s[0] || !out) {
        return -1;
    }
    if (s[0] == '$' || (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))) {
        return parse_u32(s, 16, out);
    }
    if (syms && ti84_symtab_find_name(syms, s, &sym_addr) == 0) {
        *out = (uint32_t)sym_addr;
        return 0;
    }
    if (calc) {
        const TilemZ80Regs *r = &calc->z80.r;
        const char *reg = (s[0] == '@') ? s + 1 : s;
        if (strcasecmp(reg, "pc") == 0) { *out = r->pc.w.l; return 0; }
        if (strcasecmp(reg, "sp") == 0) { *out = r->sp.w.l; return 0; }
        if (strcasecmp(reg, "hl") == 0) { *out = r->hl.w.l; return 0; }
        if (strcasecmp(reg, "ix") == 0) { *out = r->ix.w.l; return 0; }
        if (strcasecmp(reg, "iy") == 0) { *out = r->iy.w.l; return 0; }
        if (s[0] == '@') {
            if (strcasecmp(reg, "bc") == 0) { *out = r->bc.w.l; return 0; }
            if (strcasecmp(reg, "de") == 0) { *out = r->de.w.l; return 0; }
            if (strcasecmp(reg, "af") == 0) { *out = r->af.w.l; return 0; }
        }
    }
    return parse_u32(s, 16, out);
}

static void format_hex_bytes(const uint8_t *raw, int len, char *out, size_t cap)
{
    size_t pos = 0;
    int i;
    if (!out || cap == 0) return;
    out[0] = '\0';
    for (i = 0; i < len && i < 6; i++) {
        int n = snprintf(out + pos, cap - pos, "%s%02X", i > 0 ? " " : "", raw[i]);
        if (n > 0 && (size_t)n < cap - pos) {
            pos += (size_t)n;
        }
    }
}

typedef struct {
    uint16_t pc;
    uint8_t page;
    uint16_t af, bc, de, hl, sp;
    uint32_t clock;
    uint8_t bytes[6];
} TraceEntry;

typedef struct {
    TraceEntry *entries;
    uint32_t cap;
    uint32_t head;
    uint32_t count;
    uint64_t total_steps;
    int bp_id;
    int dumped_after_crash;
} TraceBuffer;

static int trace_bp_callback(TilemCalc *calc, dword addr, void *data)
{
    TraceBuffer *tb = (TraceBuffer *)data;
    TraceEntry *e;
    dword total_mem;
    int k;
    if (!tb || !tb->entries || tb->cap == 0) {
        return 0;
    }
    e = &tb->entries[tb->head];
    e->pc = (uint16_t)(addr & 0xFFFFu);
    e->page = (uint8_t)calc->mempagemap[(e->pc >> 14) & 3u];
    e->af = calc->z80.r.af.w.l;
    e->bc = calc->z80.r.bc.w.l;
    e->de = calc->z80.r.de.w.l;
    e->hl = calc->z80.r.hl.w.l;
    e->sp = calc->z80.r.sp.w.l;
    e->clock = (uint32_t)calc->z80.clock;
    total_mem = calc->hw.romsize + calc->hw.ramsize;
    for (k = 0; k < 6; k++) {
        dword pa = calc->hw.mem_ltop(calc, (uint16_t)(e->pc + (uint16_t)k));
        e->bytes[k] = (pa < total_mem) ? calc->mem[pa] : 0;
    }
    tb->head = (tb->head + 1u) % tb->cap;
    if (tb->count < tb->cap) {
        tb->count++;
    }
    tb->total_steps++;
    return 0; /* never stop execution */
}

static void emit_trace_dump(FILE *out, const TraceBuffer *tb, uint32_t max_entries,
                            const Ti84SymTable *syms, int json_mode)
{
    uint32_t n = tb ? tb->count : 0;
    uint32_t start_idx, i;
    if (max_entries > 0 && max_entries < n) {
        n = max_entries;
    }
    start_idx = (tb && tb->cap > 0) ? ((tb->head + tb->cap - n) % tb->cap) : 0;

    if (json_mode) {
        fprintf(out, "{\"type\":\"trace\",\"count\":%u,\"total_steps\":%llu,\"entries\":[",
                (unsigned)n, (unsigned long long)(tb ? tb->total_steps : 0));
        for (i = 0; i < n; i++) {
            const TraceEntry *e = &tb->entries[(start_idx + i) % tb->cap];
            BufReadCtx bctx = { e->pc, e->bytes, 6 };
            char mnem[96], cmt[96], hex[24];
            uint8_t raw[6];
            int len = ti84_z80_disasm(e->pc, read_buf_byte, &bctx, syms, 1,
                                      mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
            format_hex_bytes(raw, len, hex, sizeof(hex));
            if (i > 0) fputc(',', out);
            fprintf(out,
                    "{\"page\":\"%02X\",\"pc\":\"%04X\",\"bytes\":\"%s\",\"insn\":",
                    (unsigned)e->page, (unsigned)e->pc, hex);
            json_escape(out, mnem);
            if (cmt[0]) {
                fputs(",\"comment\":", out);
                json_escape(out, cmt);
            }
            fprintf(out,
                    ",\"AF\":\"%04X\",\"BC\":\"%04X\",\"DE\":\"%04X\","
                    "\"HL\":\"%04X\",\"SP\":\"%04X\",\"clock\":%u}",
                    (unsigned)e->af, (unsigned)e->bc, (unsigned)e->de,
                    (unsigned)e->hl, (unsigned)e->sp, (unsigned)e->clock);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Trace (%u of %llu total instructions):\n",
            (unsigned)n, (unsigned long long)(tb ? tb->total_steps : 0));
    for (i = 0; i < n; i++) {
        const TraceEntry *e = &tb->entries[(start_idx + i) % tb->cap];
        BufReadCtx bctx = { e->pc, e->bytes, 6 };
        char mnem[96], cmt[96], hex[24];
        uint8_t raw[6];
        int len = ti84_z80_disasm(e->pc, read_buf_byte, &bctx, syms, 1,
                                  mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
        format_hex_bytes(raw, len, hex, sizeof(hex));
        fprintf(out, "  [%02X:%04X] %-14s %-22s AF=%04X BC=%04X DE=%04X HL=%04X SP=%04X%s%s\n",
                (unsigned)e->page, (unsigned)e->pc, hex, mnem,
                (unsigned)e->af, (unsigned)e->bc, (unsigned)e->de,
                (unsigned)e->hl, (unsigned)e->sp,
                cmt[0] ? "  ; " : "", cmt);
    }
}

typedef struct {
    uint16_t pc;
    uint8_t page;
    uint16_t af, bc, de, hl, ix, iy, sp;
    uint32_t clock;
    uint8_t bytes[6];
} BreakLogHit;

typedef struct {
    BreakLogHit *hits;
    uint32_t count;
    uint32_t cap;
    uint32_t total_hits;
    int bp_ids[MAX_BREAKPOINTS];
    int n_bps;
} BreakLogState;

typedef struct {
    BreakLogState *state;
    uint32_t max_hits;
    uint32_t seen;
} BreakLogHook;

static int break_log_callback(TilemCalc *calc, dword addr, void *data)
{
    BreakLogHook *hk = (BreakLogHook *)data;
    BreakLogState *st;
    if (!hk || !hk->state) return 0;
    st = hk->state;
    hk->seen++;
    st->total_hits++;
    if (hk->seen > hk->max_hits) {
        return 0;
    }
    if (st->count == st->cap) {
        uint32_t new_cap = st->cap ? st->cap * 2u : 32u;
        BreakLogHit *nh = (BreakLogHit *)realloc(st->hits, (size_t)new_cap * sizeof(BreakLogHit));
        if (!nh) return 0;
        st->hits = nh;
        st->cap = new_cap;
    }
    {
        BreakLogHit *h = &st->hits[st->count++];
        dword total_mem = calc->hw.romsize + calc->hw.ramsize;
        int k;
        h->pc = (uint16_t)(addr & 0xFFFFu);
        h->page = (uint8_t)calc->mempagemap[(h->pc >> 14) & 3u];
        h->af = calc->z80.r.af.w.l;
        h->bc = calc->z80.r.bc.w.l;
        h->de = calc->z80.r.de.w.l;
        h->hl = calc->z80.r.hl.w.l;
        h->ix = calc->z80.r.ix.w.l;
        h->iy = calc->z80.r.iy.w.l;
        h->sp = calc->z80.r.sp.w.l;
        h->clock = (uint32_t)calc->z80.clock;
        for (k = 0; k < 6; k++) {
            dword pa = calc->hw.mem_ltop(calc, (uint16_t)(h->pc + (uint16_t)k));
            h->bytes[k] = (pa < total_mem) ? calc->mem[pa] : 0;
        }
    }
    return 0; /* non-stopping */
}

static void emit_break_log(FILE *out, const BreakLogState *st,
                           const Ti84SymTable *syms, int json_mode)
{
    uint32_t i;
    if (json_mode) {
        fprintf(out, "{\"type\":\"break_log\",\"count\":%u,\"total_hits\":%u,\"hits\":[",
                (unsigned)st->count, (unsigned)st->total_hits);
        for (i = 0; i < st->count; i++) {
            const BreakLogHit *h = &st->hits[i];
            BufReadCtx bctx = { h->pc, h->bytes, 6 };
            char mnem[96], cmt[96], hex[24];
            uint8_t raw[6];
            int len = ti84_z80_disasm(h->pc, read_buf_byte, &bctx, syms, 1,
                                      mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
            const char *sym = syms ? ti84_symtab_find_addr(syms, h->pc, 0) : NULL;
            format_hex_bytes(raw, len, hex, sizeof(hex));
            if (i > 0) fputc(',', out);
            fprintf(out, "{\"page\":\"%02X\",\"pc\":\"%04X\"", (unsigned)h->page, (unsigned)h->pc);
            if (sym) {
                fputs(",\"sym\":", out);
                json_escape(out, sym);
            }
            fprintf(out, ",\"bytes\":\"%s\",\"insn\":", hex);
            json_escape(out, mnem);
            fprintf(out,
                    ",\"AF\":\"%04X\",\"BC\":\"%04X\",\"DE\":\"%04X\","
                    "\"HL\":\"%04X\",\"IX\":\"%04X\",\"IY\":\"%04X\","
                    "\"SP\":\"%04X\",\"clock\":%u}",
                    (unsigned)h->af, (unsigned)h->bc, (unsigned)h->de,
                    (unsigned)h->hl, (unsigned)h->ix, (unsigned)h->iy,
                    (unsigned)h->sp, (unsigned)h->clock);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Break-log hits (%u logged, %u total):\n",
            (unsigned)st->count, (unsigned)st->total_hits);
    for (i = 0; i < st->count; i++) {
        const BreakLogHit *h = &st->hits[i];
        BufReadCtx bctx = { h->pc, h->bytes, 6 };
        char mnem[96], cmt[96], hex[24];
        uint8_t raw[6];
        int len = ti84_z80_disasm(h->pc, read_buf_byte, &bctx, syms, 1,
                                  mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
        const char *sym = syms ? ti84_symtab_find_addr(syms, h->pc, 0) : NULL;
        format_hex_bytes(raw, len, hex, sizeof(hex));
        fprintf(out, "  #%u [%02X:%04X%s%s] %-14s %-22s AF=%04X BC=%04X DE=%04X HL=%04X SP=%04X\n",
                (unsigned)(i + 1u), (unsigned)h->page, (unsigned)h->pc,
                sym ? " " : "", sym ? sym : "",
                hex, mnem, (unsigned)h->af, (unsigned)h->bc,
                (unsigned)h->de, (unsigned)h->hl, (unsigned)h->sp);
    }
}

static void emit_disasm(FILE *out, TilemCalc *calc, uint16_t start_addr, uint32_t count,
                        const Ti84SymTable *syms, int json_mode)
{
    uint16_t pc = start_addr;
    uint32_t i;

    if (json_mode) {
        fprintf(out, "{\"type\":\"disasm\",\"addr\":\"%04X\",\"count\":%u,\"instructions\":[",
                (unsigned)start_addr, (unsigned)count);
        for (i = 0; i < count; i++) {
            uint8_t page = (uint8_t)calc->mempagemap[(pc >> 14) & 3u];
            char mnem[96], cmt[96], hex[24];
            uint8_t raw[6];
            int len = ti84_z80_disasm(pc, read_z80_byte, calc, syms, 1,
                                      mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
            const char *sym = syms ? ti84_symtab_find_addr(syms, pc, 0) : NULL;
            format_hex_bytes(raw, len, hex, sizeof(hex));
            if (i > 0) fputc(',', out);
            fprintf(out, "{\"page\":\"%02X\",\"addr\":\"%04X\"", (unsigned)page, (unsigned)pc);
            if (sym) {
                fputs(",\"label\":", out);
                json_escape(out, sym);
            }
            fprintf(out, ",\"bytes\":\"%s\",\"insn\":", hex);
            json_escape(out, mnem);
            if (cmt[0]) {
                fputs(",\"comment\":", out);
                json_escape(out, cmt);
            }
            fputc('}', out);
            pc = (uint16_t)(pc + (uint16_t)len);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Disassembly at $%04X (%u instructions):\n",
            (unsigned)start_addr, (unsigned)count);
    for (i = 0; i < count; i++) {
        uint8_t page = (uint8_t)calc->mempagemap[(pc >> 14) & 3u];
        char mnem[96], cmt[96], hex[24];
        uint8_t raw[6];
        int len = ti84_z80_disasm(pc, read_z80_byte, calc, syms, 1,
                                  mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
        const char *sym = syms ? ti84_symtab_find_addr(syms, pc, 0) : NULL;
        format_hex_bytes(raw, len, hex, sizeof(hex));
        if (sym) {
            fprintf(out, "%s:\n", sym);
        }
        fprintf(out, "  [%02X:%04X] %-14s %-24s%s%s\n",
                (unsigned)page, (unsigned)pc, hex, mnem,
                cmt[0] ? " ; " : "", cmt);
        pc = (uint16_t)(pc + (uint16_t)len);
    }
}

static void emit_disasm_page(FILE *out, const TilemCalc *calc, uint32_t page,
                             uint16_t start_addr, uint32_t count,
                             const Ti84SymTable *syms, int json_mode)
{
    uint16_t base = (start_addr >= 0x4000u && start_addr < 0x8000u) ? 0x4000u : 0x0000u;
    FlashPageReadCtx fctx = { calc, page, base };
    uint16_t pc = start_addr;
    uint32_t i;

    if (json_mode) {
        fprintf(out, "{\"type\":\"disasm_page\",\"page\":\"%02X\",\"addr\":\"%04X\",\"count\":%u,\"instructions\":[",
                (unsigned)page, (unsigned)start_addr, (unsigned)count);
        for (i = 0; i < count; i++) {
            char mnem[96], cmt[96], hex[24];
            uint8_t raw[6];
            int len = ti84_z80_disasm(pc, read_flash_page_byte, &fctx, syms, 1,
                                      mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
            format_hex_bytes(raw, len, hex, sizeof(hex));
            if (i > 0) fputc(',', out);
            fprintf(out, "{\"page\":\"%02X\",\"addr\":\"%04X\",\"bytes\":\"%s\",\"insn\":",
                    (unsigned)page, (unsigned)pc, hex);
            json_escape(out, mnem);
            if (cmt[0]) {
                fputs(",\"comment\":", out);
                json_escape(out, cmt);
            }
            fputc('}', out);
            pc = (uint16_t)(pc + (uint16_t)len);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Disassembly of Flash page $%02X at $%04X (%u instructions):\n",
            (unsigned)page, (unsigned)start_addr, (unsigned)count);
    for (i = 0; i < count; i++) {
        char mnem[96], cmt[96], hex[24];
        uint8_t raw[6];
        int len = ti84_z80_disasm(pc, read_flash_page_byte, &fctx, syms, 1,
                                  mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
        format_hex_bytes(raw, len, hex, sizeof(hex));
        fprintf(out, "  [%02X:%04X] %-14s %-24s%s%s\n",
                (unsigned)page, (unsigned)pc, hex, mnem,
                cmt[0] ? " ; " : "", cmt);
        pc = (uint16_t)(pc + (uint16_t)len);
    }
}

static void emit_stack(FILE *out, TilemCalc *calc, uint32_t words,
                       const Ti84SymTable *syms, int json_mode)
{
    uint16_t sp = calc->z80.r.sp.w.l;
    uint32_t i;

    if (json_mode) {
        fprintf(out, "{\"type\":\"stack\",\"SP\":\"%04X\",\"words\":[", (unsigned)sp);
        for (i = 0; i < words; i++) {
            uint16_t a = (uint16_t)(sp + (uint16_t)(i * 2u));
            uint8_t lo = read_z80_byte(a, calc);
            uint8_t hi = read_z80_byte((uint16_t)(a + 1u), calc);
            uint16_t val = (uint16_t)(lo | ((uint16_t)hi << 8));
            const char *sym = syms ? ti84_symtab_find_addr(syms, val, 0) : NULL;
            if (i > 0) fputc(',', out);
            fprintf(out, "{\"offset\":%u,\"addr\":\"%04X\",\"value\":\"%04X\"",
                    (unsigned)(i * 2u), (unsigned)a, (unsigned)val);
            if (sym) {
                fputs(",\"sym\":", out);
                json_escape(out, sym);
            }
            fputc('}', out);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Stack dump at SP=$%04X (%u words):\n", (unsigned)sp, (unsigned)words);
    for (i = 0; i < words; i++) {
        uint16_t a = (uint16_t)(sp + (uint16_t)(i * 2u));
        uint8_t lo = read_z80_byte(a, calc);
        uint8_t hi = read_z80_byte((uint16_t)(a + 1u), calc);
        uint16_t val = (uint16_t)(lo | ((uint16_t)hi << 8));
        const char *sym = syms ? ti84_symtab_find_addr(syms, val, 0) : NULL;
        if (sym) {
            fprintf(out, "  [SP+%02X / $%04X] = $%04X  (%s)\n",
                    (unsigned)(i * 2u), (unsigned)a, (unsigned)val, sym);
        } else {
            fprintf(out, "  [SP+%02X / $%04X] = $%04X\n",
                    (unsigned)(i * 2u), (unsigned)a, (unsigned)val);
        }
    }
}

static void emit_regs(FILE *out, TilemCalc *calc, const Ti84SymTable *syms, int json_mode)
{
    const TilemZ80Regs *r = &calc->z80.r;
    byte f = r->af.b.l;
    byte r_reg = (byte)((r->ir.b.l & 0x7Fu) | (r->r7 & 0x80u));
    uint8_t pc_page = (uint8_t)calc->mempagemap[(r->pc.w.l >> 14) & 3u];
    char mnem[96], cmt[96], hex[24];
    uint8_t raw[6];
    int insn_len = ti84_z80_disasm(r->pc.w.l, read_z80_byte, calc, syms, 1,
                                   mnem, sizeof(mnem), cmt, sizeof(cmt), raw);
    format_hex_bytes(raw, insn_len, hex, sizeof(hex));

    if (json_mode) {
        fprintf(out,
                "{\"type\":\"regs\",\"AF\":\"%04X\",\"BC\":\"%04X\",\"DE\":\"%04X\","
                "\"HL\":\"%04X\",\"IX\":\"%04X\",\"IY\":\"%04X\",\"SP\":\"%04X\","
                "\"PC\":\"%04X\",\"AF2\":\"%04X\",\"BC2\":\"%04X\",\"DE2\":\"%04X\","
                "\"HL2\":\"%04X\",\"I\":\"%02X\",\"R\":\"%02X\",\"IFF1\":%d,\"IFF2\":%d,"
                "\"IM\":%d,\"halted\":%d,\"clock\":%u,"
                "\"flags\":{\"S\":%d,\"Z\":%d,\"H\":%d,\"PV\":%d,\"N\":%d,\"C\":%d},"
                "\"pages\":[%u,%u,%u,%u],\"pc_page\":\"%02X\",\"pc_bytes\":\"%s\",\"pc_insn\":",
                r->af.w.l, r->bc.w.l, r->de.w.l, r->hl.w.l,
                r->ix.w.l, r->iy.w.l, r->sp.w.l, r->pc.w.l,
                r->af2.w.l, r->bc2.w.l, r->de2.w.l, r->hl2.w.l,
                r->ir.b.h, r_reg, r->iff1, r->iff2, r->im,
                calc->z80.halted ? 1 : 0, (unsigned)calc->z80.clock,
                (f & 0x80) ? 1 : 0, (f & 0x40) ? 1 : 0, (f & 0x10) ? 1 : 0,
                (f & 0x04) ? 1 : 0, (f & 0x02) ? 1 : 0, (f & 0x01) ? 1 : 0,
                calc->mempagemap[0], calc->mempagemap[1],
                calc->mempagemap[2], calc->mempagemap[3],
                (unsigned)pc_page, hex);
        json_escape(out, mnem);
        fputc('}', out);
        return;
    }

    fprintf(out, "Z80 Registers:\n");
    fprintf(out, "  AF=%04X  BC=%04X  DE=%04X  HL=%04X  (flags: S=%d Z=%d H=%d PV=%d N=%d C=%d)\n",
            r->af.w.l, r->bc.w.l, r->de.w.l, r->hl.w.l,
            (f & 0x80) ? 1 : 0, (f & 0x40) ? 1 : 0, (f & 0x10) ? 1 : 0,
            (f & 0x04) ? 1 : 0, (f & 0x02) ? 1 : 0, (f & 0x01) ? 1 : 0);
    fprintf(out, "  IX=%04X  IY=%04X  SP=%04X  PC=%04X\n",
            r->ix.w.l, r->iy.w.l, r->sp.w.l, r->pc.w.l);
    fprintf(out, "  AF'=%04X BC'=%04X DE'=%04X HL'=%04X\n",
            r->af2.w.l, r->bc2.w.l, r->de2.w.l, r->hl2.w.l);
    fprintf(out, "  I=%02X  R=%02X  IFF1=%d  IFF2=%d  IM=%d  HALT=%d  CLOCK=%u\n",
            r->ir.b.h, r_reg, r->iff1, r->iff2, r->im,
            calc->z80.halted ? 1 : 0, (unsigned)calc->z80.clock);
    fprintf(out, "  Pages: [0000]=%02X  [4000]=%02X  [8000]=%02X  [C000]=%02X\n",
            calc->mempagemap[0], calc->mempagemap[1],
            calc->mempagemap[2], calc->mempagemap[3]);
    fprintf(out, "  Next:  [%02X:%04X] %-14s %s%s%s\n",
            (unsigned)pc_page, (unsigned)r->pc.w.l, hex, mnem,
            cmt[0] ? " ; " : "", cmt);
}

static void emit_mem_dump(FILE *out, TilemCalc *calc, uint32_t addr, uint32_t len, int json_mode)
{
    dword total_mem = calc->hw.romsize + calc->hw.ramsize;
    uint32_t i;

    if (json_mode) {
        fprintf(out, "{\"type\":\"mem\",\"addr\":\"%04X\",\"len\":%u,\"hex\":\"",
                addr & 0xFFFFu, (unsigned)len);
        for (i = 0; i < len; i++) {
            dword pa = calc->hw.mem_ltop(calc, (addr + i) & 0xFFFFu);
            byte v = (pa < total_mem) ? calc->mem[pa] : 0;
            fprintf(out, "%02X", v);
        }
        fputs("\",\"ascii\":", out);
        {
            char *ascii = (char *)malloc((size_t)len + 1);
            if (ascii) {
                for (i = 0; i < len; i++) {
                    dword pa = calc->hw.mem_ltop(calc, (addr + i) & 0xFFFFu);
                    byte v = (pa < total_mem) ? calc->mem[pa] : 0;
                    ascii[i] = (v >= 0x20 && v <= 0x7E) ? (char)v : '.';
                }
                ascii[len] = '\0';
                json_escape(out, ascii);
                free(ascii);
            } else {
                fputs("\"\"", out);
            }
        }
        fputc('}', out);
        return;
    }

    fprintf(out, "Memory dump $%04X (%u bytes):\n", addr & 0xFFFFu, (unsigned)len);
    for (i = 0; i < len; i += 16) {
        uint32_t j;
        fprintf(out, "  %04X: ", (addr + i) & 0xFFFFu);
        for (j = 0; j < 16; j++) {
            if (i + j < len) {
                dword pa = calc->hw.mem_ltop(calc, (addr + i + j) & 0xFFFFu);
                byte v = (pa < total_mem) ? calc->mem[pa] : 0;
                fprintf(out, "%02X ", v);
            } else {
                fputs("   ", out);
            }
        }
        fputs(" |", out);
        for (j = 0; j < 16 && i + j < len; j++) {
            dword pa = calc->hw.mem_ltop(calc, (addr + i + j) & 0xFFFFu);
            byte v = (pa < total_mem) ? calc->mem[pa] : 0;
            fputc((v >= 0x20 && v <= 0x7E) ? (char)v : '.', out);
        }
        fputs("|\n", out);
    }
}

static void emit_search(FILE *out, TilemCalc *calc, const byte *needle, size_t nlen,
                        const char *label, int json_mode)
{
    dword total_mem = calc->hw.romsize + calc->hw.ramsize;
    dword rom_pages = calc->hw.romsize / 0x4000u;
    dword pos;
    size_t matches = 0;
    const size_t max_matches = 128;

    if (json_mode) {
        fprintf(out, "{\"type\":\"search\",\"query\":");
        json_escape(out, label);
        fputs(",\"matches\":[", out);
    } else {
        fprintf(out, "Search results for %s (%zu bytes):\n", label, nlen);
    }

    if (nlen <= total_mem) {
        for (pos = 0; pos <= total_mem - nlen; pos++) {
            if (memcmp(calc->mem + pos, needle, nlen) == 0) {
                dword page = pos / 0x4000u;
                dword off = pos % 0x4000u;
                int is_ram = (pos >= calc->hw.romsize);
                const char *kind = is_ram ? "ram" : "flash";
                dword logical = calc->hw.mem_ptol ? calc->hw.mem_ptol(calc, pos) : 0xFFFFFFFFu;
                if (is_ram) {
                    page = (pos - calc->hw.romsize) / 0x4000u;
                }
                if (json_mode) {
                    if (matches > 0) {
                        fputc(',', out);
                    }
                    fprintf(out,
                            "{\"kind\":\"%s\",\"page\":\"%02X\",\"offset\":\"%04X\","
                            "\"phys\":\"%06X\",\"logical\":",
                            kind, (unsigned)page, (unsigned)off, (unsigned)pos);
                    if (logical != 0xFFFFFFFFu) {
                        fprintf(out, "\"%04X\"", (unsigned)logical);
                    } else {
                        fputs("null", out);
                    }
                    fputc('}', out);
                } else {
                    if (logical != 0xFFFFFFFFu) {
                        fprintf(out, "  %-5s page %02X +%04X (phys %06X, logical %04X)\n",
                                kind, (unsigned)page, (unsigned)off, (unsigned)pos, (unsigned)logical);
                    } else {
                        fprintf(out, "  %-5s page %02X +%04X (phys %06X)\n",
                                kind, (unsigned)page, (unsigned)off, (unsigned)pos);
                    }
                }
                matches++;
                if (matches >= max_matches) {
                    break;
                }
            }
        }
    }

    (void)rom_pages;
    if (json_mode) {
        fprintf(out, "],\"count\":%zu}", matches);
    } else if (matches == 0) {
        fputs("  (no matches)\n", out);
    } else {
        fprintf(out, "  Total matches reported: %zu%s\n",
                matches, matches >= max_matches ? " (capped)" : "");
    }
}

static void emit_screen_text(FILE *out, TilemCalc *calc, int json_mode)
{
    char rows[TI84_TEXT_ROWS][TI84_TEXT_COLS + 1];
    int r;
    ti84_read_text_shadow(calc, rows);

    if (json_mode) {
        fprintf(out, "{\"type\":\"screen_text\",\"addr\":\"%04X\",\"rows\":[",
                TI84_TEXT_SHADOW_ADDR);
        for (r = 0; r < TI84_TEXT_ROWS; r++) {
            if (r > 0) {
                fputc(',', out);
            }
            json_escape(out, rows[r]);
        }
        fputs("]}", out);
        return;
    }

    fprintf(out, "Screen textShadow ($%04X-$%04X, 16x8):\n",
            TI84_TEXT_SHADOW_ADDR, TI84_TEXT_SHADOW_ADDR + TI84_TEXT_SIZE - 1);
    fputs("  +----------------+\n", out);
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        fprintf(out, "  |%s|\n", rows[r]);
    }
    fputs("  +----------------+\n", out);
}

static int emit_screen_ocr(FILE *out, TilemCalc *calc, int json_mode)
{
    Ti84OcrResult res;
    int r, i;

    if (ti84_ocr_lcd(calc, &res) != 0) {
        return -1;
    }

    if (json_mode) {
        fputs("{\"type\":\"screen_ocr\",\"rows\":[", out);
        for (r = 0; r < TI84_TEXT_ROWS; r++) {
            if (r > 0) {
                fputc(',', out);
            }
            json_escape(out, res.rows[r]);
        }
        fputs("],\"highlighted\":[", out);
        for (i = 0; i < res.highlighted_count; i++) {
            if (i > 0) {
                fputc(',', out);
            }
            fprintf(out, "{\"row\":%d,\"col\":%d,\"text\":",
                    res.highlighted[i].row, res.highlighted[i].col);
            json_escape(out, res.highlighted[i].text);
            fputc('}', out);
        }
        fputs("]}", out);
        return 0;
    }

    fputs("Screen LCD OCR (96x64 -> 16x8):\n", out);
    fputs("  +----------------+\n", out);
    for (r = 0; r < TI84_TEXT_ROWS; r++) {
        fprintf(out, "  |%s|\n", res.rows[r]);
    }
    fputs("  +----------------+\n", out);
    if (res.highlighted_count == 0) {
        fputs("Highlighted: (none)\n", out);
    } else {
        fputs("Highlighted:\n", out);
        for (i = 0; i < res.highlighted_count; i++) {
            fprintf(out, "  row %d col %d: \"%s\"\n",
                    res.highlighted[i].row, res.highlighted[i].col,
                    res.highlighted[i].text);
        }
    }
    return 0;
}

typedef struct {
    uint32_t elapsed_ms;
    uint32_t max_ms;
    const char *stop;
    char stop_buf[128];
    dword raw_stop;
    dword exception;
    word pc;
} WaitIdleResult;

static int lcd_frames_equal(const TilemLCDBuffer *a, const TilemLCDBuffer *b)
{
    int y;
    if (a->width != b->width || a->height != b->height || a->contrast != b->contrast) {
        return 0;
    }
    if (a->contrast == 0) {
        /* When LCD is off or halted without poweronhalt, tilem_lcd_get_frame1 returns
         * early with contrast == 0 without writing buf->data (leaving uninitialized memory). */
        return 1;
    }
    if (!a->data || !b->data) {
        return a->data == b->data;
    }
    /* Compare visible width bytes per row so rowstride padding never causes false diffs. */
    for (y = 0; y < a->height; y++) {
        if (memcmp(a->data + (size_t)y * a->rowstride,
                   b->data + (size_t)y * b->rowstride,
                   (size_t)a->width) != 0) {
            return 0;
        }
    }
    return 1;
}

static int run_wait_idle(TilemCalc *calc, uint32_t max_ms, WaitIdleResult *out)
{
    TilemLCDBuffer *prev = NULL;
    TilemLCDBuffer *curr = NULL;
    uint32_t elapsed_ms = 0;
    int has_prev = 0;
    int idle_slices = 0;
    dword raw_stop = 0;
    dword exc = 0;

    prev = tilem_lcd_buffer_new();
    curr = tilem_lcd_buffer_new();
    if (!prev || !curr) {
        if (prev) tilem_lcd_buffer_free(prev);
        if (curr) tilem_lcd_buffer_free(curr);
        return -1;
    }

    snprintf(out->stop_buf, sizeof(out->stop_buf), "timeout");

    while (elapsed_ms < max_ms) {
        uint32_t slice_ms = max_ms - elapsed_ms;
        int remaining_us = 0;
        dword stop;

        if (slice_ms > WAIT_IDLE_SLICE_MS) {
            slice_ms = WAIT_IDLE_SLICE_MS;
        }
        stop = tilem_z80_run_time(calc, (int)(slice_ms * 1000u), &remaining_us);
        elapsed_ms += slice_ms;

        if (stop & WAIT_STOP_MASK) {
            raw_stop = stop;
            exc = calc->z80.exception;
            format_exception_reason(stop, exc, out->stop_buf, sizeof(out->stop_buf));
            break;
        }

        tilem_lcd_get_frame1(calc, curr);
        if (calc->z80.halted != 0) {
            if (has_prev && lcd_frames_equal(prev, curr)) {
                idle_slices++;
            } else {
                idle_slices = 1;
            }
            if (idle_slices >= WAIT_IDLE_CONSECUTIVE_SLICES) {
                snprintf(out->stop_buf, sizeof(out->stop_buf), "idle");
                break;
            }
        } else {
            idle_slices = 0;
        }

        {
            TilemLCDBuffer *tmp = prev;
            prev = curr;
            curr = tmp;
            has_prev = 1;
        }
    }

    tilem_lcd_buffer_free(prev);
    tilem_lcd_buffer_free(curr);

    out->elapsed_ms = elapsed_ms;
    out->max_ms = max_ms;
    out->stop = out->stop_buf;
    out->raw_stop = raw_stop;
    out->exception = exc;
    out->pc = calc->z80.r.pc.w.l;
    return 0;
}

static int run_key_tap(TilemCalc *calc, const char *name, int hold_ms,
                       int auto_wait, WaitIdleResult *wait_out,
                       dword *stop_out, dword *exc_out)
{
    int sc = ti84_key_from_name(name);
    int remaining = 0;
    dword stop;
    dword exc;

    if (stop_out) {
        *stop_out = 0;
    }
    if (exc_out) {
        *exc_out = 0;
    }
    if (sc < 0) {
        fprintf(stderr, "ti84emu: unknown key name '%s' (use --list-keys)\n", name);
        return -1;
    }
    tilem_keypad_press_key(calc, sc);
    stop = tilem_z80_run_time(calc, hold_ms * 1000, &remaining);
    exc = calc->z80.exception;
    tilem_keypad_release_key(calc, sc);

    if (stop & WAIT_STOP_MASK) {
        if (stop_out) {
            *stop_out = stop;
        }
        if (exc_out) {
            *exc_out = exc;
        }
        /* Do not enter auto_wait: another run call would clear z80->exception and run past crash. */
        if (wait_out) {
            wait_out->elapsed_ms = 0;
            wait_out->max_ms = auto_wait ? DEFAULT_WAIT_IDLE_MS : 0;
            wait_out->raw_stop = stop;
            wait_out->exception = exc;
            wait_out->pc = calc->z80.r.pc.w.l;
            format_exception_reason(stop, exc, wait_out->stop_buf, sizeof(wait_out->stop_buf));
            wait_out->stop = wait_out->stop_buf;
        }
        return 0;
    }

    if (auto_wait) {
        WaitIdleResult wr;
        if (run_wait_idle(calc, DEFAULT_WAIT_IDLE_MS, &wr) != 0) {
            return -1;
        }
        if (stop_out) {
            *stop_out = wr.raw_stop;
        }
        if (exc_out) {
            *exc_out = wr.exception;
        }
        if (wait_out) {
            *wait_out = wr;
            wait_out->stop = wait_out->stop_buf;
        }
    }
    return 0;
}

static int run_key_sequence(TilemCalc *calc, const char *seq, int hold_ms,
                            int auto_wait, uint32_t *total_wait_ms,
                            char *last_wait_stop, size_t last_wait_stop_len,
                            dword *stop_out, dword *exc_out)
{
    char *copy = strdup(seq);
    char *save_tok = NULL;
    char *tok;
    if (total_wait_ms) {
        *total_wait_ms = 0;
    }
    if (last_wait_stop && last_wait_stop_len > 0) {
        last_wait_stop[0] = '\0';
    }
    if (stop_out) {
        *stop_out = 0;
    }
    if (exc_out) {
        *exc_out = 0;
    }
    if (!copy) {
        return -1;
    }
    tok = strtok_r(copy, ",", &save_tok);
    while (tok) {
        /* Support simultaneous chord with '+' (e.g. 2ND+UP) */
        int scancodes[8];
        int count = 0;
        char *save_plus = NULL;
        char *part = strtok_r(tok, "+", &save_plus);
        int i, remaining = 0;
        dword stop;
        dword exc;
        while (part && count < 8) {
            int sc = ti84_key_from_name(part);
            if (sc < 0) {
                fprintf(stderr, "ti84emu: unknown key name '%s' in --keys\n", part);
                free(copy);
                return -1;
            }
            scancodes[count++] = sc;
            part = strtok_r(NULL, "+", &save_plus);
        }
        for (i = 0; i < count; i++) {
            tilem_keypad_press_key(calc, scancodes[i]);
        }
        stop = tilem_z80_run_time(calc, hold_ms * 1000, &remaining);
        exc = calc->z80.exception;
        for (i = 0; i < count; i++) {
            tilem_keypad_release_key(calc, scancodes[i]);
        }
        if (stop & WAIT_STOP_MASK) {
            if (stop_out) {
                *stop_out = stop;
            }
            if (exc_out) {
                *exc_out = exc;
            }
            if (last_wait_stop && last_wait_stop_len > 0) {
                format_exception_reason(stop, exc, last_wait_stop, last_wait_stop_len);
            }
            break;
        }
        if (auto_wait) {
            WaitIdleResult wr;
            if (run_wait_idle(calc, DEFAULT_WAIT_IDLE_MS, &wr) != 0) {
                free(copy);
                return -1;
            }
            if (total_wait_ms) {
                *total_wait_ms += wr.elapsed_ms;
            }
            if (last_wait_stop && last_wait_stop_len > 0) {
                snprintf(last_wait_stop, last_wait_stop_len, "%s", wr.stop_buf);
            }
            if (stop_out) {
                *stop_out = wr.raw_stop;
            }
            if (exc_out) {
                *exc_out = wr.exception;
            }
            if (wr.raw_stop & WAIT_STOP_MASK) {
                /* Stop sequence immediately on breakpoint / exception / invalid / undocumented instruction. */
                break;
            }
        }
        tok = strtok_r(NULL, ",", &save_tok);
    }
    free(copy);
    return 0;
}

int main(int argc, char **argv)
{
    const char *rom_path = NULL;
    const char *sav_path = NULL;
    const char *model_arg = "ti84p";
    Ti84LoadMode load_mode = TI84_LOAD_MODE_RAM;
    int hold_ms = DEFAULT_HOLD_MS;
    int auto_wait = 0;
    int allow_crash = 0;
    int json_mode = 0;
    int list_keys = 0;
    int booted_context = 0;
    CrashState crash;
    memset(&crash, 0, sizeof(crash));

    const char *sym_files[MAX_SYM_FILES];
    int n_sym_files = 0;
    Ti84SymTable syms;
    ti84_symtab_init(&syms);

    int trace_enabled = 0;
    uint32_t trace_cap = DEFAULT_TRACE_CAP;
    TraceBuffer trace_buf;
    memset(&trace_buf, 0, sizeof(trace_buf));
    trace_buf.bp_id = -1;

    BreakLogState break_log;
    memset(&break_log, 0, sizeof(break_log));
    BreakLogHook break_log_hooks[MAX_BREAKPOINTS];
    int n_break_log_hooks = 0;

    Action *actions = NULL;
    size_t n_actions = 0;
    size_t cap_actions = (size_t)argc;

    FILE *rom_fp = NULL;
    FILE *sav_fp = NULL;
    TilemCalc *calc = NULL;
    int bp_ids[MAX_BREAKPOINTS];
    int n_bps = 0;
    int exit_code = 0;
    size_t i;

    actions = (Action *)calloc(cap_actions > 0 ? cap_actions : 1, sizeof(Action));
    if (!actions) {
        return 1;
    }

    for (i = 1; i < (size_t)argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_usage(stdout);
            free(actions);
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            puts("ti84emu " TI84EMU_VERSION);
            free(actions);
            return 0;
        } else if (strcmp(a, "--list-keys") == 0) {
            list_keys = 1;
        } else if (strcmp(a, "--auto-wait") == 0) {
            auto_wait = 1;
        } else if (strcmp(a, "--allow-crash") == 0) {
            allow_crash = 1;
        } else if (strcmp(a, "--json") == 0) {
            json_mode = 1;
        } else if (strcmp(a, "--quiet") == 0) {
            g_quiet = 1;
        } else if (strcmp(a, "--rom") == 0 && i + 1 < (size_t)argc) {
            rom_path = argv[++i];
        } else if (strcmp(a, "--sav") == 0 && i + 1 < (size_t)argc) {
            sav_path = argv[++i];
        } else if (strcmp(a, "--model") == 0 && i + 1 < (size_t)argc) {
            model_arg = argv[++i];
        } else if (strcmp(a, "--sym") == 0 && i + 1 < (size_t)argc) {
            if (n_sym_files >= MAX_SYM_FILES) {
                fprintf(stderr, "ti84emu: too many --sym files (max %d)\n", MAX_SYM_FILES);
                free(actions);
                return 2;
            }
            sym_files[n_sym_files++] = argv[++i];
        } else if (strcmp(a, "--trace") == 0) {
            trace_enabled = 1;
            if (i + 1 < (size_t)argc) {
                const char *next = argv[i + 1];
                if (next[0] != '-' || (next[0] == '-' && isdigit((unsigned char)next[1]))) {
                    uint32_t v = 0;
                    if (parse_u32(next, 10, &v) != 0 || v == 0 || v > MAX_TRACE_CAP) {
                        fprintf(stderr, "ti84emu: invalid --trace buffer size '%s' (1..%u)\n",
                                next, (unsigned)MAX_TRACE_CAP);
                        free(actions);
                        return 2;
                    }
                    trace_cap = v;
                    i++;
                }
            }
        } else if (strcmp(a, "--load-mode") == 0 && i + 1 < (size_t)argc) {
            const char *m = argv[++i];
            if (strcasecmp(m, "ram") != 0 && strcasecmp(m, "link") != 0) {
                fprintf(stderr, "ti84emu: invalid --load-mode '%s' (expected ram or link)\n", m);
                free(actions);
                return 2;
            }
            actions[n_actions++] = (Action){ ACT_LOAD_MODE, m };
        } else if (strcmp(a, "--hold-ms") == 0 && i + 1 < (size_t)argc) {
            uint32_t v = 0;
            if (parse_u32(argv[++i], 10, &v) != 0 || v == 0) {
                fprintf(stderr, "ti84emu: invalid --hold-ms value\n");
                free(actions);
                return 2;
            }
            hold_ms = (int)v;
        } else if (strcmp(a, "--load") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_LOAD, argv[++i] };
        } else if (strcmp(a, "--reset") == 0) {
            actions[n_actions++] = (Action){ ACT_RESET, NULL };
        } else if (strcmp(a, "--save-state") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_SAVE_STATE, argv[++i] };
        } else if (strcmp(a, "--break") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_BREAK, argv[++i] };
        } else if (strcmp(a, "--break-log") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_BREAK_LOG, argv[++i] };
        } else if (strcmp(a, "--clear-breaks") == 0) {
            actions[n_actions++] = (Action){ ACT_CLEAR_BREAKS, NULL };
        } else if (strcmp(a, "--run-cycles") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_RUN_CYCLES, argv[++i] };
        } else if (strcmp(a, "--run-ms") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_RUN_MS, argv[++i] };
        } else if (strcmp(a, "--wait-idle") == 0) {
            const char *opt_ms = NULL;
            if (i + 1 < (size_t)argc) {
                const char *next = argv[i + 1];
                /* Consume explicit max-ms token (including negative numbers like -5 for clean rejection),
                 * while leaving CLI flags like --screen-text untouched. */
                if (next[0] != '-' || (next[0] == '-' && isdigit((unsigned char)next[1]))) {
                    opt_ms = argv[++i];
                }
            }
            actions[n_actions++] = (Action){ ACT_WAIT_IDLE, opt_ms };
        } else if (strcmp(a, "--key") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_KEY, argv[++i] };
        } else if (strcmp(a, "--key-down") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_KEY_DOWN, argv[++i] };
        } else if (strcmp(a, "--key-up") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_KEY_UP, argv[++i] };
        } else if (strcmp(a, "--keys") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_KEYS, argv[++i] };
        } else if (strcmp(a, "--screen-text") == 0) {
            actions[n_actions++] = (Action){ ACT_SCREEN_TEXT, NULL };
        } else if (strcmp(a, "--screen-ocr") == 0) {
            actions[n_actions++] = (Action){ ACT_SCREEN_OCR, NULL };
        } else if (strcmp(a, "--screen-pbm") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_SCREEN_PBM, argv[++i] };
        } else if (strcmp(a, "--screen-png") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_SCREEN_PNG, argv[++i] };
        } else if (strcmp(a, "--regs") == 0) {
            actions[n_actions++] = (Action){ ACT_REGS, NULL };
        } else if (strcmp(a, "--mem") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_MEM, argv[++i] };
        } else if (strcmp(a, "--disasm") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_DISASM, argv[++i] };
        } else if (strcmp(a, "--disasm-page") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_DISASM_PAGE, argv[++i] };
        } else if (strcmp(a, "--dump-trace") == 0) {
            const char *opt_k = NULL;
            if (i + 1 < (size_t)argc) {
                const char *next = argv[i + 1];
                if (next[0] != '-' || (next[0] == '-' && isdigit((unsigned char)next[1]))) {
                    opt_k = argv[++i];
                }
            }
            actions[n_actions++] = (Action){ ACT_DUMP_TRACE, opt_k };
        } else if (strcmp(a, "--stack") == 0) {
            const char *opt_n = NULL;
            if (i + 1 < (size_t)argc) {
                const char *next = argv[i + 1];
                if (next[0] != '-' || (next[0] == '-' && isdigit((unsigned char)next[1]))) {
                    opt_n = argv[++i];
                }
            }
            actions[n_actions++] = (Action){ ACT_STACK, opt_n };
        } else if (strcmp(a, "--search") == 0 && i + 1 < (size_t)argc) {
            const char *q = argv[++i];
            if (strncmp(q, "hex:", 4) == 0) {
                actions[n_actions++] = (Action){ ACT_SEARCH_HEX, q + 4 };
            } else if (strncmp(q, "ascii:", 6) == 0) {
                actions[n_actions++] = (Action){ ACT_SEARCH_ASCII, q + 6 };
            } else {
                actions[n_actions++] = (Action){ ACT_SEARCH_ASCII, q };
            }
        } else if (strcmp(a, "--search-hex") == 0 && i + 1 < (size_t)argc) {
            actions[n_actions++] = (Action){ ACT_SEARCH_HEX, argv[++i] };
        } else {
            fprintf(stderr, "ti84emu: unknown option or missing argument: %s\n", a);
            print_usage(stderr);
            free(actions);
            return 2;
        }
    }

    if (list_keys) {
        ti84_list_keys(stdout, json_mode);
        free(actions);
        return 0;
    }

    if (!rom_path) {
        fprintf(stderr, "ti84emu: --rom <path> is required (use --help for usage)\n");
        free(actions);
        return 2;
    }

    char model_id = parse_model(model_arg);
    if (model_id == '\0') {
        fprintf(stderr, "ti84emu: unsupported model '%s'\n", model_arg);
        free(actions);
        return 2;
    }

    rom_fp = fopen(rom_path, "rb");
    if (!rom_fp) {
        fprintf(stderr, "ti84emu: failed to open ROM '%s': %s\n", rom_path, strerror(errno));
        free(actions);
        return 1;
    }
    if (sav_path) {
        sav_fp = fopen(sav_path, "rb");
        if (!sav_fp) {
            fprintf(stderr, "ti84emu: failed to open SAV '%s': %s\n", sav_path, strerror(errno));
            fclose(rom_fp);
            free(actions);
            return 1;
        }
    }

    calc = tilem_calc_new(model_id);
    if (!calc) {
        fprintf(stderr, "ti84emu: failed to initialize calculator model '%s'\n", model_arg);
        fclose(rom_fp);
        if (sav_fp) fclose(sav_fp);
        free(actions);
        return 1;
    }

    if (tilem_calc_load_state(calc, rom_fp, sav_fp) != 0) {
        fprintf(stderr, "ti84emu: failed to load ROM state from '%s'\n", rom_path);
        tilem_calc_free(calc);
        fclose(rom_fp);
        if (sav_fp) fclose(sav_fp);
        free(actions);
        return 1;
    }
    fclose(rom_fp);
    if (sav_fp) {
        fclose(sav_fp);
        booted_context = 1;
    }

    /* Break on hardware exceptions and invalid instructions, and set
     * TILEM_Z80_IGNORE_EXCEPTIONS so libtilemcore does NOT call tilem_calc_reset()
     * and wipe crashing PC/registers/RAM before forensics run.
     * Deliberately do NOT set TILEM_Z80_BREAK_UNDOCUMENTED. */
    calc->z80.emuflags |= TILEM_Z80_BREAK_EXCEPTIONS
                        | TILEM_Z80_IGNORE_EXCEPTIONS
                        | TILEM_Z80_BREAK_INVALID;

    for (i = 0; i < (size_t)n_sym_files; i++) {
        char sym_err[256];
        if (ti84_symtab_load_file(&syms, sym_files[i], sym_err, sizeof(sym_err)) < 0) {
            fprintf(stderr, "ti84emu: %s\n", sym_err);
            ti84_symtab_free(&syms);
            tilem_calc_free(calc);
            free(actions);
            return 1;
        }
    }

    if (trace_enabled) {
        trace_buf.entries = (TraceEntry *)calloc(trace_cap, sizeof(TraceEntry));
        if (!trace_buf.entries) {
            fprintf(stderr, "ti84emu: failed to allocate trace buffer (%u entries)\n",
                    (unsigned)trace_cap);
            ti84_symtab_free(&syms);
            tilem_calc_free(calc);
            free(actions);
            return 1;
        }
        trace_buf.cap = trace_cap;
        trace_buf.bp_id = tilem_z80_add_breakpoint(
            calc, TILEM_BREAK_MEM_EXEC, 0x0000u, 0xFFFFu, 0xFFFFu,
            trace_bp_callback, &trace_buf);
    }

    int emitted_count = 0;

    if (json_mode) {
        fputs("{\"model\":", stdout);
        json_escape(stdout, calc->hw.name);
        fputs(",\"rom\":", stdout);
        json_escape(stdout, rom_path);
        fprintf(stdout, ",\"rom_size\":%u,\"ram_size\":%u,\"results\":[",
                (unsigned)calc->hw.romsize, (unsigned)calc->hw.ramsize);
    }

    #define JSON_SEP() do { if (json_mode) { if (emitted_count > 0) fputc(',', stdout); emitted_count++; } } while (0)
    #define JSON_ERR(msg) do { if (json_mode) { JSON_SEP(); fputs("{\"type\":\"error\",\"error\":", stdout); json_escape(stdout, (msg)); fputc('}', stdout); } } while (0)

    for (i = 0; i < n_actions; i++) {
        Action act = actions[i];

        if (crash.detected && is_execution_action(act.kind)) {
            continue;
        }

        switch (act.kind) {
            case ACT_LOAD_MODE: {
                load_mode = (strcasecmp(act.arg, "link") == 0)
                                ? TI84_LOAD_MODE_LINK
                                : TI84_LOAD_MODE_RAM;
                break;
            }
            case ACT_LOAD: {
                Ti84LoadResult lr;
                if (ti84_load_file(calc, act.arg, load_mode, &lr) != 0) {
                    fprintf(stderr, "ti84emu: %s\n", lr.error);
                    if (json_mode) {
                        JSON_SEP();
                        fputs("{\"type\":\"load\",\"ok\":false,\"error\":", stdout);
                        json_escape(stdout, lr.error);
                        fputc('}', stdout);
                    }
                    exit_code = 1;
                    break;
                }
                booted_context = 1;
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"load\",\"ok\":true,\"path\":", stdout);
                    json_escape(stdout, act.arg);
                    fputs(",\"format\":", stdout);
                    json_escape(stdout, lr.format);
                    fputs(",\"var_name\":", stdout);
                    json_escape(stdout, lr.var_name);
                    fprintf(stdout,
                            ",\"mode\":\"%s\",\"is_asm\":%s,\"payload_size\":%zu,\"load_addr\":\"%04X\"}",
                            load_mode == TI84_LOAD_MODE_RAM ? "ram" : "link",
                            lr.is_asm ? "true" : "false",
                            lr.payload_size, (unsigned)lr.load_addr);
                } else {
                    printf("Loaded %s (%s, var=%s, mode=%s, %zu bytes%s)\n",
                           act.arg, lr.format, lr.var_name[0] ? lr.var_name : "?",
                           load_mode == TI84_LOAD_MODE_RAM ? "ram" : "link",
                           lr.payload_size,
                           lr.is_asm ? ", AsmPrgm @ $9D95" : "");
                }
                break;
            }
            case ACT_RESET:
                tilem_calc_reset(calc);
                booted_context = 0;
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"reset\",\"ok\":true}", stdout);
                } else {
                    puts("Calculator reset.");
                }
                break;
            case ACT_SAVE_STATE: {
                FILE *out_sav = fopen(act.arg, "wb");
                int save_rc = -1;
                int write_err = 0;
                int close_rc = 0;
                if (!out_sav) {
                    char err[256];
                    snprintf(err, sizeof(err), "failed to open state file '%s': %s",
                             act.arg, strerror(errno));
                    fprintf(stderr, "ti84emu: %s\n", err);
                    if (json_mode) {
                        JSON_SEP();
                        fputs("{\"type\":\"save_state\",\"path\":", stdout);
                        json_escape(stdout, act.arg);
                        fputs(",\"ok\":false,\"error\":", stdout);
                        json_escape(stdout, err);
                        fputc('}', stdout);
                    }
                    exit_code = 1;
                    break;
                }
                save_rc = tilem_calc_save_state(calc, NULL, out_sav);
                /* state.c does not check fprintf errors when romfile is NULL. */
                write_err = ferror(out_sav);
                close_rc = fclose(out_sav);
                if (save_rc != 0 || write_err || close_rc != 0) {
                    char err[256];
                    snprintf(err, sizeof(err), "failed to save state to '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    if (json_mode) {
                        JSON_SEP();
                        fputs("{\"type\":\"save_state\",\"path\":", stdout);
                        json_escape(stdout, act.arg);
                        fputs(",\"ok\":false,\"error\":", stdout);
                        json_escape(stdout, err);
                        fputc('}', stdout);
                    }
                    exit_code = 1;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"save_state\",\"path\":", stdout);
                    json_escape(stdout, act.arg);
                    fputs(",\"ok\":true}", stdout);
                } else {
                    printf("Saved state: %s\n", act.arg);
                }
                break;
            }
            case ACT_BREAK: {
                uint32_t addr = 0;
                if (resolve_addr_or_sym(act.arg, calc, &syms, &addr) != 0 || n_bps >= MAX_BREAKPOINTS) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid breakpoint address or symbol '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                bp_ids[n_bps++] = tilem_z80_add_breakpoint(
                    calc, TILEM_BREAK_MEM_EXEC, addr & 0xFFFFu, addr & 0xFFFFu, 0xFFFFu, NULL, NULL);
                if (json_mode) {
                    JSON_SEP();
                    fprintf(stdout, "{\"type\":\"break\",\"addr\":\"%04X\",\"ok\":true}", addr & 0xFFFFu);
                } else {
                    printf("Breakpoint set at $%04X\n", addr & 0xFFFFu);
                }
                break;
            }
            case ACT_BREAK_LOG: {
                char *copy = strdup(act.arg);
                char *colon = copy ? strchr(copy, ':') : NULL;
                uint32_t addr = 0;
                uint32_t max_hits = DEFAULT_BREAK_LOG_MAX;
                if (!copy) {
                    exit_code = 1;
                    break;
                }
                if (colon) {
                    *colon = '\0';
                    if (parse_u32(colon + 1, 10, &max_hits) != 0 || max_hits == 0 || max_hits > MAX_BREAK_LOG_MAX) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --break-log max_hits '%s'", act.arg);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        free(copy);
                        exit_code = 2;
                        break;
                    }
                }
                if (resolve_addr_or_sym(copy, calc, &syms, &addr) != 0 ||
                    n_break_log_hooks >= MAX_BREAKPOINTS) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid --break-log address or symbol '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                free(copy);
                {
                    BreakLogHook *hk = &break_log_hooks[n_break_log_hooks++];
                    hk->state = &break_log;
                    hk->max_hits = max_hits;
                    hk->seen = 0;
                    break_log.bp_ids[break_log.n_bps++] = tilem_z80_add_breakpoint(
                        calc, TILEM_BREAK_MEM_EXEC, addr & 0xFFFFu, addr & 0xFFFFu, 0xFFFFu,
                        break_log_callback, hk);
                }
                if (json_mode) {
                    JSON_SEP();
                    fprintf(stdout, "{\"type\":\"break_log_set\",\"addr\":\"%04X\",\"max_hits\":%u,\"ok\":true}",
                            addr & 0xFFFFu, (unsigned)max_hits);
                } else {
                    printf("Break-log hook set at $%04X (max %u hits)\n",
                           addr & 0xFFFFu, (unsigned)max_hits);
                }
                break;
            }
            case ACT_CLEAR_BREAKS: {
                int j;
                for (j = 0; j < n_bps; j++) {
                    tilem_z80_remove_breakpoint(calc, bp_ids[j]);
                }
                n_bps = 0;
                for (j = 0; j < break_log.n_bps; j++) {
                    tilem_z80_remove_breakpoint(calc, break_log.bp_ids[j]);
                }
                break_log.n_bps = 0;
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"clear_breaks\",\"ok\":true}", stdout);
                } else {
                    puts("Cleared all breakpoints.");
                }
                break;
            }
            case ACT_RUN_CYCLES: {
                uint32_t cycles = 0;
                int remaining = 0;
                dword stop;
                dword exc;
                char stop_buf[128];
                if (parse_u32(act.arg, 10, &cycles) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid cycle count '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                stop = tilem_z80_run(calc, (int)cycles, &remaining);
                exc = calc->z80.exception;
                format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                if (json_mode) {
                    JSON_SEP();
                    fprintf(stdout,
                            "{\"type\":\"run\",\"cycles\":%u,\"remaining\":%d,"
                            "\"stop\":\"%s\",\"PC\":\"%04X\"}",
                            (unsigned)cycles, remaining, stop_buf,
                            calc->z80.r.pc.w.l);
                } else {
                    printf("Ran %u cycles (remaining=%d, stop=%s, PC=%04X)\n",
                           (unsigned)cycles, remaining, stop_buf,
                           calc->z80.r.pc.w.l);
                }
                check_exec_crash(calc, stop, exc, &booted_context, &crash);
                break;
            }
            case ACT_RUN_MS: {
                uint32_t ms = 0;
                int remaining = 0;
                dword stop;
                dword exc;
                char stop_buf[128];
                if (parse_u32(act.arg, 10, &ms) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid ms count '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                stop = tilem_z80_run_time(calc, (int)(ms * 1000u), &remaining);
                exc = calc->z80.exception;
                format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                if (json_mode) {
                    JSON_SEP();
                    fprintf(stdout,
                            "{\"type\":\"run_ms\",\"ms\":%u,\"remaining_us\":%d,"
                            "\"stop\":\"%s\",\"PC\":\"%04X\"}",
                            (unsigned)ms, remaining, stop_buf,
                            calc->z80.r.pc.w.l);
                } else {
                    printf("Ran %u ms (remaining_us=%d, stop=%s, PC=%04X)\n",
                           (unsigned)ms, remaining, stop_buf,
                           calc->z80.r.pc.w.l);
                }
                check_exec_crash(calc, stop, exc, &booted_context, &crash);
                break;
            }
            case ACT_WAIT_IDLE: {
                uint32_t max_ms = DEFAULT_WAIT_IDLE_MS;
                WaitIdleResult wr;
                if (act.arg != NULL) {
                    if (parse_u32(act.arg, 10, &max_ms) != 0 || max_ms == 0) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --wait-idle max-ms '%s'", act.arg);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        exit_code = 2;
                        break;
                    }
                }
                if (run_wait_idle(calc, max_ms, &wr) != 0) {
                    const char *err = "failed to allocate LCD buffer for --wait-idle";
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 1;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fprintf(stdout,
                            "{\"type\":\"wait_idle\",\"elapsed_ms\":%u,\"max_ms\":%u,"
                            "\"stop\":\"%s\",\"PC\":\"%04X\"}",
                            (unsigned)wr.elapsed_ms, (unsigned)wr.max_ms,
                            wr.stop, (unsigned)wr.pc);
                } else {
                    printf("Waited %u ms (stop=%s, PC=%04X)\n",
                           (unsigned)wr.elapsed_ms, wr.stop, (unsigned)wr.pc);
                }
                check_exec_crash(calc, wr.raw_stop, wr.exception, &booted_context, &crash);
                break;
            }
            case ACT_KEY: {
                WaitIdleResult wr;
                dword stop = 0;
                dword exc = 0;
                memset(&wr, 0, sizeof(wr));
                if (run_key_tap(calc, act.arg, hold_ms, auto_wait, &wr, &stop, &exc) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "unknown key name '%s'", act.arg);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"key\",\"key\":", stdout);
                    json_escape(stdout, act.arg);
                    fprintf(stdout, ",\"hold_ms\":%d", hold_ms);
                    if (auto_wait && wr.stop) {
                        fprintf(stdout, ",\"wait_ms\":%u,\"wait_stop\":\"%s\"",
                                (unsigned)wr.elapsed_ms, wr.stop);
                    } else if (stop & CRASH_STOP_MASK) {
                        char stop_buf[128];
                        format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                        fprintf(stdout, ",\"stop\":\"%s\"", stop_buf);
                    }
                    fputc('}', stdout);
                } else if (auto_wait && wr.stop) {
                    printf("Tapped key %s (%d ms, wait=%u ms %s)\n",
                           act.arg, hold_ms, (unsigned)wr.elapsed_ms, wr.stop);
                } else if (stop & CRASH_STOP_MASK) {
                    char stop_buf[128];
                    format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                    printf("Tapped key %s (%d ms, stop=%s)\n", act.arg, hold_ms, stop_buf);
                } else {
                    printf("Tapped key %s (%d ms)\n", act.arg, hold_ms);
                }
                check_exec_crash(calc, stop, exc, &booted_context, &crash);
                break;
            }
            case ACT_KEY_DOWN: {
                int sc = ti84_key_from_name(act.arg);
                if (sc < 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "unknown key name '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                tilem_keypad_press_key(calc, sc);
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"key_down\",\"key\":", stdout);
                    json_escape(stdout, act.arg);
                    fputc('}', stdout);
                } else {
                    printf("Key down: %s\n", act.arg);
                }
                break;
            }
            case ACT_KEY_UP: {
                int sc = ti84_key_from_name(act.arg);
                if (sc < 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "unknown key name '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                tilem_keypad_release_key(calc, sc);
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"key_up\",\"key\":", stdout);
                    json_escape(stdout, act.arg);
                    fputc('}', stdout);
                } else {
                    printf("Key up: %s\n", act.arg);
                }
                break;
            }
            case ACT_KEYS: {
                uint32_t wait_ms = 0;
                char wait_stop[128];
                dword stop = 0;
                dword exc = 0;
                wait_stop[0] = '\0';
                if (run_key_sequence(calc, act.arg, hold_ms, auto_wait, &wait_ms,
                                     wait_stop, sizeof(wait_stop), &stop, &exc) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid key sequence '%s'", act.arg);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"keys\",\"seq\":", stdout);
                    json_escape(stdout, act.arg);
                    fprintf(stdout, ",\"hold_ms\":%d", hold_ms);
                    if (auto_wait && wait_stop[0]) {
                        fprintf(stdout, ",\"wait_ms\":%u,\"wait_stop\":\"%s\"",
                                (unsigned)wait_ms, wait_stop);
                    } else if (stop & CRASH_STOP_MASK) {
                        char stop_buf[128];
                        format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                        fprintf(stdout, ",\"stop\":\"%s\"", stop_buf);
                    }
                    fputc('}', stdout);
                } else if (auto_wait && wait_stop[0]) {
                    printf("Sent key sequence: %s (wait=%u ms %s)\n",
                           act.arg, (unsigned)wait_ms, wait_stop);
                } else if (stop & CRASH_STOP_MASK) {
                    char stop_buf[128];
                    format_exception_reason(stop, exc, stop_buf, sizeof(stop_buf));
                    printf("Sent key sequence: %s (stop=%s)\n", act.arg, stop_buf);
                } else {
                    printf("Sent key sequence: %s\n", act.arg);
                }
                check_exec_crash(calc, stop, exc, &booted_context, &crash);
                break;
            }
            case ACT_SCREEN_TEXT:
                JSON_SEP();
                emit_screen_text(stdout, calc, json_mode);
                break;
            case ACT_SCREEN_OCR:
                if (json_mode) {
                    JSON_SEP();
                }
                if (emit_screen_ocr(stdout, calc, json_mode) != 0) {
                    if (!json_mode) {
                        fprintf(stderr, "ti84emu: failed to OCR LCD framebuffer\n");
                    } else {
                        fputs("{\"type\":\"screen_ocr\",\"ok\":false,\"error\":\"failed to OCR LCD framebuffer\"}", stdout);
                    }
                    exit_code = 1;
                }
                break;
            case ACT_SCREEN_PBM:
                if (ti84_write_lcd_pbm(calc, act.arg) != 0) {
                    JSON_ERR("failed to write PBM screenshot");
                    exit_code = 1;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"screen_pbm\",\"path\":", stdout);
                    json_escape(stdout, act.arg);
                    fputs(",\"width\":96,\"height\":64,\"ok\":true}", stdout);
                } else {
                    printf("Saved 96x64 PBM screenshot: %s\n", act.arg);
                }
                break;
            case ACT_SCREEN_PNG:
                if (ti84_write_lcd_png(calc, act.arg) != 0) {
                    JSON_ERR("failed to write PNG screenshot");
                    exit_code = 1;
                    break;
                }
                if (json_mode) {
                    JSON_SEP();
                    fputs("{\"type\":\"screen_png\",\"path\":", stdout);
                    json_escape(stdout, act.arg);
                    fputs(",\"width\":96,\"height\":64,\"ok\":true}", stdout);
                } else {
                    printf("Saved 96x64 PNG screenshot: %s\n", act.arg);
                }
                break;
            case ACT_REGS:
                JSON_SEP();
                emit_regs(stdout, calc, &syms, json_mode);
                break;
            case ACT_MEM: {
                char *copy = strdup(act.arg);
                char *colon = copy ? strchr(copy, ':') : NULL;
                uint32_t addr = 0, len = 0;
                if (!copy || !colon) {
                    const char *err = "--mem expects <addr|sym>:<len>";
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                *colon = '\0';
                if (resolve_addr_or_sym(copy, calc, &syms, &addr) != 0 ||
                    parse_u32(colon + 1, 16, &len) != 0 || len > 65536u) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid --mem range '%s' (max length 10000h / 65536)", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                free(copy);
                JSON_SEP();
                emit_mem_dump(stdout, calc, addr, len, json_mode);
                break;
            }
            case ACT_DISASM: {
                char *copy = strdup(act.arg);
                char *colon = copy ? strchr(copy, ':') : NULL;
                uint32_t addr = 0;
                uint32_t count = DEFAULT_DISASM_COUNT;
                if (!copy) {
                    exit_code = 1;
                    break;
                }
                if (colon) {
                    *colon = '\0';
                    if (parse_u32(colon + 1, 10, &count) != 0 || count == 0 || count > MAX_DISASM_COUNT) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --disasm count '%s' (1..%u)",
                                 act.arg, (unsigned)MAX_DISASM_COUNT);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        free(copy);
                        exit_code = 2;
                        break;
                    }
                }
                if (resolve_addr_or_sym(copy, calc, &syms, &addr) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid --disasm address or symbol '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                free(copy);
                JSON_SEP();
                emit_disasm(stdout, calc, (uint16_t)(addr & 0xFFFFu), count, &syms, json_mode);
                break;
            }
            case ACT_DISASM_PAGE: {
                char *copy = strdup(act.arg);
                char *c1 = copy ? strchr(copy, ':') : NULL;
                char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
                uint32_t page = 0, addr = 0, count = DEFAULT_DISASM_COUNT;
                uint32_t max_pages = (uint32_t)(calc->hw.romsize / 0x4000u);
                if (!copy || !c1) {
                    const char *err = "--disasm-page expects <page>:<addr>[:<count>]";
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                *c1 = '\0';
                if (c2) {
                    *c2 = '\0';
                    if (parse_u32(c2 + 1, 10, &count) != 0 || count == 0 || count > MAX_DISASM_COUNT) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --disasm-page count '%s'", act.arg);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        free(copy);
                        exit_code = 2;
                        break;
                    }
                }
                if (parse_u32(copy, 16, &page) != 0 || page >= max_pages ||
                    resolve_addr_or_sym(c1 + 1, calc, &syms, &addr) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid --disasm-page spec '%s' (ROM pages 00..%02X)",
                             act.arg, max_pages > 0 ? (unsigned)(max_pages - 1u) : 0u);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    free(copy);
                    exit_code = 2;
                    break;
                }
                free(copy);
                JSON_SEP();
                emit_disasm_page(stdout, calc, page, (uint16_t)(addr & 0xFFFFu), count, &syms, json_mode);
                break;
            }
            case ACT_DUMP_TRACE: {
                uint32_t k = 0;
                if (act.arg != NULL) {
                    if (parse_u32(act.arg, 10, &k) != 0 || k == 0) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --dump-trace count '%s'", act.arg);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        exit_code = 2;
                        break;
                    }
                }
                if (crash.detected) {
                    trace_buf.dumped_after_crash = 1;
                }
                JSON_SEP();
                emit_trace_dump(stdout, &trace_buf, k, &syms, json_mode);
                break;
            }
            case ACT_STACK: {
                uint32_t words = DEFAULT_STACK_WORDS;
                if (act.arg != NULL) {
                    if (parse_u32(act.arg, 10, &words) != 0 || words == 0 || words > MAX_STACK_WORDS) {
                        char err[128];
                        snprintf(err, sizeof(err), "invalid --stack word count '%s' (1..%u)",
                                 act.arg, (unsigned)MAX_STACK_WORDS);
                        fprintf(stderr, "ti84emu: %s\n", err);
                        JSON_ERR(err);
                        exit_code = 2;
                        break;
                    }
                }
                JSON_SEP();
                emit_stack(stdout, calc, words, &syms, json_mode);
                break;
            }
            case ACT_SEARCH_ASCII:
                if (!act.arg || act.arg[0] == '\0') {
                    const char *err = "search pattern must not be empty";
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                JSON_SEP();
                emit_search(stdout, calc, (const byte *)act.arg, strlen(act.arg), act.arg, json_mode);
                break;
            case ACT_SEARCH_HEX: {
                byte *needle = NULL;
                size_t nlen = 0;
                if (parse_hex_bytes(act.arg, &needle, &nlen) != 0) {
                    char err[128];
                    snprintf(err, sizeof(err), "invalid hex search pattern '%s'", act.arg);
                    fprintf(stderr, "ti84emu: %s\n", err);
                    JSON_ERR(err);
                    exit_code = 2;
                    break;
                }
                JSON_SEP();
                emit_search(stdout, calc, needle, nlen, act.arg, json_mode);
                free(needle);
                break;
            }
        }
        if (exit_code != 0) {
            break;
        }
    }

    if (n_break_log_hooks > 0 && exit_code == 0) {
        JSON_SEP();
        emit_break_log(stdout, &break_log, &syms, json_mode);
    }

    if (trace_enabled && crash.detected && !trace_buf.dumped_after_crash && trace_buf.count > 0) {
        JSON_SEP();
        emit_trace_dump(stdout, &trace_buf, 0, &syms, json_mode);
    }

    #undef JSON_ERR
    #undef JSON_SEP

    if (exit_code == 0 && crash.detected && !allow_crash) {
        exit_code = 3;
    }

    if (json_mode) {
        fputs("],\"crash\":", stdout);
        fputs(crash.detected ? "true" : "false", stdout);
        if (crash.detected) {
            fputs(",\"crash_reason\":", stdout);
            json_escape(stdout, crash.reason);
            fprintf(stdout, ",\"crash_pc\":\"%04X\"", (unsigned)crash.pc);
        }
        fprintf(stdout, ",\"ram_reset\":%s,\"ok\":%s}\n",
                crash.ram_reset ? "true" : "false",
                exit_code == 0 ? "true" : "false");
    }

    free(trace_buf.entries);
    free(break_log.hits);
    ti84_symtab_free(&syms);
    tilem_calc_free(calc);
    free(actions);
    return exit_code;
}
