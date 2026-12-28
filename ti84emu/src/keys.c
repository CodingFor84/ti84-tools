#include "keys.h"
#include "scancodes.h"

#include <ctype.h>
#include <string.h>

typedef struct {
    const char *canonical;
    const char *alias1;
    const char *alias2;
    int scancode;
} KeyEntry;

static const KeyEntry kKeyTable[] = {
    { "DOWN",     "DN",        NULL,       TILEM_KEY_DOWN },
    { "LEFT",     "LT",        NULL,       TILEM_KEY_LEFT },
    { "RIGHT",    "RT",        NULL,       TILEM_KEY_RIGHT },
    { "UP",       NULL,        NULL,       TILEM_KEY_UP },
    { "ENTER",    "ENT",       "RETURN",   TILEM_KEY_ENTER },
    { "ADD",      "+",         "PLUS",     TILEM_KEY_ADD },
    { "SUB",      "-",         "MINUS",    TILEM_KEY_SUB },
    { "MUL",      "*",         "TIMES",    TILEM_KEY_MUL },
    { "DIV",      "/",         "DIVIDE",   TILEM_KEY_DIV },
    { "POWER",    "^",         "CARET",    TILEM_KEY_POWER },
    { "CLEAR",    "CLR",       NULL,       TILEM_KEY_CLEAR },
    { "CHS",      "NEG",       "(-)",      TILEM_KEY_CHS },
    { "3",        NULL,        NULL,       TILEM_KEY_3 },
    { "6",        NULL,        NULL,       TILEM_KEY_6 },
    { "9",        NULL,        NULL,       TILEM_KEY_9 },
    { "RPAREN",   ")",         NULL,       TILEM_KEY_RPAREN },
    { "TAN",      NULL,        NULL,       TILEM_KEY_TAN },
    { "VARS",     NULL,        NULL,       TILEM_KEY_VARS },
    { "DECPNT",   ".",         "DOT",      TILEM_KEY_DECPNT },
    { "2",        NULL,        NULL,       TILEM_KEY_2 },
    { "5",        NULL,        NULL,       TILEM_KEY_5 },
    { "8",        NULL,        NULL,       TILEM_KEY_8 },
    { "LPAREN",   "(",         NULL,       TILEM_KEY_LPAREN },
    { "COS",      NULL,        NULL,       TILEM_KEY_COS },
    { "PRGM",     NULL,        NULL,       TILEM_KEY_PRGM },
    { "STAT",     NULL,        NULL,       TILEM_KEY_STAT },
    { "0",        NULL,        NULL,       TILEM_KEY_0 },
    { "1",        NULL,        NULL,       TILEM_KEY_1 },
    { "4",        NULL,        NULL,       TILEM_KEY_4 },
    { "7",        NULL,        NULL,       TILEM_KEY_7 },
    { "COMMA",    ",",         NULL,       TILEM_KEY_COMMA },
    { "SIN",      NULL,        NULL,       TILEM_KEY_SIN },
    { "MATRIX",   "MATRX",     NULL,       TILEM_KEY_MATRIX },
    { "GRAPHVAR", "X,T,THETA,N", "XTTHETAN", TILEM_KEY_GRAPHVAR },
    { "ON",       NULL,        NULL,       TILEM_KEY_ON },
    { "STORE",    "STO",       "STO>",     TILEM_KEY_STORE },
    { "LN",       NULL,        NULL,       TILEM_KEY_LN },
    { "LOG",      NULL,        NULL,       TILEM_KEY_LOG },
    { "SQUARE",   "X^2",       "X2",       TILEM_KEY_SQUARE },
    { "RECIP",    "X^-1",      "XINV",     TILEM_KEY_RECIP },
    { "MATH",     NULL,        NULL,       TILEM_KEY_MATH },
    { "ALPHA",    NULL,        NULL,       TILEM_KEY_ALPHA },
    { "GRAPH",    NULL,        NULL,       TILEM_KEY_GRAPH },
    { "TRACE",    NULL,        NULL,       TILEM_KEY_TRACE },
    { "ZOOM",     NULL,        NULL,       TILEM_KEY_ZOOM },
    { "WINDOW",   NULL,        NULL,       TILEM_KEY_WINDOW },
    { "YEQU",     "Y=",        "Y_EQ",     TILEM_KEY_YEQU },
    { "2ND",      "SECOND",    NULL,       TILEM_KEY_2ND },
    { "MODE",     NULL,        NULL,       TILEM_KEY_MODE },
    { "DEL",      "DELETE",    NULL,       TILEM_KEY_DEL },
};

static const size_t kKeyTableLen = sizeof(kKeyTable) / sizeof(kKeyTable[0]);

static int eq_ignore_case(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int ti84_key_from_name(const char *name)
{
    size_t i;
    if (!name || !name[0]) {
        return -1;
    }
    for (i = 0; i < kKeyTableLen; i++) {
        if (eq_ignore_case(name, kKeyTable[i].canonical) ||
            eq_ignore_case(name, kKeyTable[i].alias1) ||
            eq_ignore_case(name, kKeyTable[i].alias2)) {
            return kKeyTable[i].scancode;
        }
    }
    return -1;
}

const char *ti84_key_name(int scancode)
{
    size_t i;
    for (i = 0; i < kKeyTableLen; i++) {
        if (kKeyTable[i].scancode == scancode) {
            return kKeyTable[i].canonical;
        }
    }
    return NULL;
}

void ti84_list_keys(FILE *out, int json_mode)
{
    size_t i;
    if (json_mode) {
        fprintf(out, "{\"keys\":[");
        for (i = 0; i < kKeyTableLen; i++) {
            if (i > 0) {
                fputc(',', out);
            }
            fprintf(out, "{\"name\":\"%s\",\"scancode\":%d",
                    kKeyTable[i].canonical, kKeyTable[i].scancode);
            if (kKeyTable[i].alias1 || kKeyTable[i].alias2) {
                fputs(",\"aliases\":[", out);
                if (kKeyTable[i].alias1) {
                    fprintf(out, "\"%s\"", kKeyTable[i].alias1);
                }
                if (kKeyTable[i].alias1 && kKeyTable[i].alias2) {
                    fputc(',', out);
                }
                if (kKeyTable[i].alias2) {
                    fprintf(out, "\"%s\"", kKeyTable[i].alias2);
                }
                fputc(']', out);
            }
            fputc('}', out);
        }
        fputs("]}\n", out);
        return;
    }

    fprintf(out, "TI-84+ hardware keys (%zu total):\n", kKeyTableLen);
    for (i = 0; i < kKeyTableLen; i++) {
        fprintf(out, "  %-10s  0x%02X", kKeyTable[i].canonical, kKeyTable[i].scancode);
        if (kKeyTable[i].alias1) {
            fprintf(out, "  (aliases: %s", kKeyTable[i].alias1);
            if (kKeyTable[i].alias2) {
                fprintf(out, ", %s", kKeyTable[i].alias2);
            }
            fputc(')', out);
        }
        fputc('\n', out);
    }
}
