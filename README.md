<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/Nekomata_dark.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/Nekomata_light.png">
    <img alt="Nekomata — native hot-reload for C/C++" src="assets/Nekomata_light.png" width="420">
  </picture>
</p>

# Nekomata

Nekomata is an open-source, **true-native hot-reload library for C/C++**. It
maps changed source and header inputs to affected translation units, consumes
complete object-file generations produced by the application's build
integration, relocates them against the live process's real addresses, and
redirects function entry points:

- **no restarts** — the process keeps running, the next call takes the new code
- **no refactor** — no plugins, no interface indirection, no library splits
- **state preserved** — globals and statics keep their values across reloads

[![CI](https://github.com/sentomk/Nekomata/actions/workflows/ci.yml/badge.svg)](https://github.com/sentomk/Nekomata/actions/workflows/ci.yml)

## Status

The core mechanism works end to end on Linux/ELF. What follows is the honest
boundary: what Nekomata does today, and what it refuses rather than what nobody
has tried yet.

| Capability | Today |
|---|---|
| Hot reload | one or more translation units per atomically published generation, `-O0`, Linux/ELF |
| Managed groups | embedded ELF descriptors, immutable multi-consumer generation streams, managed `watch()`/`unwatch()`, and structured update events |
| Build integration | the CMake adapter is implemented (`nekomata_add_reload_group`/`_unit`, in-tree or from an installed package); GNU Make, GN, and Meson adapters are specified but not implemented yet |
| Dependency discovery | legacy GCC/Clang Make depfiles through `depfile_planner`; incomplete graphs are rejected |
| State preservation | globals and statics keep their values across reloads |
| Multiple functions per reload | yes — applied all-or-nothing; a failed attempt rolls back |
| PIE binaries | yes, when hot objects are built `-fpie` (GOT-style `-fpic` is not supported yet) |
| Cross-TU references | supported inside one published generation — fresh code can call functions and access mutable objects defined by sibling objects, including brand-new symbols |
| New globals | simple mutable `.data`/`.bss` objects receive persistent storage; thread-local, dynamic/non-trivial initialization, initializer relocations, and changed layouts are refused |
| Virtual functions | not supported yet — a vtable that needs relocation is refused with a diagnostic |
| Optimized builds (`-O2`) | Android arm64 reload groups support `-O2`; the Linux/ELF object backend requires `-O0` |
| Platforms | Linux/ELF, Android arm64 shared modules and browser WASM side modules |
| Compilers | GCC ≥ 11 or Clang ≥ 14 for live reload; MSVC 2022 for portability builds |
| TUI reload control | experimental — its manual trigger does not coordinate application threads yet |

Thread coordination is the caller's responsibility. `reload_session` performs
no internal synchronization, so its member calls must be externally serialized.
Before calling `update()`, the caller must ensure that no thread can enter or
execute reloadable code, and keep that code quiescent until `update()` returns.
All objects in one published generation are prepared before the first entry
write and committed together or rolled back together. See the
[reload model](docs/reload-model.md) for the ready-marker format.

## Try it in the browser

<https://sentomk.github.io/Nekomata/> runs a flock of boids in the page and
publishes new behavior generations into it, including a bug fix, while the
world keeps its state. [`examples/flock`](examples/flock/) is its source; run
it locally to edit the C++ yourself and watch each save reload.

## Try it on Android arm64

Android arm64 applications can consume `nekomata::neko` and declare reload
groups with C++17. Build the Nekomata runtime with a C++20 toolchain. The
package and application must use compatible Android C++ runtime libraries.

The Android backend reloads declared groups of native functions. The Android
linker loads an immutable shared library per generation. Code inside the group
can be optimized and inlined. Calls from the host go through a typed
`neko::android::plt_slot<decltype(function)>`. Keep persistent state in the host
and pass it to the group. Module globals belong to their own generation.

```cmake
find_package(nekomata CONFIG REQUIRED)
include("${nekomata_DIR}/nekomata.cmake")
nekomata_add_reload_group(counter SOURCES module.cpp GROUP_ID counter
  ABI_ID counter-v1 ENTRIES advance EXPORT_HEADER module.hpp
  PLT_HEADER slots.hpp MANIFEST_PATH counter/latest)
target_link_libraries(my_native_host PRIVATE nekomata::neko counter)
```

Declare `int advance(int*)` in `module.hpp`. In `slots.hpp`, include that header
and `<neko/android.hpp>`, then define
`neko::android::plt_slot<decltype(advance)> advance_slot{"counter", "advance"};`.
The generated host registration includes this definition once. Host callers
can use an extern declaration of the slot.

```cpp
neko::reload_session session{neko::android::create_backend(module_root)};
session.watch();
// At a safe point, with every caller of this group quiescent:
(void)session.update();
if (advance_slot) advance_slot(&host_counter);
```

Build the host publisher natively and set `NEKOMATA_PUBLISHER_EXECUTABLE` to
its path when configuring the Android build. After an edit, build the
`counter_reload` target. Under `nekomata-android/counter` in the build tree,
copy the newly named file from `modules/` to `module_root/counter/modules/`
in the development app's private directory and mark it read-only. Then transfer `latest` to a
temporary file beside the device manifest and rename it to `counter/latest`.
The next successful `update()` switches all entries together. Loaded
generations remain resident so previously issued pointers stay valid.
Keep module initialization side-effect free. Change `ABI_ID` and rebuild
the host when entry signatures or persistent state layouts change.

With an Android NDK, CMake, Ninja and an attached arm64 device, the
[installed-package fixture](tests/e2e/android/session/) exercises five
generations, including ABI and digest rejection, in one native process:

```sh
bash tests/e2e/android/build_consumer.sh "$ANDROID_NDK_HOME" build/android
bash tests/e2e/android/run_device.sh build/android
```

### Interpose groups

Slots need every reloadable entry declared up front. An interpose group
instead replaces the host library's own functions: recompile any of the host's
translation units, link the result against the unchanged host, and publish it
with `neko_publisher android-interpose --host <library> --module <generation>`.
The CMake adapter does all three:

```cmake
nekomata_add_reload_group(logic SOURCES logic.cpp MODE INTERPOSE HOST_TARGET host)
target_link_libraries(host PRIVATE logic)
```

After an edit, building `logic_reload` recompiles the group's sources and
publishes a generation without relinking `host`.
Every strong function the generation defines that the host also defines is
redirected at the host's entry, so direct, member and virtual calls from
unchanged code reach it. Data both define, such as inline singletons, guards
and vtables, is bound to the host's object.

With the baseline host already built, build `logic_preview` to inspect the
candidate without loading it, relinking the host, or publishing an offer.
The report lists matching ELF linkage names, distinct host addresses and
aliases that share those addresses. A generation-only helper is not a match.
To reject an unexpected set instead of filtering functions out, opt in when
declaring the group:

```cmake
nekomata_add_reload_group(logic SOURCES logic.cpp MODE INTERPOSE HOST_TARGET host
  EXPECTED_REDIRECTS_FILE "${CMAKE_CURRENT_SOURCE_DIR}/logic.redirects")
```

Use one exact ELF linkage name per line, not a demangled signature. An empty
file requires zero matches; omitting the option keeps automatic discovery.
The check compares matched **names**, not counts: a host-only alias is shown
in the preview but is not a separate match. `logic_reload` reports missing
and unexpected names and leaves the previous offer untouched on mismatch.
This is an offline symbol check for sectioned AArch64 shared libraries, not
proof of loadability, entry eligibility or ABI compatibility. It does not
change the manifest or constrain the runtime independently of the publisher.

```cpp
neko::reload_session session{neko::android::create_interpose_backend(
    {module_root, "libhost.so", {{"logic", "logic/latest"}}})};
session.watch();
// At a safe point, with every caller of the host's reloadable code quiescent:
(void)session.update();
```

If an entry write fails, `update()` reports a `commit_failed` rejection only
when all modified entry bytes and RX page permissions have been restored.
The previous generation stays active and a later offer can be applied.
If rollback itself fails, the session throws instead: keep callers quiescent
and restart the process. Catching the exception or creating another session
cannot repair an indeterminate set of live entries.

The host must export its symbols with default visibility (inline functions
included) and keep a GNU build ID; generations must keep default visibility
and must not be linked with `-Bsymbolic`. Each redirected host entry takes a
16-byte jump: build the host with `-fpatchable-function-entry=4` to reserve
it. A toolchain without that flag still works for functions at least 16 bytes
long whose first three instructions make no call and that never branch back
into those 16 bytes; any other entry rejects the generation. A generation is applied only to the host
build whose ID its offer names. State that is local to a reloaded translation
unit, such as a file-scope variable or a static inside a non-inline function,
starts fresh in each generation. The
[interpose fixture](tests/e2e/android/interpose/) runs with the commands above.

## Try it (Linux)

```sh
bash scripts/configure.sh debug
bash scripts/build.sh debug
bash build/debug/examples/hello_reload/run_demo.sh
```

The demo edits `tick()` from `++g_counter` to `g_counter += 10` while the
process runs, and asserts the counter continues from its old value: state
survives the swap, no restart. Expected transcript:
`examples/hello_reload/expected_output.txt`.

## When you should NOT use Nekomata

Being honest about the boundary is part of the design:

- **Restarts cost seconds?** Use mold/lld + ccache + incremental builds — faster
  and more reproducible. Nekomata sells *state preservation*, not raw speed.
- **Stateless, rolling-restart services?** Hot reload is a non-need.
- **Compliance-forbid self-modifying code** (finance/aviation/medical)? Skip.
  Nekomata is a development-time tool, not a production hot-patcher.
- **Verification & release builds** must stay reproducible and clean — hot reload
  serves iteration only and never enters shipped artifacts.

## Building from source

### Requirements and pinned tools

Requirements: Python ≥ 3.8 with `venv`, plus a C++20 compiler (GCC ≥ 11 /
Clang ≥ 14 / MSVC 2022). A default developer build is:

```sh
bash scripts/configure.sh debug
bash scripts/build.sh debug
bash scripts/test.sh debug
```

`configure.sh` takes a preset name first and forwards any remaining arguments
to CMake. `build.sh` and `test.sh` likewise forward additional arguments to
`cmake --build` and CTest. All shell entrypoints invoke `tools/envsetup.py`
automatically; it only installs and verifies CMake 3.31.10, Ninja 1.13.2 and
clang-format 22.1.8 in the ignored `.tools/venv`. Exact pins live in
`tools/requirements.txt`, shared by local development and CI. The first
bootstrap needs network access unless that environment is already populated.

### CMake options

| Option | Default | Effect |
|---|---:|---|
| `NEKOMATA_BUILD_TESTS` | `ON` | Build the test suites and register them with CTest. |
| `NEKOMATA_BUILD_TOOLS` | `ON` | Build development-only utilities; these are not a supported driver CLI. |
| `NEKOMATA_BUILD_EXAMPLES` | `ON` | Build the Linux acceptance demo and playground. |
| `NEKOMATA_BUILD_FUZZ` | `OFF` | Build the Linux/Clang libFuzzer targets; normally enabled by the `fuzz` preset. |
| `NEKOMATA_TUI` | `OFF` | Build the optional `nekomata::tui` library and TUI tests. |
| `NEKOMATA_WARNINGS_AS_ERRORS` | `ON` | Promote project warnings to errors. |
| `NEKOMATA_ENABLE_SANITIZERS` | `OFF` | Enable sanitizers; normally enabled by the `asan` preset. |
| `NEKOMATA_ENABLE_CLANG_TIDY` | `OFF` | Run clang-tidy on library, platform and development-tool targets. |
| `NEKOMATA_ENABLE_DWARF_INSPECTION` | `ON` | Build Linux DWARF metadata support and its tests. |

For a smaller library-only build:

```sh
bash scripts/configure.sh release \
  -DNEKOMATA_BUILD_TESTS=OFF \
  -DNEKOMATA_BUILD_TOOLS=OFF \
  -DNEKOMATA_BUILD_EXAMPLES=OFF \
  -DNEKOMATA_ENABLE_DWARF_INSPECTION=OFF
bash scripts/build.sh release --target neko
```

### Enabling the TUI

The TUI is an optional library, not a separate product driver. Enable it at
configure time, then link `nekomata::tui` alongside `nekomata::neko`:

```sh
bash scripts/configure.sh debug -DNEKOMATA_TUI=ON
bash scripts/build.sh debug
bash scripts/test.sh debug -R '^neko\.tui\.'
```

The build first tries an installed Glyph package. Point CMake at that prefix
with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. If Glyph is not installed, CMake
fetches the pinned Glyph v0.4.0 source, which requires network access on first
configuration. Restricted or offline environments can provide a checkout
directly:

```sh
bash scripts/configure.sh debug \
  -DNEKOMATA_TUI=ON \
  -DFETCHCONTENT_SOURCE_DIR_GLYPH=/absolute/path/to/Glyph
```

Reconfigure the same preset with `-DNEKOMATA_TUI=OFF` to disable it.

### Presets and development checks

- `debug` — unoptimized developer build.
- `release` — optimized build of the library itself; live reload at `-O2` is not
  supported yet.
- `asan` — debug build with AddressSanitizer and UndefinedBehaviorSanitizer.
- `tidy` — debug build with clang-tidy enabled.
- `fuzz` — Linux/Clang build of the fuzz targets.

Static analysis builds tests and examples but analyzes only the library, enabled
platforms and development utilities. CI pins clang-tidy 18 and treats enabled
diagnostics as errors:

```sh
CC=clang-18 CXX=clang++-18 bash scripts/configure.sh tidy \
  -DNEKOMATA_CLANG_TIDY_EXECUTABLE=clang-tidy-18
bash scripts/build.sh tidy
```

Formatting is enforced in CI with the pinned clang-format 22:

```sh
bash scripts/format.sh --check  # or --fix
```

Linux DWARF metadata support needs a C compiler for libdwarf 2.3.2. It is
enabled by default for repository development and fetches the pinned source on
first configuration. Either disable it with
`-DNEKOMATA_ENABLE_DWARF_INSPECTION=OFF` or provide an existing source tree:

```sh
bash scripts/configure.sh debug \
  -DFETCHCONTENT_SOURCE_DIR_LIBDWARF=/absolute/path/to/libdwarf-code-2.3.2
```

Native CMake presets remain available directly to environments that already
provide CMake ≥ 3.21 and Ninja.

Platform notes:

- **Linux** — the primary target for object-file reload.
- **macOS** — the platform-neutral kernel builds; the TUI also builds when
  enabled, but there is no runtime backend.
- **Windows** — the kernel and TUI build under MSVC; there is no PE/PDB runtime
  backend yet.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for conventions, the testing doctrine,
and the suite map; [AGENTS.md](AGENTS.md) carries the same rules for AI coding
agents. [docs/reload-model.md](docs/reload-model.md) records the intended runtime
API, transaction and TUI responsibility boundaries. The managed group,
publication, and build-adapter contracts are described in
[the managed reload design](docs/managed-reload-design.md),
[CMake integration](docs/cmake-integration-design.md),
[GNU Make integration](docs/make-integration-design.md),
[GN integration](docs/gn-integration-design.md), and
[Meson integration](docs/meson-integration-design.md). These adapter documents
are designs, not claims that the integrations already ship. The planned work —
including what is deliberately out of scope — is in
[docs/roadmap.md](docs/roadmap.md).

The [browser WASM design](docs/wasm-reload-design.md) documents the implemented
private candidate lifecycle, its failure boundaries and CI coverage, and the
remaining work toward remote generation delivery.

## License

Nekomata is licensed under the [MIT License](LICENSE).

## Credits & prior art

- [Live++](https://liveplusplus.tech/) — a commercial hot-reload tool for C/C++,
  with an implementation blog series worth reading:
  [Introduction](https://liveplusplus.tech/blog/posts/2026-01-26-introduction.html),
  [Phase 0](https://liveplusplus.tech/blog/posts/2026-02-09-phase_0_motivation_goals.html),
  [Phase 1](https://liveplusplus.tech/blog/posts/2026-02-23-phase_1_build_information.html).
- [RuntimeCompiledCPlusPlus](https://github.com/RuntimeCompiledCPlusPlus/RuntimeCompiledCPlusPlus) —
  pioneered runtime recompilation; source of the dependency-graph idea.
- [crosire/blink](https://github.com/crosire/blink),
  [fungos/cr](https://github.com/fungos/cr),
  [ddovod/jet-live](https://github.com/ddovod/jet-live) — the surveyed open-source
  projects exploring native hot reload.
- [Microsoft Detours](https://github.com/microsoft/Detours) — the classic
  reference for function interception and trampolines.
- [LLVM ORC](https://llvm.org/docs/ORCv2.html) — kindred machinery for runtime
  relocation and memory management.
