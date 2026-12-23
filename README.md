[![Build and Test](https://github.com/rob-seiler/luaembed/actions/workflows/buildntest.yml/badge.svg)](https://github.com/rob-seiler/luaembed/actions/workflows/buildntest.yml)
[![CodeQL](https://github.com/rob-seiler/luaembed/actions/workflows/codeql.yml/badge.svg)](https://github.com/rob-seiler/luaembed/actions/workflows/codeql.yml)

# LuaEmbed

A simple C++17 wrapper for Lua 5.5 and 5.4. Formerly named luacpp.

## Why another library?

Well the answer is simple. I just wanted to. For me the best way to learn something is to do it on my own. I had to implement Lua for work and got the permission to publish my wrapper on github :)

## Building

### Prerequisites

- A C++17 compiler with a complete C++17 standard library: GCC 9 or later, Clang, MSVC. Older toolchains are not supported; see [Incomplete toolchains](#incomplete-toolchains).
- CMake 3.10 or later
- The `googletest` submodule (optional — only needed if you want to build the unit tests)

### Steps

```bash
git clone https://github.com/rob-seiler/luaembed.git
cd luaembed
git submodule update --init --recursive   # optional, for unit tests
mkdir build && cd build
cmake ..
cmake --build . --target luaembed
cmake --build . --target luaembed_test      # optional
```

### Incomplete toolchains

Toolchains whose standard library is not complete C++17 (GCC 8, QNX 7.1)
are not supported; CI builds GCC 8 as best effort only. Two customization
points let a consumer adapt LuaEmbed from its own CMake without patching it:

- **`LUAEMBED_HAS_STABLE_TYPENAME=0`** selects the `typeid`-based metatable
  names (chosen automatically on GCC 8, whose `__PRETTY_FUNCTION__` is not
  constexpr). The names are then compiler-specific.
- **`LUAEMBED_FILE_HEADER` / `LUAEMBED_FILE_TYPE`** replace the type behind
  `Lua::File` (default `std::filesystem::path`). The type must be
  constructible from `const char*`, support `/` with a `const char*`,
  provide `string()` and `u8string()`, and open a `std::ifstream`.

GCC 8 gives a template instantiation on a member pointer of a class in an
anonymous namespace (`property<T, &T::x>`) external linkage: two translation
units binding same-named anonymous-namespace classes this way get one of the
two instantiations. Give such classes distinct names (or a named namespace).

On GCC 8, link `stdc++fs` yourself. Where `std::filesystem` has no
implementation at all (QNX 7.1), inject e.g.
[ghc::filesystem](https://github.com/gulrak/filesystem):

```cmake
add_subdirectory(luaembed)
target_compile_definitions(luaembed PUBLIC
    LUAEMBED_HAS_STABLE_TYPENAME=0
    "LUAEMBED_FILE_HEADER=<ghc/filesystem.hpp>"
    LUAEMBED_FILE_TYPE=ghc::filesystem::path)
target_link_libraries(luaembed PUBLIC ghc_filesystem)
```

[`ci/file-hook/`](ci/file-hook/) does exactly this in CI, with GCC 8 and
without `stdc++fs`. On Windows, ghc includes `<windows.h>`; define
`NOMINMAX` as well.

### Installing and `find_package`

`cmake --install build --prefix <dir>` installs the library, its headers and
the bundled Lua (headers in `include/lua`). Consumers then use:

```cmake
find_package(luaembed REQUIRED)
target_link_libraries(app PRIVATE luaembed::luaembed)
```

Bundled Lua is the target `luaembed::lua` (subproject and installed; the
underlying target is `luaembed_lua`), so it does not clash with a `lua` target
of your own project.

Linking `luaembed::luaembed` also compiles your C++ sources with MSVC's `/EHs`
(instead of the default `/EHsc`): Lua's API is `extern "C"` but throws C++
exceptions, and LuaEmbed's headers call it in your translation units. Without
CMake, add `/EHs` yourself.

As a subproject (`add_subdirectory` / FetchContent), set LuaEmbed's options as
normal variables before adding it, e.g. `set(LUAEMBED_LUA_VERSION 5.4)`.
`LUAEMBED_INSTALL` is then `OFF`: turn it `ON` if your project
`install(EXPORT)`s targets that link `luaembed::luaembed`.

### CMake options

| Option | Default | Effect |
|---|---|---|
| `BUILD_EXAMPLES` | `ON` top-level, else `OFF` | Build the small example programs under `examples/`. |
| `LUAEMBED_BUILD_TESTS` | `ON` top-level, else `OFF` | Build LuaEmbed's own tests (needs the googletest submodule). |
| `LUAEMBED_INSTALL` | `ON` top-level, else `OFF` | Generate `install()` rules and the package config for `find_package(luaembed)`. Needs `ON` in a parent project that `install(EXPORT)`s targets linking `luaembed::luaembed`. |
| `LUAEMBED_LUA_VERSION` | `5.5` | Lua version to build against: `5.5` or `5.4` (the bundled sources under `extern/lua/`). 5.5-only features such as [external strings](docs/external-strings.md) are left out on 5.4. |
| `LUAEMBED_ENABLE_CMODULE_LOADING` | `OFF` | Allow Lua scripts to load compiled C modules at runtime via `require()`. See [docs/c-modules.md](docs/c-modules.md) for the deployment implications. |
| `LUAEMBED_BUILD_MODULE` | `OFF` | Additionally build the C++20 named module `luaembed` (`import luaembed;`). Needs CMake >= 3.28 and a compiler with C++20 module support. |
| `LUAEMBED_BUILD_BENCHMARKS` | `OFF` | Build the microbenchmarks under `bench/` (measure in Release). |
| `LUAEMBED_WARNINGS_AS_ERRORS` | `OFF` | Treat compiler warnings in LuaEmbed's own targets as errors (CI builds with `ON`). |
| `LUAEMBED_SANITIZE` | `OFF` | Build everything with ASan + UBSan (GCC/Clang) or ASan (MSVC). |
| `LUAEMBED_COVERAGE` | `OFF` | Build with `--coverage` instrumentation (GCC/Clang). |
| `LUAEMBED_LUA_PGO` | empty | Profile-guided optimization of Lua (GCC/Clang): `GENERATE`, run your workload, then `USE`. 5-15 % on allocation, tables and strings, more on the interpreter loop when the workload matches. See [docs/lua-pgo.md](docs/lua-pgo.md). |
| `LUAEMBED_LUA_PGO_DIR` | `<build>/lua-pgo` | Where the profile is written and read. |
| `LUAEMBED_ENABLE_LTO` | `OFF` | Build Lua and LuaEmbed with link-time optimization: host calls and bound methods get 15-35 % faster. The Lua interpreter loop (`lvm.c`) is left out, LTO slowed it down. Fine for subproject builds (`add_subdirectory`, FetchContent); an installed LTO package links only with the same compiler version (MSVC) or LTO-aware tools (GCC/Clang). |

## Quickstart

```c++
#include <luaembed/State.hpp>

int main() {
    const char* src = "x = 10 + 2";
    Lua::State lua;

    lua.loadAndExecuteScript(src);
    auto x = lua.variables.read<int>("x"); // std::optional<int>
    return (x && *x == 12) ? 0 : 1;
}
```

To load from a file, pass a `Lua::File` (alias for `std::filesystem::path`) — Lua tracebacks then reference the actual file path:

```c++
lua.loadAndExecuteScript(Lua::File("scripts/main.lua"));
```

A fresh `Lua::State` opens no standard libraries — scripts get no library access by default (this alone is not a sandbox; see [docs/untrusted-scripts.md](docs/untrusted-scripts.md)). To enable `math`, `string`, etc. see [docs/lua-libraries.md](docs/lua-libraries.md).

## Documentation

- [Embedding C++ functions in Lua](docs/embedding-functions.md) — `registerNativeFunction`, upvalues, `registerMethod` for `std::function` callbacks and lambdas with capture, `Options` for option table arguments, Lua functions as `std::function` parameters (callbacks).
- [Reading and writing values](docs/values-and-tables.md) — `variables.read` / `variables.write`, homogeneous and generic table reads, paths into nested tables (`variables["config"]["window"]["width"].get<int>()`), `variables.withTableDo`, zero-copy `ArrayView` (and `AnyArrayView` for element types known at runtime) for large buffers.
- [Binding C++ classes to Lua](docs/class-binding.md) — `Metatable<T>` auto-detection of operators, `binding.constructor` / `binding.method` / `binding.property`, static fields, overloads (best match by C++ rules), enums, inheritance via `binding.base`, ownership semantics, cross-compiler-stable metatable names.
- [Error handling and tracebacks](docs/error-handling.md) — `LuaError`, logger/handler slots, `LuaMessage` parsing, opt-in stack tracebacks via `setTracebackEnabled` with per-frame access.
- [Limits, policies and untrusted scripts](docs/untrusted-scripts.md) — instruction budget, memory limit, cross-thread `interrupt()`, text-only loading, restricted base library, custom and pool allocator, and a checklist for running untrusted scripts.
- [Lua standard libraries](docs/lua-libraries.md) — Library bits, eager opening vs `require()`-based preloading, extending `package.path` / `package.cpath`.
- [Loading C modules at runtime](docs/c-modules.md) — `LUAEMBED_ENABLE_CMODULE_LOADING`, POSIX vs Windows deployment, LuaRocks-compatible C-API contract.
- [External strings and ownership transfer](docs/external-strings.md) — Lua 5.5's `lua_pushexternalstring` wrapper, zero-copy buffer sharing, transferring container lifetime to Lua's GC.
- [Profile-guided optimization of Lua](docs/lua-pgo.md) — `LUAEMBED_LUA_PGO`: instrumented build, training run, optimized build; cross-compiling targets such as QNX.
- [C++20 module wrapper](docs/cpp20-modules.md) — opt-in `import luaembed;` surface for consumers that already build with modules.

## Examples

Runnable end-to-end examples live in [`examples/`](examples/):

- [`examples/basics/`](examples/basics/) — minimal embedding setup.
- [`examples/gameoflife/`](examples/gameoflife/) — a small simulation driven by a Lua script, demonstrating class binding and script-driven application logic.
- [`examples/traceback/`](examples/traceback/) — a mini "script editor console" rendering error text, jump-to-line target, and the parsed Lua call stack from a failed script.

## Roadmap

### v0.4.0 — Class binding expansion

- ~~**Inheritance / base classes** for bound types.~~ ✅
- ~~**Smart pointer ownership** — `unique_ptr<T>` / `shared_ptr<T>` / `weak_ptr<T>`.~~ ✅
- ~~**`std::reference_wrapper<T>`** as an explicit non-owning reference from free functions and `variables.write` (caller guarantees the lifetime).~~ ✅
- ~~**Synchronized bindings** — opt-in per-class locking of bound methods/properties, plus a Lua `<close>` guard (`local g <close> = obj:locked()`) for multi-step atomic access.~~ ✅
- ~~**Read-only and computed properties.**~~ ✅
- ~~**Enum binding.**~~ ✅
- ~~**`std::optional`, multi-return, and tuple support** in `Stack<T>` / `pushResult`.~~ ✅
- ~~**Integer / double subtype distinction** in `Stack<T>` and `Generic` — checked, lossless number conversion.~~ ✅
- ~~**Execution limits and policies** — instruction budget, memory limit, cross-thread interrupt, text-only loading, restricted base library (#43).~~ ✅
- ~~**Custom Lua allocator support.**~~ ✅
- ~~**Zero-copy array view** — `ArrayView<const T>` / `ArrayView<T>` (read-only / writable, like `std::span`) over contiguous C++ buffers, invalidated with its C++ side (#44).~~ ✅
- ~~**Debug hook composition** — the user debug hook coexists with budget and interrupt.~~ ✅
- ~~**Bitwise operator auto-detection** in `Metatable<T>` — `__band`/`__bor`/`__bxor`/`__bnot`/`__shl`/`__shr`.~~ ✅

### v0.4.1

- ~~**Lua 5.4 support** — version selected via CMake; 5.5-only features (external strings) compile-time gated.~~ ✅

### v0.5.0 — Lua values from C++

- ~~**`LuaRef`** — persistent strong references to Lua tables / functions / userdata (#79).~~ ✅
- **Function overload resolution** by Lua argument types.

### v0.6.0 — Coroutines

- **Coroutine creation / resume / yield** from C++.
- **Yieldable native functions** via `lua_yieldk` continuations.
- **Multi-threaded host access** — per-`State` lock guard and/or posting work to the thread that owns the VM.

### Later / unscheduled

- **Reflection-based auto-binding** (C++26, P2996).
- **Sequence container binding** — `std::vector` / `std::array` as array-style tables.
- **`std::variant` and `std::any` conversion.**
- **`__close` support** for Lua 5.4+ to-be-closed variables.
- **Lua value pretty-printing and serialization.**
- **Hot-reload helpers.**
- **`luaL_Buffer` wrapper** for efficient string building from C++.
- **Custom `package.searcher` registration** — asset-pack / network module loaders.
- **Weak table helpers** — `__mode = "k"/"v"/"kv"` convenience.
- **Coroutine recycling** via `lua_closethread` (Lua 5.4+).

## License

See [LICENSE](LICENSE).
