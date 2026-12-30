# `ti84emu` — Headless Cross-Platform TI-84+ (Z80) Emulator CLI

A thin, headless C CLI wrapper around **TilEm2's `libtilemcore`** (`third_party/tilem-emu/`, **LGPL-2.1+**) and **`stb_image_write.h`** (public domain) with zero external library dependencies (no `libpng`, GTK, X11, or `libtifiles2`). Built so scripts, developers, and CI pipelines on **Linux, macOS, and Windows** can load monochrome TI-84+ ROMs and `.8xp`/`.8xk` files, press hardware keys (including held keys and multi-key chords), run to cycle/time/PC breakpoints, capture both **16×8 `textShadow` ASCII (`$8508`)** and **96×64 monochrome LCD images (PBM/PNG)**, inspect Z80 registers and RAM, and search across all Flash ROM and RAM pages.

## Build & Install

### Requirements (Linux, macOS, Windows)

- `cmake` (3.20+) and `ninja`
- A C11 compiler (`gcc`, `clang` / Apple Clang, or MSVC)
- `python3` (for running the synthetic-ROM test suite via CTest)

No `libpng`, GTK, X11, `libtifiles2`, or display server is required.

### Build, Test, Install

From the repository root:

```bash
cmake --preset default                         # configure with Ninja
cmake --build --preset default                 # build tilemcore, stb_image_write, and ti84emu
ctest --preset default --output-on-failure     # run automated synthetic-ROM test suite (19 tests)
cmake --install build --prefix "$HOME/.local"  # install to $HOME/.local/bin/ti84emu
```

For an optimized Release build:

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
```

## CLI Usage

```text
ti84emu --rom <path> [global options] [ordered actions...]
```

Actions are **repeatable** and execute in **exact CLI order**, so scripts and developers can boot, press a key, run, capture, press another key, and capture again in a single invocation.

### Global Options

| Flag | Description |
| :--- | :--- |
| `--rom <path>` | TI-84+ `.rom` image (required unless `--list-keys` / `--help` / `--version`). |
| `--sav <path>` | Optional TilEm `.sav` state file. |
| `--model <id\|name>` | Calculator model: `ti84p` (default, `'4'`), `ti84pse` (`'z'`), `ti83p` (`'p'`), `ti83pse` (`'s'`), `ti83` (`'3'`). |
| `--sym <path>` | Load symbol definitions (`.lab` from `spasm -L`, `.sym` from ZDS, or `.inc` such as `ti83plus.inc`). Repeatable. |
| `--trace [N]` | Record the last `N` executed instructions in a circular ring buffer (default `64`, max `65536`). Automatically dumped on crash. |
| `--hold-ms <ms>` | Default duration for `--key` / `--keys` taps (default: `50`). |
| `--auto-wait` | Automatically run `--wait-idle` (up to `5000` ms) after each `--key` tap and after each step in `--keys`. |
| `--allow-crash` | Still print crash warnings to `stderr` and set `"crash":true` in JSON, but exit `0` (`"ok":true`) instead of `3`. |
| `--json` | Emit structured JSON output (`{"model":...,"rom":...,"results":[...],"crash":false,"ram_reset":false,"ok":true}`). |
| `--quiet` | Suppress `libtilemcore` warning messages on `stderr` (crash banners always print to `stderr`). |
| `--list-keys` | List all 50 supported TI-84+ hardware key names and exit. |
| `--version` | Print version and exit. |
| `-h`, `--help` | Show CLI help and exit. |

### Ordered Actions

| Flag | Description |
| :--- | :--- |
| `--load-mode <ram\|link>` | Set loading mode for subsequent `--load` actions: `ram` (default; injects `.8xp` `AsmPrgm` to `$9D95` or `.8xk` directly into free Flash App pages) or `link` (Silent Link over virtual GrayLink). |
| `--load <file.8xp\|.8xk>` | Parse via bounds-checked pure-C TI-83F (`.8xp`) / TIFL (`.8xk`) parsers and load via the active `--load-mode`. |
| `--reset` | Reset CPU and calculator hardware. |
| `--save-state <path>` | Save a TilEm `.sav` state file (RAM, LCD, CPU, and hardware state) for fast resume with `--sav`. |
| `--break <addr\|sym>` | Add a PC execution breakpoint (hex, symbol from `--sym`, or register `PC`/`SP`/`HL`/`IX`/`IY`). |
| `--break-log <addr\|sym>[:max]` | Log hits (page, PC, instruction, registers) without halting execution (default max `32`, max `1024`). |
| `--clear-breaks` | Remove all active breakpoints and `--break-log` hooks. |
| `--run-cycles <N>` | Execute up to `N` Z80 clock cycles (stops early on breakpoint/exception). |
| `--run-ms <ms>` | Execute up to `<ms>` milliseconds (stops early on breakpoint/exception). |
| `--wait-idle [max-ms]` | Step in 20 ms slices until the CPU is halted with an unchanged 96×64 LCD for 3 consecutive slices (60 ms), hits a breakpoint/invalid/undocumented instruction, or reaches `max-ms` (default: `5000`). |
| `--key <name>` | Tap a hardware key (press → hold `--hold-ms` → release). |
| `--key-down <name>` | Press and hold a hardware key (port `$01` matrix / `ON` line). |
| `--key-up <name>` | Release a hardware key. |
| `--keys <seq>` | Comma-separated key sequence; join with `+` for simultaneous chords (e.g. `UP,ENTER` or `2ND+UP,CLEAR`). |
| `--screen-text` | Dump 16×8 ASCII grid from `textShadow` at `$8508`–`$8587` (**not** `$86E8`). |
| `--screen-ocr` | Decode the 96×64 monochrome LCD framebuffer into a fixed 16×8 UTF-8 grid (1 display column per cell) using strict exact 5×7 matching across ASCII and TI-84+ math/keyboard/catalog symbols (`²`, `³`, `⁻`, `√`, `π`, `→`, `≤`, `≥`, `≠`, `°`, `θ`, `Σ`, `σ`, `χ`, `Δ`, subscripts `₁`–`₇`, etc., with normal/inverted video and `±1px` shift support for right-aligned OS text; unrecognized or small-font cells output `?`) and list contiguous highlighted spans. |
| `--screen-pbm <path>` | Capture 96×64 monochrome LCD framebuffer as binary PBM (`P4`). |
| `--screen-png <path>` | Capture 96×64 monochrome LCD framebuffer as 8-bit grayscale PNG. |
| `--regs` | Dump Z80 registers, flags, bank page map, and the disassembled instruction at `PC`. |
| `--mem <addr\|sym>:<len>` | Hex + ASCII dump of Z80 logical address space (e.g. `8508:80`, `OP1:16`, or `HL:32`). |
| `--disasm <addr\|sym>[:count]` | Disassemble live mapped Z80 memory with TI-OS `bcall`/`bjump` and symbol annotations (default `16`, max `4096`). |
| `--disasm-page <page>:<addr>[:count]` | Disassemble a specific Flash ROM page directly even when not mapped into a bank (e.g. `1B:4000:16`). |
| `--dump-trace [K]` | Dump the last `K` instructions from the `--trace` ring buffer (default: all buffered entries). |
| `--stack [N]` | Dump top `N` 16-bit stack words from `SP` with symbol lookup (default `8`, max `64`). |
| `--search <str>` | Search all Flash ROM and RAM pages for ASCII text (prefix `hex:` for bytes). |
| `--search-hex <bytes>` | Search all Flash ROM and RAM pages for a hex byte pattern (e.g. `DEADBEEF`). |

### Example (JSON Output)

```bash
ti84emu --quiet --rom ti84p.rom \
  --break 0080 \
  --run-cycles 50000 \
  --key-down UP \
  --run-cycles 10000 \
  --screen-text \
  --screen-png screen.png \
  --regs \
  --search "HELLO" \
  --json
```

```json
{
  "model": "ti84p",
  "rom": "ti84p.rom",
  "rom_size": 1048576,
  "ram_size": 131072,
  "results": [
    { "type": "run", "cycles": 50000, "remaining": 49400, "stop": "breakpoint", "PC": "0080" },
    { "type": "key_down", "key": "UP" },
    { "type": "screen_text", "addr": "8508", "rows": ["HELLO TI-84+!   ", "..."] },
    { "type": "screen_png", "path": "screen.png", "width": 96, "height": 64, "ok": true },
    { "type": "regs", "AF": "4200", "BC": "1234", "DE": "5678", "HL": "9ABC", "IX": "BEEF", "IY": "CAFE", "PC": "0080", "pages": [0, 1, 65, 64] }
  ],
  "crash": false,
  "ram_reset": false,
  "ok": true
}
```

### Crash & RAM-Reset Detection (Exit Code `3`)

`ti84emu` enables `TILEM_Z80_BREAK_EXCEPTIONS | TILEM_Z80_IGNORE_EXCEPTIONS | TILEM_Z80_BREAK_INVALID` on startup so Z80 hardware exceptions (`ram_exec`, `flash_exec`, `flash_write`, `instruction`) and invalid instructions stop immediately **without** resetting the CPU, preserving the crashing `PC`, registers, RAM, and LCD framebuffer for inspection. (`TILEM_Z80_BREAK_UNDOCUMENTED` is intentionally left disabled.)

After execution actions (`--run-cycles`, `--run-ms`, `--wait-idle`, `--key`, `--keys`), `ti84emu` also checks the decoded LCD OCR grid for `"RAM cleared"` (case-insensitive):
- **Cold-boot guard:** Raw cold boots from `--rom` (with no `--sav` and no `--load` yet) may show `"RAM cleared"` during initial power-on without failing. Once `--sav` or `--load` succeeds, or any earlier step shows a non-blank screen without `"RAM cleared"`, a subsequent `"RAM cleared"` screen is flagged as `ram_reset`.
- **On crash:** `ti84emu` prints `ti84emu: CRASH DETECTED (<reason>, PC=<XXXX>)` to `stderr` (even with `--quiet`), skips subsequent execution actions (`--run-cycles`, `--run-ms`, `--wait-idle`, `--key`, `--key-down`, `--key-up`, `--keys`), still executes trailing inspection actions (`--regs`, `--screen-text`, `--screen-ocr`, `--screen-pbm`, `--screen-png`, `--mem`, `--search`, `--search-hex`, `--save-state`), and exits **`3`** (distinct from `1` runtime/I/O error and `2` CLI usage error) unless `--allow-crash` is passed.
- **JSON fields:** Normal runs emit `"crash":false,"ram_reset":false,"ok":true`. Crash runs emit `"crash":true,"crash_reason":"<reason>","crash_pc":"<XXXX>","ram_reset":<true|false>,"ok":false` (or `"ok":true` with `--allow-crash`).

### Cold-Booting a Fresh TI-84+ ROM

A freshly booted TI-84+ `.rom` (without `--sav`) starts powered off at `PC=0C98`. Scripts must tap `ON` and clear the `RAM cleared` splash screen before interacting with menus (or capture a reusable `.sav` snapshot once):

```bash
ti84emu --quiet --rom ti84plus.rom --auto-wait \
  --run-ms 500 --key ON --wait-idle 5000 --key CLEAR \
  --save-state ready.sav
```

## Implementation Notes

- **Endianness trap (`WORDS_BIGENDIAN`):** TilEm2's `emu/tilem.h` checks `#ifdef WORDS_BIGENDIAN` (not `#if WORDS_BIGENDIAN`). `src/config.h` explicitly uses `#undef WORDS_BIGENDIAN` for little-endian hosts (Linux, macOS, Windows).
- **`textShadow` address:** On the TI-83+ / TI-84+, `textShadow` is at **`$8508`–`$8587`** (128 bytes = 16×8 characters), not `$86E8`.
- **Two `.8xp` / `.8xk` load modes:**
  - `--load-mode ram` (default) strips the `BB 6D` (`AsmPrgm`) token from `.8xp` files and writes the payload directly to `$9D95` (`userMem`), or decodes `.8xk` Intel HEX pages directly into the calculator's descending free Flash App pages (starting at page `0x29` on 1 MiB TI-84+, `0x69` on 2 MiB SE, `0x15` on 512 KiB TI-83+) for fast headless testing.
  - `--load-mode link` transfers `.8xp` or `.8xk` files over TilEm2's virtual GrayLink port (`tilem_linkport_graylink_send_byte`) using TI-83+/84+ Silent Link for OS-level transfer testing (note: `.8xk` link installs require a ROM with an intact certificate page `0x3E`).
- **Automated tests without proprietary ROMs:** `tests/gen_test_roms.py` generates tiny, completely open-source synthetic 1 MiB TI-84+ Z80 test ROMs (including a boot trampoline on Flash page `0x3F`) and a synthetic `.8xp` program. No proprietary TI ROMs are committed.

## License & Attribution

- The vendored emulator core under `third_party/tilem-emu/` is **TilEm2 `libtilemcore`** (`emu/` from Debian `tilem_2.0.orig.tar.bz2`), Copyright © 2001 Solignac Julien, Copyright © 2004–2012 Benjamin Moody and the TilEm authors.
- `libtilemcore` (`emu/`) is licensed under the **GNU Lesser General Public License v2.1 or later (LGPL-2.1+)**; see the file headers in `third_party/tilem-emu/*.c` and `third_party/tilem-emu/tilem.h`. The original top-level TilEm2 `COPYING` file is also preserved in `third_party/tilem-emu/COPYING`.

## Fallback & Reference Projects

If future requirements outgrow this wrapper or require alternative ROM/boot strategies, check these references first:

- **BootFree:** Open-source replacement boot code used to combine an official TI `.8xu` OS upgrade into a bootable TI-84+ `.rom` image (note minor differences from retail boot page `0x3F` bcalls and USB boot routines on page `0x2F`).
- **WabbitEmu (`sputt/wabbitemu`, MIT):** [github.com/sputt/wabbitemu](https://github.com/sputt/wabbitemu). Strong fallback C core with built-in BootFree support (Linux/libretro feasibility proven by `nbarkhina/numero`).
- **N84 (`FerdinandoPH/n84`, GPL-3.0):** [github.com/FerdinandoPH/n84](https://github.com/FerdinandoPH/n84). Minimal headless runner (`n84-host`) useful as a simple cross-check prototype.
- **`siraben/ti84p-re`:** [github.com/siraben/ti84p-re](https://github.com/siraben/ti84p-re). Reference workflow running TI-84+ OS v2.55MP under headless TilEm for dynamic tracing and reverse engineering.
