# Z80 Assembly Toolchain (Monochrome TI-84+)

This directory holds examples, `ti83plus.inc`, and smoke tests for assembling monochrome TI-84+ / TI-83+ Z80 programs (`.8xp`) with **`spasm-ng`** and signing Flash apps (`.8xk`) with **`rabbitsign`**.

## What gets installed

- **`spasm`** (`$HOME/.local/bin/spasm`): built from [alberthdev/spasm-ng](https://github.com/alberthdev/spasm-ng). Building with `libgmp-dev` and `libssl-dev` (default `make`, without `NO_APPSIGN=1`) enables **built-in `0104` freeware Flash App signing** directly (`spasm myapp.asm myapp.8xk`).
- **`rabbitsign`**: optional standalone `.8xk` signer/verifier. *(Note: Debian/Ubuntu's `rabbitsign` `+dmca1` package strips the `0104` key files, so prefer `spasm-ng` with built-in signing on Linux.)*

## Install steps

### 1. Install build dependencies (and optional `rabbitsign`)

On Debian or Ubuntu Linux:

```bash
sudo apt-get update
sudo apt-get install -y build-essential libgmp-dev libssl-dev rabbitsign
rabbitsign --version
```

On macOS or Windows, install a C/C++ toolchain (`xcode-select --install` on macOS, or MSVC/MSYS2 on Windows) plus GMP and OpenSSL (or pass `NO_APPSIGN=1` if you only assemble `.8xp` programs).

### 2. Build and install `spasm-ng`

Clone into a writable local directory and build with native `.8xk` signing enabled:

```bash
git clone --depth 1 https://github.com/alberthdev/spasm-ng.git build-spasm-ng
cd build-spasm-ng
make -j"$(nproc)"
mkdir -p "$HOME/.local/bin"
cp spasm "$HOME/.local/bin/spasm"
chmod +x "$HOME/.local/bin/spasm"
```

*(On macOS, replace `$(nproc)` with `$(sysctl -n hw.ncpu)`.)*

Ensure `$HOME/.local/bin` is on your `PATH`:

```bash
export PATH="$HOME/.local/bin:$PATH"
spasm -H
```

*(Note: `make version` may print a harmless error if `./version.sh` is not runnable in your environment; `version.h` is already present in the repo and `make NO_APPSIGN=1` compiles cleanly.)*

## Smoke test

From the repository root:

```bash
bash z80-toolchain/smoke-test.sh
```

The script:
1. Checks that `spasm`, `rabbitsign`, and `python3` are on `PATH`.
2. Assembles `z80-toolchain/examples/hello.asm` into a temporary `.8xp` file (using `-N -T`).
3. Verifies the TI-83+/84+ `**TI83F*` magic header, `1a0a00` secondary signature, data section length, variable type (`0x05`/`0x06`), `BB 6D` assembly token prefix, and 16-bit little-endian checksum.

## Using `ti83plus.inc`

`z80-toolchain/inc/ti83plus.inc` is included in this repository with the original Texas Instruments copyright notice intact so you can assemble directly with `-I`:

```bash
spasm -I z80-toolchain/inc myprog.asm myprog.8xp
```

Minimal standalone examples (like `examples/hello.asm`) also work with inline numeric equates alone.

## Signing a Flash app (`.8xk`)

When `spasm` is built with `libgmp-dev` and `libssl-dev` (recommended), it signs `.8xk` Flash apps directly using its built-in `0104` freeware key:

```bash
spasm -I z80-toolchain/inc myapp.asm myapp.8xk
```

If you built `spasm` with `NO_APPSIGN=1` and have an upstream `rabbitsign` build with `0104.key` installed (note that Debian's `+dmca1` package omits it), you can sign Intel HEX output with:

```bash
rabbitsign -g myapp.hex   # sign into .8xk using 0104 freeware key
rabbitsign -c myapp.8xk   # verify an existing signature (exit 0 = valid)
```

## Files

- `examples/hello.asm`: minimal clean-room TI-84+ homescreen Hello World source.
- `examples/counter.asm`: interactive key-driven counter example.
- `inc/ti83plus.inc`: Texas Instruments TI-83+/84+ OS equates header.
- `smoke-test.sh`: end-to-end assemble + `.8xp` format/checksum validator.
- `verify-milestone-1.sh`: end-to-end counter example verification script.
- `README.md`: this guide.
