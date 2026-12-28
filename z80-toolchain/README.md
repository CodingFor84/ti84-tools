# Linux Z80 Assembly Toolchain (Monochrome TI-84+)

This directory holds a minimal, reproducible smoke test for assembling monochrome TI-84+ / TI-83+ Z80 programs (`.8xp`) on Ubuntu Linux x64 using **`spasm-ng`** and signing Flash apps (`.8xk`) with **`rabbitsign`**.

For full background, trade-offs, and licensing notes, see:
- `.agents/tracks/agent-z80-toolchain/research/linux-z80-toolchain.md` (Ticket 29)

## What gets installed

- **`spasm`** (`$HOME/.local/bin/spasm`) — built from [alberthdev/spasm-ng](https://github.com/alberthdev/spasm-ng) with `NO_APPSIGN=1` (no OpenSSL/GMP build deps needed).
- **`rabbitsign`** (system package) — signs `.8xk` Flash apps using the built-in `0104` freeware key.

## Fresh-VM install steps

### 1. Install `rabbitsign` and build tools

```bash
sudo apt-get update
sudo apt-get install -y build-essential rabbitsign
rabbitsign --version
```

### 2. Build and install `spasm-ng`

Clone into `$HOME/work/` (not `/tmp`, which may be mounted `noexec`):

```bash
git clone --depth 1 https://github.com/alberthdev/spasm-ng.git "$HOME/work/build-spasm-ng"
cd "$HOME/work/build-spasm-ng"
make NO_APPSIGN=1 -j"$(nproc)"
mkdir -p "$HOME/.local/bin"
cp spasm "$HOME/.local/bin/spasm"
chmod +x "$HOME/.local/bin/spasm"
```

Ensure `$HOME/.local/bin` is on your `PATH`:

```bash
export PATH="$HOME/.local/bin:$PATH"
spasm -H
```

*(Note: `make version` may print a harmless error if `./version.sh` is not runnable in your environment; `version.h` is already present in the repo and `make NO_APPSIGN=1` compiles cleanly.)*

## Smoke test

From the repository root:

```bash
export PATH="$HOME/.local/node22/bin:$HOME/.local/bin:$PATH"
bash tools/z80-toolchain/smoke-test.sh
```

The script:
1. Checks that `spasm`, `rabbitsign`, and `python3` are on `PATH`.
2. Assembles `tools/z80-toolchain/examples/hello.asm` into a temporary `.8xp` file (using `-N -T`).
3. Verifies the TI-83+/84+ `**TI83F*` magic header, `1a0a00` secondary signature, data section length, variable type (`0x05`/`0x06`), `BB 6D` assembly token prefix, and 16-bit little-endian checksum.

## Using `ti83plus.inc` (licensing note)

**Do not commit `ti83plus.inc` into this repository.** As documented in Ticket 29 (`research/linux-z80-toolchain.md`), classic `ti83plus.inc` carries a Texas Instruments copyright notice rather than an open-source license.

- **Small examples in this repo** (like `examples/hello.asm`) define only the exact numeric OS entry points they need.
- **Full local builds** can fetch `ti83plus.inc` externally into a gitignored folder (`tools/z80-toolchain/inc/ti83plus.inc`) from either:
  - `spasm-ng`: `inc/ti83plus.inc` inside `$HOME/work/build-spasm-ng/`
  - WikiTI: `https://wikiti.brandonw.net/index.php?title=83Plus:OS:ti83plus.inc`

Pass the directory to `spasm` with `-I`:

```bash
spasm -I tools/z80-toolchain/inc myprog.asm myprog.8xp
```

## Signing a Flash app (`.8xk`)

Because `spasm` is built with `NO_APPSIGN=1`, delegate Flash app signing to `rabbitsign`:

```bash
rabbitsign -g myapp.hex   # sign into .8xk using built-in 0104 freeware key
rabbitsign -c myapp.8xk   # verify an existing signature (exit 0 = valid)
```

## Files

- `examples/hello.asm` — minimal clean-room TI-84+ homescreen Hello World source.
- `smoke-test.sh` — end-to-end assemble + `.8xp` format/checksum validator.
- `README.md` — this guide.
