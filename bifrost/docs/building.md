# Building

## What you need

- **MinGW-w64**, GCC 13 or later. The project is C++20 and uses `std::span`,
  designated initialisers and `<format>`-era library bits.
- **CMake** 3.21+ and **Ninja**.
- **zlib 1.3.2** and **stb** (master), unpacked as source trees.

MSVC configures and compiles too — the CMake file carries `/W4 /permissive-
/utf-8` for it — but the shipping builds are MinGW, and the `-static` link
options only apply there.

## Third-party sources

The build does not download anything. It expects both libraries already
unpacked in one directory:

```
external_source/
├── zlib-1.3.2/        (must contain CMakeLists.txt)
└── stb-master/        (must contain stb_image.h)
```

By default that directory is looked for two levels above the project, i.e. as a
sibling of the repository. Point somewhere else with:

```bash
cmake -S . -B build -G Ninja -DBIFROST_EXTERNAL_DIR=D:/src/thirdparty
```

If either is missing, configuring fails immediately with the path it tried
rather than failing later at the include.

zlib is built as a static library only — its tests, shared library and install
rules are all forced off, and it is added `EXCLUDE_FROM_ALL`. stb is
header-only, so one translation unit per header provides the implementation
(`src/third_party/`), compiled with warnings suppressed.

## Configure and build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build
```

Output lands in `build/` as `Bifrost.exe` and `Midgard.exe`. With no
`CMAKE_BUILD_TYPE` and no multi-config generator, the build defaults to
`Release`.

```bash
cmake --install build --prefix dist
```

## Targets

| target | kind | what it is |
| --- | --- | --- |
| `bifrost_common` | INTERFACE | the shared compile definitions and warning level |
| `bifrost_format` | STATIC | every reader — archive, models, map, sprites, formats, world |
| `bifrost_render` | STATIC | the Direct3D 11 viewport |
| `bifrost_res` | OBJECT | the compiled `.rc` (see below) |
| `bifrost` | EXE | `Bifrost.exe`, the archive browser |
| `midgard` | EXE | `Midgard.exe`, the world explorer |
| `stb_image`, `zlibstatic` | STATIC | third party |

`bifrost_format` links nothing that opens a window or touches a graphics
device, which is deliberate: a corpus-scanning harness can link it on its own
and run a reader over every file in `data.grf` without a display. That is how
each of the counts quoted throughout [`research/`](research) was produced.

## Two Windows-specific traps

**The resource script gets its own target.** MinGW's `windres` shells out to
`gcc -E` without quoting its `-I` arguments, so any include path containing a
space gets split and the preprocess fails — and the usual install paths on
Windows are full of spaces. Compiling `res/app.rc` in a separate OBJECT library
keeps every include flag away from it; the script needs only `<windows.h>` and
its sibling `resource.h`, both of which resolve with no `-I` at all.

**The executables link statically.** `-static-libgcc -static-libstdc++ -static`
plus `-municode`. Without the static runtime the binaries pick up whichever
`libstdc++-6.dll` and `libwinpthread-1.dll` happen to be on `PATH`, which on a
machine with more than one MinGW installed shows up as a silent
`0xC0000139` (entry point not found) at startup rather than a useful error.

## Compile definitions

`bifrost_common` sets `UNICODE`, `_UNICODE`, `WIN32_LEAN_AND_MEAN`, `NOMINMAX`,
`STRICT` and `_WIN32_WINNT=0x0601` for every target. `WIN32_LEAN_AND_MEAN`
means `<shellapi.h>` and `<mmsystem.h>` have to be included explicitly where
they are used — `src/client/main.cpp` does exactly that, with a comment saying
why.

## Non-Windows

Configuring fails on purpose:

```
Bifrost targets the Win32 API and only builds on Windows.
```

The readers themselves are portable — they take `std::span<const uint8_t>` and
return plain structs — but the shell, the viewport and the audio path are all
Win32. Splitting the readers out into a platform-neutral library is the obvious
next step if a cross-platform front end is ever wanted.
