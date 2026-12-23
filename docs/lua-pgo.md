# Profile-guided optimization of Lua

With profile-guided optimization (PGO) the compiler lays out Lua's code by
what a real run did: hot branches stay on the straight path and cold code
moves out of the way. GCC and Clang only.

No profile ships with luaembed. A profile belongs to one compiler version and
to these sources, and it is only as good as the workload that made it.

## What it gains

`bench/script`, Lua 5.5 on a Ryzen 7 5700U, profile from the benchmark itself:

| Workload | GCC 8.4 | GCC 15 | Clang 21 |
|---|---|---|---|
| recursive calls (`fib`) | −13 % | −9 % | ±0 |
| arithmetic loop | −23 % | −26 % | −6 % |
| array write + read | −16 % | −5 % | −6 % |
| small tables (allocation, GC) | −21 % | −16 % | −18 % |
| `tostring` + `table.concat` | −12 % | −7 % | −7 % |
| closures (allocation, GC) | −18 % | −10 % | −16 % |
| metatable methods | −13 % | ±0 | ±0 |

A profile from an unrelated workload (luaembed's test suite) still gave 5-15 %
on allocation, tables and strings, and nothing on the arithmetic loop.
Train with what your scripts really do.

## How

Three steps in one build directory:

```sh
# 1. Instrumented build: every program linking Lua records a profile.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLUAEMBED_LUA_PGO=GENERATE
cmake --build build

# 2. Run a representative workload with the instrumented program.
./build/your_host scripts/typical_load.lua

# 3. Reconfigure the same directory with USE and rebuild.
cmake -S . -B build -DLUAEMBED_LUA_PGO=USE
cmake --build build
```

- The profile goes to `LUAEMBED_LUA_PGO_DIR` (default `<build>/lua-pgo`). Several
  runs add up.
- Only Lua is built with the profile. LuaEmbed and your own code are not.
- With Clang, the `USE` configure merges the `.profraw` files into
  `lua.profdata` with `llvm-profdata`, which it looks for next to the compiler.
  If it is elsewhere, set `LUAEMBED_LLVM_PROFDATA`.
- Do not ship the `GENERATE` build: it is slower and writes files.
- After a change to Lua, to the compiler or to the workload, make a new
  profile. An outdated one still builds, but helps less.

## Cross-compiling (QNX and others)

The instrumented program runs on the target, but writes its profile to
the host path it was built with. Redirect it there and copy it back:

GCC: `GCOV_PREFIX` puts a directory in front of that path, and
`GCOV_PREFIX_STRIP` drops leading parts of it. Strip as many parts as
`LUAEMBED_LUA_PGO_DIR` has (`/home/me/build/lua-pgo` has 4):

```sh
# on the target
GCOV_PREFIX=/tmp/lua-pgo GCOV_PREFIX_STRIP=4 ./your_host scripts/typical_load.lua
```

Then copy everything below `/tmp/lua-pgo` into `LUAEMBED_LUA_PGO_DIR` on the
host, keeping subdirectories. GCC 8 writes a directory tree; newer versions
write flat file names.

Clang: `LLVM_PROFILE_FILE` sets the file name, e.g.
`LLVM_PROFILE_FILE=/tmp/lua-%p.profraw`. Copy the `.profraw` files into
`LUAEMBED_LUA_PGO_DIR`.

Then reconfigure with `USE` as in step 3.
