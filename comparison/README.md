# luacpp vs sol2 vs LuaBridge3 vs LuaBridge

LuaBridge3's binding benchmarks (`Benchmarks/` in
[kunitoki/LuaBridge3](https://github.com/kunitoki/LuaBridge3), MIT, inspired by
ThePhD's [lua-bindings-shootout](https://github.com/ThePhD/lua-bindings-shootout)),
built unmodified, plus [`benchmark_luacpp.cpp`](benchmark_luacpp.cpp): the same
scenarios, types and scripts written with luacpp.

| Library | Version | Builds |
|---|---|---|
| luacpp | this branch | one (no safety switches) |
| sol2 | v3.5.0 | `default`, `safe` (`SOL_ALL_SAFETIES_ON`) |
| LuaBridge3 | 3.0-rc16 | `default` (stack checks on), `strict` (`LUABRIDGE_STRICT_STACK_CONVERSIONS`) |
| LuaBridge | master `ade2853` | one |

All link the same Lua: luacpp's `luacpp_lua`, Lua 5.4.9 compiled as C++.
sol2 gets `SOL_EXCEPTIONS_SAFE_PROPAGATION` (C++ exceptions cross that Lua).
LuaBridge3's four `converter_*` scenarios have no counterpart in the others.

## Run

```sh
cmake -S comparison -B build-gcc -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++
cmake --build build-gcc
comparison/run.sh build-gcc 3          # pinned to core 3, JSON in build-gcc/results
python3 comparison/table.py build-gcc/results [--relative]
```
