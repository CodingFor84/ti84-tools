#ifndef _TI84EMU_KEYS_H
#define _TI84EMU_KEYS_H

#include <stdio.h>

/* Resolve a key name (case-insensitive, supports aliases like "Y=", "2nd", "enter")
 * to a TilEm scancode (TILEM_KEY_*). Returns -1 if not found. */
int ti84_key_from_name(const char *name);

/* Return canonical name for a TilEm scancode, or NULL if unknown. */
const char *ti84_key_name(int scancode);

/* Print all supported key names to out (plain text or JSON array). */
void ti84_list_keys(FILE *out, int json_mode);

#endif /* _TI84EMU_KEYS_H */
