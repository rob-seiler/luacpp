# C++20 module wrapper

LuaEmbed ships a thin C++20 module that re-exports the public headers as a named module called `luaembed`. Consumers can then write:

```cpp
import luaembed;

int main() {
    Lua::State lua;
    lua.loadAndExecuteScript("x = 1 + 2");
    return 0;
}
```

instead of pulling in `<luaembed/State.hpp>`, `<luaembed/Metatable.hpp>` and friends individually. For large downstream codebases the module surface gives the usual C++20 module compile-time benefits without forcing LuaEmbed to restructure its internals — the static library and its headers remain authoritative; the `.cppm` is just a wrapper.

## Building

The module is **opt-in**. The default build still produces only the static library against C++17:

```bash
cmake -DLUAEMBED_BUILD_MODULE=ON ..
cmake --build . --target luaembed_module
```

Requirements:

- CMake **3.28** or newer (for `FILE_SET CXX_MODULES`).
- A compiler with C++20 module support: Clang 16+, GCC 14+, MSVC 17.5+.

The base library still builds with CMake 3.10 and C++17 — turning on `LUAEMBED_BUILD_MODULE` raises the bar only for the module target itself.

## Consuming the module

In CMake:

```cmake
add_executable(myapp main.cpp)
target_link_libraries(myapp PRIVATE luaembed::module)
```

`luaembed::module` is an alias for the module target and transitively links the underlying static library, so a single `target_link_libraries` line wires up both the module surface and the runtime.

The module target is not installed: `LUAEMBED_INSTALL` exports only the static library and its headers. Consume the module from a build tree (`add_subdirectory` / `FetchContent`); an installed package is used through the headers.

## What is exported

Everything in the `Lua::` namespace that consumers would normally reach through the public headers — `State`, `Table`, `Registry`, `Generic`, `Metatable<T>`, `Bind`, `Stack<T>`, `Version`, `Debug`, `TypeMismatchException`, the event-mask constants, `Type`, `toString(Type)`, the `Basics` helper, the stack guards, `ErrorPolicy`, `operator<<` for `LuaMessage`, and `detail::registerDefaultMetatable` for a custom `Metatable<T>` specialization.

## Validation

When `LUAEMBED_BUILD_MODULE=ON` is set and the GoogleTest submodule is available, CMake also builds and registers `Module.ConsumerSmokeTest` — a tiny executable that reaches the library exclusively through `import luaembed;` (no header includes) and exercises variable round-trip, native-function registration, string passing and the version constant. CTest runs it automatically alongside the gtest suite. CI runs the same configuration on MSVC + windows-latest as a dedicated `build_module` job so the module surface is validated end-to-end on every push.

## When not to use the module

If your codebase is still mostly header-based, the include path stays the better fit — the module adds a build-system dependency (CMake 3.28+, module-capable compiler) without changing the API. The module is meant for projects that already invest in modules for their own code.
