# Build and Test Locally

SILICON is a C++23 Qt 6 application built with CMake. The Nix development shell
is the first-class and supported contribution environment: it provides the
project's toolchain, dependencies, and Git hooks together. Tests and benchmarks
are enabled by default. Windows builds use MinGW and the vcpkg integration
bootstrapped by CMake, but they do not provide the complete contributor tooling.

::: warning Debug builds and nightly builds
The commands below reproduce the README's local **Debug development build**.
They do not reproduce the downloadable nightly artifact: pushes to `main` publish
Windows and WASM **Release** snapshots named `silicon-unstable-*`. Pull-request
Windows and WASM snapshots are Debug builds. See [Continuous Integration](./ci.md).
:::

## Linux with Nix

Install [Nix](https://nixos.org/download.html) or
[Lix](https://lix.systems/install/) and enable the `nix-command` and `flakes`
experimental features. From a clone of SILICON, enter the development shell and
build the Debug configuration exactly as described in the README:

```bash
nix develop
mkdir build
cmake -G "Ninja" -Bbuild -DCMAKE_BUILD_TYPE=Debug
ninja -C build
```

The shell supplies CMake, Ninja, Qt, Yosys, GoogleTest, clang tools, GDB, DDD,
Valgrind, Doxygen, and the remaining native dependencies. Sanitizers are disabled
by default; enable AddressSanitizer and UndefinedBehaviorSanitizer explicitly with
`-DSILICON_ENABLE_SANITIZERS=ON` when needed.

::: warning Keep the development shell active
`nix develop` starts a shell in the current terminal. The repository's
`pre-commit` executable and configured hooks are available **only while this
shell is active**. Run the build, tests, commits, and pre-submission checks from
that shell. After opening a new terminal or leaving the shell, run `nix develop`
again before continuing contribution work.
:::

To configure an already-created build directory again, omit `mkdir build`.
CMake writes executables to the repository's `bin/` directory and libraries to
`lib/`, even though build metadata lives under `build/`.

## WebAssembly on Linux, including NixOS

Qt, its matching host tools, and JKQTMathText are built from source by the pinned
vcpkg baseline. The repository's WASM triplet compiles every target dependency
with native WASM exceptions and `SUPPORT_LONGJMP=wasm`, including C image and font
libraries. This avoids the `undefined symbol: emscripten_longjmp` link failure
from mixing the stock Qt SDK's JavaScript longjmp ABI with native exceptions. See
[Emscripten's exception and setjmp/longjmp requirements](https://emscripten.org/docs/porting/setjmp-longjmp.html#using-exceptions-and-setjmp-longjmp-together).

Use the dedicated WASM shell from a fresh terminal in the repository root:

```bash
nix develop --ignore-environment --keep HOME --keep TERM .#wasm
```

This shell supports **x86_64 Linux**, including NixOS. It supplies the native
build tools and an [FHS environment](https://nixos.org/manual/nixpkgs/stable/#sec-fhs-environments)
so the downloaded Emscripten executables can run on NixOS. It also
clears native Qt search paths. `--ignore-environment` prevents inherited native
library paths from contaminating the cross build. Use the normal `nix develop`
shell for commits and contributor checks; the WASM shell is for cross-compiling
and serving the app.

### Install Emscripten once

Match [WASM CI](./ci.md#snapshot-builds): **Emscripten 4.0.7** and a
single-threaded WASM build. vcpkg supplies Qt and its host tools; no separate Qt
SDK installation or `QT_HOST_PATH` is needed.
Run these commands inside the WASM shell:

```bash
export SILICON_WASM_SDK="$PWD/.cache/wasm"
mkdir -p "$SILICON_WASM_SDK"
git clone --depth 1 https://github.com/emscripten-core/emsdk.git \
  "$SILICON_WASM_SDK/emsdk"
"$SILICON_WASM_SDK/emsdk/emsdk" install 4.0.7
"$SILICON_WASM_SDK/emsdk/emsdk" activate 4.0.7
```

Emscripten is cached under the ignored `.cache/wasm/` directory. Downloads and
the first dependency build need network access. Building Qt for both the host
and WASM target can take considerable time and disk space.

### Configure and build

In each new WASM shell, activate Emscripten before configuring or rebuilding:

```bash
export SILICON_WASM_SDK="$PWD/.cache/wasm"
source "$SILICON_WASM_SDK/emsdk/emsdk_env.sh"
em++ --version
```

Prepare a separate vcpkg manifest using the same dependency filter as CI. This
keeps the native manifest intact. Explicitly select the repository's overlay
ports because the copied manifest lives in the build directory:

```bash
mkdir -p build/wasm/manifest
cp vcpkg.json build/wasm/manifest/vcpkg.json
bash ci/wasm_remove_deps.sh build/wasm/manifest/vcpkg.json

emcmake cmake \
  -S . -B build/wasm -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSILICON_USE_VCPKG=ON \
  -DSILICON_BUILD_TESTS=OFF \
  -DSILICON_BUILD_BENCHMARKS=OFF \
  -DVCPKG_MANIFEST_DIR="$PWD/build/wasm/manifest" \
  -DVCPKG_OVERLAY_PORTS="$PWD/vcpkg-ports" \
  -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$PWD/build/wasm/bin" \
  -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$PWD/build/wasm/lib" \
  -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY="$PWD/build/wasm/lib"
cmake --build build/wasm --parallel 2
```

CMake bootstraps the pinned vcpkg checkout and builds WASM dependencies even on
NixOS. The separate build, executable, and library directories let native and
WASM builds coexist. vcpkg selects the matching host tools automatically.
The WASM executable embeds `:/qt/etc/qt.conf` with `Prefix = /` so vcpkg's
relocatable Qt uses the browser's virtual filesystem root. Browsers do not have
an executable file from which Qt can infer its installation prefix.
Rebuild after source edits with the final command; repeat
manifest preparation and configuration after changing dependencies. Increase
`--parallel` if sufficient memory is available.

When migrating from the downloaded Qt SDK, use a fresh build directory (or
remove the old `build/wasm` directory first). Its CMake cache contains paths to
the old Qt SDK and dependencies built with a different exception ABI.

The project already enables native WASM exceptions and `-sEXIT_RUNTIME=0`.
It returns from `main()` and lets the browser drive Qt's event dispatcher.
Do not add the linker flag `--emrun`: the pinned Emscripten version rejects it
with `EXIT_RUNTIME=0`.

### Serve and test in a browser

Serve the generated HTML, JavaScript, and WASM together over HTTP:

```bash
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/wasm/bin
```

Open **http://127.0.0.1:8000/SILICON.html** in a current Firefox or Chromium
browser. Keep Developer Tools open and check that:

1. The UI remains responsive several seconds after startup, with no runtime-exit
   assertion, unhandled exception, or out-of-bounds memory access in the console.
2. Placing components, connecting wires, toggling inputs, and running a small
   simulation work; timers and waveform updates continue after startup.
3. Settings and file dialogs open and close correctly. Save/download a project,
   upload it again, and confirm the contents survive the round trip.
4. Opening an invalid project reports a load error while the app remains usable.

After rebuilding, reload the page with the browser cache disabled to load the
new `.js` and `.wasm` files together. Stop the server with Ctrl+C. C++ unit tests
remain part of the native workflow below; Emscripten builds do not run them.

## Windows with MinGW

Install a recent MinGW toolchain (the README records MinGW 13 as tested) and
[CMake](https://cmake.org/download/). MSVC is explicitly unsupported. CMake
bootstraps vcpkg and builds dependencies from source, so the first configure may
take a long time.

The README's Debug commands are:

```powershell
mkdir build
cmake -G "MinGW Makefiles" -Bbuild -DCMAKE_BUILD_TYPE=Debug
make -C build
```

Some MinGW installations expose the build tool as `mingw32-make` rather than
`make`. The generator-independent equivalent is:

```powershell
cmake --build build
```

The CI environment uses MinGW with Ninja instead of the `MinGW Makefiles`
generator. Both routes configure the same CMake project. Native macOS builds are
currently unsupported.

## Run tests

Run all discovered GoogleTest cases after a successful native build:

```bash
ctest --test-dir build --output-on-failure
```

To rerun a subset, list the discovered names and filter them:

```bash
ctest --test-dir build -N
ctest --test-dir build -R <test-name-pattern> --output-on-failure
```

Tests are not built under Emscripten. Yosys-dependent targets and tests are only
available when Yosys is present. When adding behavior, place focused coverage in
the relevant file under `tests/`; add a new target in `tests/CMakeLists.txt` only
when no existing test executable is a sensible home.

## Useful CMake options

The defaults reflect the contributor configuration:

| Option                      | Default | Purpose                                                        |
| --------------------------- | ------- | -------------------------------------------------------------- |
| `SILICON_BUILD_TESTS`       | `ON`    | Build native GoogleTest targets.                               |
| `SILICON_BUILD_BENCHMARKS`  | `ON`    | Build standalone performance benchmarks.                       |
| `SILICON_ENABLE_SANITIZERS` | `OFF`   | Enable address/undefined sanitizers on supported Linux builds. |
| `SILICON_USE_VCPKG`         | `ON`    | Bootstrap/use vcpkg for WASM and native builds outside Nix.     |

Disable a feature only when it is irrelevant to the task, and mention the
different configuration in the pull request's test notes.

## Formatting and static analysis

The `.clang-format` file defines the C++ format. The Git hook supplied by the
active development shell checks staged `.cpp` and `.hpp` lines when you commit.
To inspect formatting before committing, stage the intended changes and run:

```bash
python ci/git-clang-format --diff --staged \
  --extensions cpp,hpp --binary clang-format --
```

`.clang-tidy` records the project's static-analysis rules; use the generated
compilation database when running clang tooling. The corresponding CI behavior
is described under [Formatting assistant](./ci.md#formatting-assistant).

## Run the pre-submission policy check

From the active `nix develop` shell, run the same local policy checker used by
the pull-request workflow:

```bash
PR_COMPLIANCE_BASE_REF=upstream/main \
  pre-commit run pr-compliance --hook-stage manual
```

See [PR compliance](./ci.md#pr-compliance)
for the enforced checks and the one identity check that only Actions can run.

## Build the documentation

Use the dedicated Nix development shell from the repository root:

```bash
nix develop .#webpageDocs
cd webpage
bun install --frozen-lockfile
bun run build:docs
```

This configures an isolated native Debug build in `build/docs`, builds the component
reference generator, and runs the `user_docs` CMake target. It generates the
shared palette, component pages and light/dark HD PNG previews, then builds VitePress
into `webpage/dist/docs`. The generator uses the same registry, property schemas,
and graphical components as the editor, and lists editable properties including
conditional settings. Component pages use `/components/<component>.html`, with
category indexes linking to those pages. Generated reference files are ignored by
Git; update component metadata or property declarations to change their contents.

For the metadata and configuration examples that drive the reference, see
[component reference generation](../internals.md#component-reference-and-pin-configurations).

To use an existing native CMake build, configure it with
`-DSILICON_BUILD_DOCUMENTATION=ON`, then run
`cmake --build <build-directory> --target user_docs` from the webpage environment.
The `component_docs` target generates only the reference sources and PNGs. Previews
have transparent backgrounds, a longest side of at least 1920 pixels, and at least
four times their display resolution. Neither target requires building the
application executable. Native C++ and Qt dependencies
are included in the webpageDocs environment; the first build can take several minutes.

For frontend-only work use `nix develop .#webpage`, which provides Bun and Python
without native C++ or Qt dependencies. Run `bun run dev` for the homepage or
`bun run docs:dev` for VitePress. Generate the component reference once with
`bun run docs:generate` in `.#webpageDocs` before starting VitePress; rerun that
command after changing C++ component metadata or shapes. Full documentation builds
always regenerate the reference.
The complete website and VitePress
documentation build is `bun run build:all`. Doxygen API documentation is built
separately from the repository root with `doxygen Doxyfile`.

To build and preview the homepage, user docs, and API docs together, run
`./webpage/buildwebpage.sh` from the repository root. The script enters the
webpage Nix environment automatically. It generates the palette
CSS, builds all three surfaces, and serves them at
`http://127.0.0.1:8080/SILICON/`. Stop the server with Ctrl+C; its temporary preview
directory is removed automatically.

Before submitting a docs change, confirm that VitePress reports no dead local
links and inspect the relevant pages in the development server.

## Change the shared color palette

Edit `resources/app/palette.json` from the repository root. Its `light` and
`dark` objects use the same `SILICON_*` token names and six-digit hex colors.
Qt embeds this file; rebuild the app after edits. Existing theme settings still
select the light or dark palette.

CI uses the repository’s pinned Doxygen toolchain (`nix develop .#docs`).
It generates `webpage/theme/palette.css` using the Python standard library before
building the homepage, user docs, and Doxygen. The CSS is a build artifact listed
in `.gitignore`; commit the JSON and generator changes only.

For local builds, generate it explicitly from the repository root:

```bash
python3 ci/theme/generate.py
python3 ci/theme/generate.py --check
```

Vite and VitePress refuse to start or build without this file. They consume the
CSS directly, so regenerate it after editing the JSON; running development
servers pick up the changed CSS normally. Doxygen also requires this stylesheet,
and `WARN_AS_ERROR = YES` makes missing files and all documentation warnings
fatal. Build API docs with `doxygen Doxyfile` after generating the CSS.

Website styles map framework variables to the shared tokens; transparent
variations derive from tokens using `color-mix`. Static artwork is maintained
separately.

VitePress uses its built-in appearance switch. Doxygen uses its native
`HTML_COLORSTYLE = TOGGLE` control, with no custom HTML header or injected
controller. The homepage provides System, Light, and Dark choices using browser
APIs; it shares VitePress's preference key on the same origin. Doxygen manages
its own preference. All browser preferences are independent of the Qt setting.
