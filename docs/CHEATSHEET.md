# Platemaker — build & package cheatsheet

Pipeline: **configure → build → [test] → package**.
Each `cmake --build` / `ctest` / `cpack` needs the matching `cmake --preset`
(configure) to have run first in that build dir. `cmake --workflow` glues
configure + build + package into one command.

Preset names are `platform-buildtype` and tell you the build type directly:
`linux-release`, `linux-debug`, `mingw-release`, `mingw-debug`
(plus `linux-asan` for local sanitizer runs, `msvc-release` / `msvc-debug`).

Every package run produces **two** archives in `dist/`:
- `platemaker-dev-…`  → headers + cmake config + import lib + runtime libs
- `platemaker-cli-…`  → `platemaker-cli` + a self-contained copy of the runtime

Build type is encoded in the archive name (`-release` / `-debug`); debug archives
keep their symbols (no strip).

---

## Linux · Release

```bash
cmake --preset linux-release          # configure
cmake --build --preset linux-release  # build
ctest --preset linux-release          # test (optional)
cmake --workflow --preset dist-linux-release   # configure + build + package
# → dist/platemaker-dev-0.1.1-linux-x86_64-release.tar.gz
# → dist/platemaker-cli-0.1.1-linux-x86_64-release.tar.gz
```

## Linux · Debug

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
cmake --workflow --preset dist-linux-debug
# → dist/platemaker-dev-0.1.1-linux-x86_64-debug.tar.gz   (unstripped)
# → dist/platemaker-cli-0.1.1-linux-x86_64-debug.tar.gz   (unstripped)
```

## Windows MinGW · Release

Run in any shell with the MSYS2 MinGW64 env on PATH (`gcc`, `ninja`, `pkg-config`,
`PKG_CONFIG_PATH` → `C:\msys64\mingw64\lib\pkgconfig`).

```powershell
cmake --preset mingw-release
cmake --build --preset mingw-release
ctest --preset mingw-release
cmake --workflow --preset dist-mingw-release
# → dist/platemaker-dev-0.1.1-windows-mingw-release.zip
# → dist/platemaker-cli-0.1.1-windows-mingw-release.zip
```

## Windows MinGW · Debug

```powershell
cmake --preset mingw-debug
cmake --build --preset mingw-debug
ctest --preset mingw-debug
cmake --workflow --preset dist-mingw-debug
# → dist/platemaker-dev-0.1.1-windows-mingw-debug.zip    (unstripped)
# → dist/platemaker-cli-0.1.1-windows-mingw-debug.zip    (unstripped)
```

```powershell
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release
cmake --workflow --preset dist-msvc-release
# → dist/platemaker-dev-0.1.1-windows-msvc-release.zip
# → dist/platemaker-cli-0.1.1-windows-msvc-release.zip
```

---

## Package only (build already done)

`cpack` reuses an existing build tree and emits both archives:

```bash
cpack --preset linux-release      # or linux-debug / mingw-release / mingw-debug
```

## Local install (develop the Qt GUI against the lib)

Installs to `install/<preset>/` (no archive). Point the GUI's `LIBPLATEMAKER_DIR`
at that folder.

One step, without building the tests: the release script runs the `dist-<preset>` workflow (in
`build/dist-<preset>`, so the development tree is left alone), then installs it to `install/<preset>/`.

```powershell
.\scripts\make_release.ps1 -Preset msvc-release    # or several: msvc-release, msvc-debug; none = all four
```

```bash
scripts/make_release.sh linux-release              # none = both
```

By hand, with the tests built:

```powershell
cmake --preset mingw-debug
cmake --build --preset mingw-debug
cmake --install build/mingw-debug
# → install/mingw-debug/   (set LIBPLATEMAKER_DIR to this in Qt Creator)
```

```powershell
cmake --preset msvc-debug
cmake --build --preset msvc-debug
cmake --install .\build\msvc-debug\ --config Debug
# → install/msvc-debug/   (set LIBPLATEMAKER_DIR to this in Qt Creator)
```

```powershell
cmake --preset msvc-release
cmake --build --preset msvc-release
cmake --install .\build\msvc-release\ --config Release
# → install/msvc-release/   (set LIBPLATEMAKER_DIR to this in Qt Creator)
```

```bash
cmake --install build/linux-system
cmake --install build/linux-debug
cmake --install build/linux-release
```
> Linux builds in `$HOME/build/platemaker/<preset>` (not `./build`), so install from there:
> ```bash
> cmake --install ~/build/platemaker/linux-release
> ```
> `--config Release` is only needed for MSVC (multi-config); Ninja presets (MinGW/Linux)
> bake the build type at configure time.

## Local sanitizer build (not packaged)

```bash
cmake --preset linux-asan
cmake --build --preset linux-asan
ctest --preset linux-asan
```

## Local coverage report (Linux / WSL, as CI measures it)

gcovr comes from pipx, so it is the latest release, as CI's pip install is: the distribution's
`gcovr` package can be a major version behind (7.2 on Ubuntu 26.04). pytest (the CLI tests) can come
from the distribution.

```bash
sudo apt install pipx python3-pytest && pipx install gcovr   # once
cmake --preset linux-coverage
cmake --build --preset linux-coverage
ctest --preset linux-coverage          # the fault-injection tests run here only (ELF)
gcovr --root . --filter lib/ --exclude-throw-branches --exclude-unreachable-branches \
      --exclude-noncode-lines --txt-summary --fail-under-line 100 --fail-under-branch 90 \
      build/linux-coverage
```

## MSVC (secondary)

```powershell
cmake --workflow --preset dist-msvc-release
# → dist/platemaker-dev-0.1.1-windows-msvc-release.zip + platemaker-cli-…
```
> The Qt GUI links with MinGW; an MSVC-built lib mismatches its name mangling.
> Use MSVC only for standalone CLI / testing, not for GUI consumption.
