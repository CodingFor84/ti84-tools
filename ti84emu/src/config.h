/*
 * Minimal headless config.h for TilEm2 libtilemcore on little-endian hosts
 * (Linux, macOS, Windows).
 *
 * CRITICAL (third_party/tilem-emu/tilem.h):
 *   tilem.h checks `#ifdef WORDS_BIGENDIAN`, NOT `#if WORDS_BIGENDIAN`.
 *   Always `#undef WORDS_BIGENDIAN` on little-endian hosts (x86_64/arm64).
 */

#ifndef _TI84EMU_CONFIG_H
#define _TI84EMU_CONFIG_H

#define HAVE_INTTYPES_H 1
#define HAVE_MEMORY_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UINTPTR_T 1
#define STDC_HEADERS 1

#ifndef _WIN32
#define HAVE_STRINGS_H 1
#define HAVE_UNISTD_H 1
#endif

#ifdef _WIN32
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#endif

#if defined(_MSC_VER) && (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L)
#ifndef restrict
#define restrict __restrict
#endif
#endif

#undef WORDS_BIGENDIAN

#define PACKAGE_NAME "ti84emu"
#define PACKAGE_VERSION "0.1.0"

#endif /* _TI84EMU_CONFIG_H */
