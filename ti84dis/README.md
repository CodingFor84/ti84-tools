# ti84dis

Standalone, zero-dependency, cross-platform C11 disassembler for monochrome TI-83+/84+ (Z80) programs, Flash apps, raw binaries, and full TI-OS ROM images.

## Supported Inputs

- **`.8xp` programs**: Parses the TI-83+/84+ variable header, strips the `BB 6D` (`AsmPrgm`) prefix automatically, and disassembles from `$9D95` (overridable via `--org`).
- **`.8xk` Flash apps**: Parses Intel HEX records across pages and disassembles each page from `$4000`.
- **`.bin` raw binaries**: Disassembles raw Z80 machine code from `--org` (default `$0000`).
- **`.rom` TI-OS images**: Auto-detects the TI-OS `bcall` jump table (page `$1B` / `$3B` / `$7B`), resolves `bcall` names from `--inc ti83plus.inc`, and writes annotated per-page `.asm` files, `bcall_table.txt`, and `INDEX.md` (skipping erased `0xFF` pages).

## Options

- **`--spasm`**: Emit drop-in `spasm-ng` re-assemblable source. Moves `[PP:]ADDR: HEX` prefixes into trailing `;` comments, emits `#include` (when `--inc` is provided), `bcall`/`bjump` `#define` macros (unless `--no-macros` is set), and `.org $XXXX`, enables 2-pass auto-labeling, avoids redefining `.inc` equates as bare labels, and emits `.db` fallbacks for undocumented Z80 opcodes rejected by `spasm-ng` (`in (c)`, `im 0/1`, and 3-operand `DD/FD CB` compound ops).
- **`--labels`**: Run 2-pass auto-labeling to emit `L_XXXX:` labels at referenced instruction boundaries and substitute them into branch, call, and 16-bit memory/immediate operands. Mid-instruction targets retain raw hex addresses.
- **`--xref`**: Emit `; XREF: $XXXX, ...` caller comments (capped at 8 callers plus `(+N more)`) above each referenced label.

## Examples

```bash
# Disassemble a compiled .8xp program with spasm .lab labels and TI-OS equates
ti84dis hello.8xp --inc z80-toolchain/inc/ti83plus.inc --sym hello.lab

# Emit drop-in spasm-ng re-assemblable source with auto-labels and cross-references
ti84dis hello.8xp --spasm --inc z80-toolchain/inc/ti83plus.inc --xref --out hello_dis.asm
spasm hello_dis.asm hello_rebuilt.bin

# Disassemble a signed .8xk Flash app
ti84dis noshell.8xk --inc z80-toolchain/inc/ti83plus.inc --sym noshell.lab --out noshell.asm

# Disassemble a single ROM page to stdout
ti84dis --rom ti84plus.rom --page 00 --inc z80-toolchain/inc/ti83plus.inc

# Disassemble an entire TI-OS ROM into a local reference directory (do NOT commit ROM output)
ti84dis --rom ti84plus.rom --inc z80-toolchain/inc/ti83plus.inc --out ~/.local/share/ti84emu/tios-disasm
```

## Build & Test

Built automatically as part of the root `ti84-tools` CMake build:

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default --output-on-failure
```
