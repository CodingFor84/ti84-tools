# AGENTS.md — `ti84-tools`

Repository containing cross-platform TI-84+ (monochrome Z80) developer tools:
- `ti84emu/`: headless C emulator CLI (`libtilemcore` + `stb_image_write.h` + built-in Z80/TI-OS disassembler & tracer), zero external library dependencies.
- `ti84dis/`: standalone C11 Z80 & TI-84+ disassembler CLI for `.8xp`, `.8xk`, `.bin`, and full `.rom` images (sharing `ti84_z80dis`).
- `z80-toolchain/`: `spasm-ng` / `rabbitsign` examples, `ti83plus.inc`, and smoke/milestone scripts.

## Build, Test & Install

Always use CMake + Ninja + CTest from the repo root:

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default --output-on-failure
```

For Release builds (and to keep global terminal binaries synced with the latest committed build):

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
cmake --install build-release --prefix "$HOME/.local"
```

Always run the Release build, test, and `cmake --install` sequence above after committing or pulling changes to `ti84emu` or `ti84dis` so `$HOME/.local/bin/{ti84emu,ti84dis}` stays synced with the latest verified build.

On Windows, configure inside an MSVC Developer Command Prompt (CI uses `ilammy/msvc-dev-cmd@v1`).

## Conventions

- Keep `ti84emu` zero-dependency and portable across Linux (GCC/Clang), macOS (Apple Clang), and Windows (MSVC/MinGW).
- Isolate third-party code warning suppression to `tilemcore` and `stb_image_write` targets; keep strict warnings (`-Wall -Wextra` / `/W3`) on `ti84emu/src/*.c` and `ti84dis/src/*.c`.
- Write automated tests in Python 3 stdlib only (`ti84emu/tests/run_tests.py`, `ti84dis/tests/run_tests.py`) so CTest runs identically on every OS without pip packages.
- Do not commit proprietary TI ROM images (`*.rom`) or save states (`*.sav`).
- Keep public docs and commit messages clean and free of internal workflow notes.

## Git Push Policy

- Never force-push `main`.
- Tagged releases (`v*`) trigger `.github/workflows/release.yml`, which strictly gates GitHub Release publishing on passing builds and CTest suites across Linux, macOS, and Windows. See `RELEASE.md` for the full release checklist and version-bump locations.
