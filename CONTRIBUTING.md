# Contributing to `ti84-tools`

Thanks for helping improve `ti84-tools`. This guide covers building from source, running automated tests, and following repository conventions.

## Prerequisites

- **CMake 3.20+**
- **Ninja**
- **A C11 compiler:** GCC, Clang / Apple Clang, or MSVC
- **Python 3** (standard library only; no `pip` packages required)

No `libpng`, GTK, X11, or `libtifiles2` packages are needed.

On Windows, open an **x64 Native Tools Command Prompt for VS** before running the commands below so MSVC and Ninja are on `PATH`.

## Building and Testing

From the repository root, configure, build, and run the automated synthetic-ROM test suite:

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default --output-on-failure
```

To build an optimized Release binary and install it locally:

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
cmake --install build-release --prefix "$HOME/.local"
```

On Windows PowerShell, replace the prefix with `"$env:USERPROFILE\.local"`.

### Z80 Toolchain Scripts

After installing `spasm-ng` and `rabbitsign` (see [`z80-toolchain/README.md`](z80-toolchain/README.md)), run the assembler smoke test and end-to-end counter check:

```bash
bash z80-toolchain/smoke-test.sh
bash z80-toolchain/verify-milestone-1.sh
```

## Repository Layout

- `ti84emu/` — Headless C emulator CLI (`src/`), vendored `libtilemcore` (`third_party/tilem-emu/`), shared `ti84_z80dis` library, and Python 3 test suite (`tests/`).
- `ti84dis/` — Standalone C11 Z80 & TI-84+ disassembler CLI (`src/`) and Python 3 test suite (`tests/`).
- `z80-toolchain/` — `ti83plus.inc`, minimal Z80 examples (`examples/`), and verification scripts.
- `.github/workflows/` — Cross-platform CI and tag-triggered release workflows (`linux`, `macos`, `windows`).

## Conventions

- **Keep `ti84emu` and `ti84dis` zero-dependency and portable** across Linux (GCC/Clang), macOS (Apple Clang), and Windows (MSVC/MinGW).
- **Keep strict compiler warnings on our code:** Leave warning suppression isolated to the `tilemcore` and `stb_image_write` targets, and keep `-Wall -Wextra` (or `/W3` on MSVC) clean for `ti84emu/src/*.c` and `ti84dis/src/*.c`.
- **Use Python 3 standard library only for tests** (`ti84emu/tests/run_tests.py`, `ti84dis/tests/run_tests.py`) so CTest runs the same way on every OS without extra installs.
- **Never commit proprietary ROMs or save states:** Leave `*.rom` and `*.sav` files out of git history. Use `ti84emu/tests/gen_test_roms.py` for automated test fixtures.
- **Keep docs synchronized:** When you add, rename, or change a CLI flag or output format, update `README.md`, `ti84emu/README.md`, and `ti84dis/README.md` in the same pull request.

## Pull Requests and Releases

1. Branch from `main` and make focused commits.
2. Confirm `ctest --preset default --output-on-failure` passes locally.
3. Open a pull request describing the user-visible change and how you tested it.

Tagged releases (`v*`) trigger `.github/workflows/release.yml`, which builds and tests Linux, macOS (universal), and Windows archives before publishing the GitHub Release with `SHA256SUMS.txt`.
