# Release Guide (`ti84-tools`)

Releases are built, tested, packaged, and published automatically by [`.github/workflows/release.yml`](.github/workflows/release.yml) whenever a version tag matching `v*` (such as `v0.3.0`) is pushed to GitHub.

## What the Workflow Produces

Every tagged release runs `build-and-test` (`fail-fast: true`) across three platforms before the `publish` job creates the GitHub Release:

| Platform | Runner | Archive | Contents |
| --- | --- | --- | --- |
| Linux (x64) | `ubuntu-latest` | `ti84-tools-linux-x64.tar.gz` | `ti84emu`, `ti84dis` |
| macOS (universal `arm64` + `x86_64`) | `macos-latest` | `ti84-tools-macos-universal.tar.gz` | `ti84emu`, `ti84dis` |
| Windows (x64, MSVC) | `windows-latest` | `ti84-tools-windows-x64.zip` | `ti84emu.exe`, `ti84dis.exe` |
| Checksums | `ubuntu-latest` | `SHA256SUMS.txt` | SHA-256 hashes for all three archives |

If any build or CTest suite fails on any OS, `publish` is skipped and no release is created.

## Step-by-Step Release Checklist

### 1. Bump Version Numbers in Sync

Update the version string (`X.Y.Z`) in all six places so CMake metadata and `--version` output match the tag:

- `CMakeLists.txt` — `project(ti84-tools VERSION X.Y.Z ...)`
- `ti84emu/CMakeLists.txt` — `project(ti84emu VERSION X.Y.Z ...)`
- `ti84dis/CMakeLists.txt` — `project(ti84dis VERSION X.Y.Z ...)`
- `ti84emu/src/main.c` — `#define TI84EMU_VERSION "X.Y.Z"`
- `ti84dis/src/main.c` — `#define TI84DIS_VERSION "X.Y.Z"`
- `ti84emu/src/config.h` — `#define PACKAGE_VERSION "X.Y.Z"`

### 2. Verify a Clean Local Release Build

From the repository root:

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
```

Confirm both binaries report the expected version:

```bash
./build-release/ti84emu/ti84emu --version
./build-release/ti84dis/ti84dis --version
```

### 3. Optional Dry-Run via GitHub Actions

Before tagging, you can test the full 3-OS build, CTest suite, and archive packaging without publishing a GitHub Release:

1. Push your commits to `main`.
2. Open **Actions → Release → Run workflow** (`workflow_dispatch`).
3. Confirm all three `Build & Test` jobs pass and upload their archive artifacts (`publish` only runs on `refs/tags/v*`).

### 4. Commit, Tag, and Push

Commit the version bump (and any updated release notes or README changes) to `main`, then create an annotated SemVer tag and push both:

```bash
git tag -a vX.Y.Z -m "Release vX.Y.Z"
git push --follow-tags
```

### 5. Verify the Published GitHub Release

1. Watch **Actions → Release** until `Build & Test` (Linux, macOS, Windows) and `Publish GitHub Release` finish green.
2. Open the new release under **Releases** and confirm all four assets are attached:
   - `ti84-tools-linux-x64.tar.gz`
   - `ti84-tools-macos-universal.tar.gz`
   - `ti84-tools-windows-x64.zip`
   - `SHA256SUMS.txt`
3. Review the auto-generated release notes (`generate_release_notes: true` plus the install instructions template from `.github/workflows/release.yml`) and edit if you want to highlight major changes.

### 6. Sync Local Installed Binaries (Optional)

If you use `ti84emu` and `ti84dis` globally from `$HOME/.local/bin`, reinstall from the Release build:

```bash
cmake --install build-release --prefix "$HOME/.local"
```

## Recovering From a Failed Tag

If `build-and-test` fails after pushing a tag (before `publish` runs), fix the issue on `main`, then either bump to the next patch tag or move the unpublished tag:

```bash
git tag -d vX.Y.Z
git push origin :refs/tags/vX.Y.Z
git tag -a vX.Y.Z -m "Release vX.Y.Z"
git push --follow-tags
```

Once a GitHub Release is already published and downloaded by users, prefer cutting a new patch release (`vX.Y.(Z+1)`) instead of moving an existing tag.
