# ti84-tools

Cross-platform tooling for monochrome TI-84+ (Z80) development:

- **`ti84emu/`** — Headless TI-84+ Z80 emulator CLI built on TilEm2's `libtilemcore` (LGPL-2.1+) and `stb_image_write.h` (public domain). Runs with zero external library dependencies on Linux, macOS, and Windows.
- **`z80-toolchain/`** — Examples, `ti83plus.inc`, and end-to-end verification scripts for assembling `.8xp` programs with `spasm-ng` and signing `.8xk` Flash apps with `rabbitsign`.

## Build & Test (`ti84emu`)

### Prerequisites

- CMake 3.20+
- Ninja
- A C11 compiler (GCC, Clang / Apple Clang, or MSVC)
- Python 3 (for running the automated test suite)

No `libpng`, GTK, X11, or `libtifiles2` packages are required.

### Linux / macOS / Windows (CMake + Ninja + CTest)

On Windows, run these commands from an **x64 Native Tools Command Prompt for VS** (so MSVC and Ninja are on `PATH`).

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default --output-on-failure
```

To build a Release binary and install it locally:

```bash
cmake --preset release
cmake --build --preset release
cmake --install build-release --prefix "$HOME/.local"
```

*(On Windows PowerShell, use `--prefix "$env:USERPROFILE\.local"`.)*

### Prebuilt Binaries

Tagged releases (`v*`) publish test-gated prebuilt archives with `SHA256SUMS.txt` on the GitHub Releases page:

- `ti84emu-linux-x64.tar.gz`
- `ti84emu-macos-universal.tar.gz`
- `ti84emu-windows-x64.zip`

## Z80 Assembly Toolchain

See [`z80-toolchain/README.md`](z80-toolchain/README.md) for setting up `spasm-ng` and `rabbitsign` and running the smoke tests.

```bash
bash z80-toolchain/smoke-test.sh
bash z80-toolchain/verify-milestone-1.sh
```
