# Incomplete toolchains

GCC 8 and QNX 7.1 do not have a complete C++17 standard library. They are
supported through two customization points that adapt LuaEmbed from the
consumer's CMake without patching it; CI builds and tests GCC 8 this way on
every change:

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

[`ci/file-hook/`](../ci/file-hook/) does exactly this in CI, with GCC 8 and
without `stdc++fs`. On Windows, ghc includes `<windows.h>`; define
`NOMINMAX` as well.
