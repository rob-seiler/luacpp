# LuaEmbed vs sol2 vs LuaBridge3 vs LuaBridge

LuaBridge3's binding benchmarks (`Benchmarks/` in
[kunitoki/LuaBridge3](https://github.com/kunitoki/LuaBridge3), MIT, inspired by
ThePhD's [lua-bindings-shootout](https://github.com/ThePhD/lua-bindings-shootout)),
plus [`benchmark_luaembed.cpp`](benchmark_luaembed.cpp): the same scenarios, types
and scripts written with LuaEmbed.

| Library | Version | Builds |
|---|---|---|
| LuaEmbed | this branch | one (no safety switches) |
| sol2 | v3.5.0 | `default`, `safe` (`SOL_ALL_SAFETIES_ON`) |
| LuaBridge3 | 3.0-rc16 | `default` (stack checks on), `strict` (`LUABRIDGE_STRICT_STACK_CONVERSIONS`) |
| LuaBridge | master `ade2853` | one |

All link the same Lua: LuaEmbed's `luaembed_lua`, Lua 5.4.9 compiled as C++.
sol2 gets `SOL_EXCEPTIONS_SAFE_PROPAGATION` (C++ exceptions cross that Lua).
LuaBridge3's four `converter_*` scenarios have no counterpart in the others.

One change to the suite: in `userdata_variable_access*` LuaBridge3's file only
reads the member (`return b.var`), because `addProperty` binds a data member
read-only; sol2, LuaBridge and LuaEmbed read, write and read again. The build
uses a copy of that file that binds `var`..`var49` with `addPropertyReadWrite`
and runs the same scripts as the others (see [CMakeLists.txt](CMakeLists.txt)).

LuaEmbed uses what a user would write: `variables.read` / `write` for globals,
`FieldProxy` paths (`lua.variables["a"]["b"]["c"]`, `ref["key"]`) for tables,
`binding.*` for classes, `registerMethod` for callables with state, and
`binding.staticFunction` aliased to a global for free functions.

## Run

```sh
cmake -S comparison -B build-gcc -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++
cmake --build build-gcc
comparison/run.sh build-gcc 3          # pinned to core 3, JSON in build-gcc/results
python3 comparison/table.py build-gcc/results [--relative]
```

`-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON` builds everything with LTO, Lua
included, so every library gets the same Lua and the same cross-module
inlining (LuaEmbed's own `LUAEMBED_ENABLE_LTO` keeps `lvm.c` out; not used here).
