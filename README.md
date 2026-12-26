[![Build and Test](https://github.com/rob-seiler/luaembed/actions/workflows/buildntest.yml/badge.svg)](https://github.com/rob-seiler/luaembed/actions/workflows/buildntest.yml)
[![CodeQL](https://github.com/rob-seiler/luaembed/actions/workflows/codeql.yml/badge.svg)](https://github.com/rob-seiler/luaembed/actions/workflows/codeql.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-blue.svg)](#prerequisites)

# LuaEmbed

Embed Lua 5.5 and 5.4 in C++17 applications — type-safe, RAII-based,
exception-safe, ready for untrusted scripts.

## Features

- **Lua bundled and compiled as C++.** Lua errors are C++ exceptions, so
  destructors run and no `longjmp` crosses C++ frames. Lua's API stays
  `extern "C"` for C modules.
- **Functions.** Plain functions, lambdas with capture and `std::function`
  as Lua functions; several C++ signatures under one Lua name, picked by
  C++'s overload rules; option tables with defaults; Lua functions as C++
  callbacks.
- **Classes.** Constructors, methods, properties (read-only, computed,
  getter/setter), static fields, enums, inheritance, `unique_ptr` /
  `shared_ptr` / `weak_ptr` ownership, opt-in locking. Operators are
  detected at compile time; metatable names are identical across MSVC, GCC
  and Clang.
- **Values.** Typed reads as `std::optional`, tuples and multiple returns,
  lossless integer/float handling, persistent references (`LuaRef`), paths
  into nested tables (`variables["config"]["window"]["width"]`), zero-copy
  views over C++ buffers (`ArrayView`), Lua 5.5 external strings.
- **Untrusted scripts.** No standard library by default; instruction budget,
  memory limit, `interrupt()` from another thread, text-only loading, a
  restricted base library, custom and pool allocators.
- **Errors.** One error type with status, message, script position and an
  opt-in traceback; logger and handler slots.
- **Build.** CMake package and FetchContent, optional C++20 module
  (`import luaembed;`), LTO and profile-guided optimization of Lua. CI builds
  GCC (GCC 8 included), Clang and MSVC with Lua 5.4 and 5.5, under ASan +
  UBSan, CodeQL and clang-tidy.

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

Binding a class and a lambda:

```c++
#include <luaembed/Bind.hpp>
#include <cmath>

struct Vec {
    double x, y;
    Vec(double ax, double ay) : x(ax), y(ay) {}
    double length() const { return std::sqrt(x * x + y * y); }
};

// What scripts see of Vec; operators are found automatically.
template <>
struct Lua::Describe<Vec> {
    static constexpr const char* name = "Vec";
    static void members(Lua::Metatable<Vec>& mt) {
        mt.constructor<double, double>();
        mt.method<&Vec::length>("length");
        mt.property<&Vec::x>("x");
    }
};

int main() {
    Lua::State lua;
    lua.binding.add<Vec>();

    lua.registerMethod("twice", [](Lua::State& s) -> int {
        return s.setReturnValue(2.0 * s.getArgument<double>(1));
    });

    lua.loadAndExecuteScript(R"(
        local v = Vec(3, 4)
        result = twice(v:length()) + v.x   -- 13
    )");
    return lua.variables["result"].get<double>() == 13.0 ? 0 : 1;
}
```

To load from a file, pass a `Lua::File` (alias for `std::filesystem::path`) — Lua tracebacks then reference the actual file path:

```c++
lua.loadAndExecuteScript(Lua::File("scripts/main.lua"));
```

A fresh `Lua::State` opens no standard libraries — scripts get no library access by default (this alone is not a sandbox; see [docs/untrusted-scripts.md](docs/untrusted-scripts.md)). To enable `math`, `string`, etc. see [docs/lua-libraries.md](docs/lua-libraries.md).

## How it compares

[sol2](https://github.com/ThePhD/sol2) and
[LuaBridge3](https://github.com/kunitoki/LuaBridge3) are the established C++
bindings for Lua. LuaEmbed makes different trade-offs:

- **It ships its Lua.** sol2 and LuaBridge3 are header-only and work with the
  Lua you bring, including Lua 5.1-5.3 and LuaJIT. LuaEmbed is a static
  library around a bundled Lua 5.5 or 5.4, compiled as C++. That rules out
  LuaJIT and a system Lua, and in return makes errors exceptions everywhere:
  no configuration decides whether a script error unwinds your C++ code.
- **It is built for embedding.** Execution limits, interrupts, restricted
  loading and allocators are part of the API rather than left to raw hooks.
- **It keeps the C++ side explicit.** Bindings are registered with templates
  on member pointers; there is no usertype DSL. Lua's stack stays hidden
  behind typed reads, writes and references.

<!-- Benchmark results against sol2 and LuaBridge3 go here. -->

## Building

### Prerequisites

- A C++17 compiler: GCC 9 or later, Clang, MSVC. GCC 8 and QNX 7.1 need two settings, see [Incomplete toolchains](docs/toolchains.md).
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

### Using it from CMake

With FetchContent (CMake 3.16 or later in your project):

```cmake
include(FetchContent)
FetchContent_Declare(luaembed
    GIT_REPOSITORY https://github.com/rob-seiler/luaembed.git
    GIT_TAG        master        # or a release tag
    GIT_SUBMODULES "")           # googletest is only needed for LuaEmbed's own tests
FetchContent_MakeAvailable(luaembed)
target_link_libraries(app PRIVATE luaembed::luaembed)
```

`add_subdirectory` works the same way. As a subproject, set LuaEmbed's
options as normal variables before adding it, e.g.
`set(LUAEMBED_LUA_VERSION 5.4)`. `LUAEMBED_INSTALL` is then `OFF`: turn it
`ON` if your project `install(EXPORT)`s targets that link
`luaembed::luaembed`.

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

### Checking the version

`<luaembed/Version.hpp>` has LuaEmbed's version as macros
(`LUAEMBED_VERSION_MAJOR`, `_MINOR`, `_PATCH`) and as `Lua::LuaEmbedVersion`;
`Lua::Version::getLuaVersion()` returns the version of the bundled Lua:

```c++
#include <luaembed/Version.hpp>

static_assert(Lua::LuaEmbedVersion.getMajor() == LUAEMBED_VERSION_MAJOR);
std::string lua_version = Lua::Version::getLuaVersion().asString().data(); // "5.5.1"
```

### CMake options

| Option | Default | Effect |
|---|---|---|
| `LUAEMBED_BUILD_EXAMPLES` | `ON` top-level, else `OFF` | Build the small example programs under `examples/`. |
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

## Documentation

- [Embedding C++ functions in Lua](docs/embedding-functions.md) — `registerNativeFunction`, upvalues, `registerMethod` for `std::function` callbacks and lambdas with capture, `Options` for option table arguments, Lua functions as `std::function` parameters (callbacks).
- [Reading and writing values](docs/values-and-tables.md) — `variables.read` / `variables.write`, homogeneous and generic table reads, paths into nested tables (`variables["config"]["window"]["width"].get<int>()`), `LuaRef`, preloaded scripts, `variables.withTableDo`, zero-copy `ArrayView` (and `AnyArrayView` for element types known at runtime) for large buffers.
- [Binding C++ classes to Lua](docs/class-binding.md) — `Lua::Describe<T>` and `binding.add<T>()`, auto-detected operators, constructors, methods, properties, static fields, overloads (best match by C++ rules), enums, inheritance, ownership semantics, cross-compiler-stable metatable names.
- [Error handling and tracebacks](docs/error-handling.md) — `LuaError`, logger/handler slots, `LuaMessage` parsing, warnings, debug hooks, opt-in stack tracebacks via `setTracebackEnabled` with per-frame access.
- [Limits, policies and untrusted scripts](docs/untrusted-scripts.md) — instruction budget, memory limit, cross-thread `interrupt()`, text-only loading, restricted base library, custom and pool allocator, and a checklist for running untrusted scripts.
- [Lua standard libraries](docs/lua-libraries.md) — Library bits, eager opening vs `require()`-based preloading, extending `package.path` / `package.cpath`.
- [Loading C modules at runtime](docs/c-modules.md) — `LUAEMBED_ENABLE_CMODULE_LOADING`, POSIX vs Windows deployment, LuaRocks-compatible C-API contract.
- [External strings and ownership transfer](docs/external-strings.md) — Lua 5.5's `lua_pushexternalstring` wrapper, zero-copy buffer sharing, transferring container lifetime to Lua's GC.
- [Profile-guided optimization of Lua](docs/lua-pgo.md) — `LUAEMBED_LUA_PGO`: instrumented build, training run, optimized build; cross-compiling targets such as QNX.
- [C++20 module wrapper](docs/cpp20-modules.md) — opt-in `import luaembed;` surface for consumers that already build with modules.
- [Incomplete toolchains](docs/toolchains.md) — GCC 8 and QNX 7.1: metatable names without constexpr type names, injecting a `std::filesystem` replacement.

## Examples

Runnable end-to-end examples live in [`examples/`](examples/):

- [`examples/basics/`](examples/basics/) — run a script, exchange values, call functions in both directions, handle an error.
- [`examples/classes/`](examples/classes/) — a small game world in C++ with its rules in Lua: operators, inheritance, an enum, overloads, shared objects and event handlers.
- [`examples/evaluation/`](examples/evaluation/) — a script checks measurement curves: buffers without copying, isolated runs, several return values, an instruction budget.
- [`examples/traceback/`](examples/traceback/) — a mini "script editor console" rendering error text, jump-to-line target, and the parsed Lua call stack from a failed script.
- [`examples/untrusted/`](examples/untrusted/) — restricted state, instruction budget, memory limit and `interrupt()` against scripts that misbehave.

## Roadmap

### v0.6.0 — Coroutines

- **Coroutine creation / resume / yield** from C++.
- **Memory limit with coroutines** — a refused allocation on the main thread should reach the coroutine that caused it.
- **Yieldable native functions** via `lua_yieldk` continuations.
- **Multi-threaded host access** — per-`State` lock guard and/or posting work to the thread that owns the VM.

### Later / unscheduled

- **Reflection-based auto-binding** (C++26, P2996).
- **Sequence container binding** — `std::vector` / `std::array` as array-style tables.
- **`std::variant` and `std::any` conversion.**
- **`__close` for bound classes** — Lua 5.4+ to-be-closed variables of C++ types.
- **Lua value pretty-printing and serialization.**
- **Hot-reload helpers.**
- **`luaL_Buffer` wrapper** for efficient string building from C++.
- **Custom `package.searcher` registration** — asset-pack / network module loaders.
- **Weak table helpers** — `__mode = "k"/"v"/"kv"` convenience.
- **Coroutine recycling** via `lua_closethread` (Lua 5.4+).

## License

MIT, see [LICENSE](LICENSE). The bundled Lua is MIT as well
([Lua license](https://www.lua.org/license.html)).
