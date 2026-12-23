# Loading C modules at runtime

LuaEmbed can host Lua scripts that pull in compiled C modules (the kind LuaRocks installs) via `require()`. This is off by default because it changes the deployment model — instead of a single statically linked binary you now have a Lua runtime that other modules can link against.

## Enabling the feature

Build with the CMake option `LUAEMBED_ENABLE_CMODULE_LOADING=ON`:

```bash
cmake -DLUAEMBED_ENABLE_CMODULE_LOADING=ON ..
```

**What changes when this is on:**

- **POSIX:** Lua stays statically linked. `dlopen`'d modules resolve `lua_*` against the host executable's exported symbols at load time. On Linux and other ELF platforms the Lua target (`luaembed::lua`, linked through `luaembed::luaembed`) carries the link option `--export-dynamic` as a usage requirement, so every executable linking it exports its symbols — in the build tree (`add_subdirectory` / FetchContent) and from the installed package alike; no `ENABLE_EXPORTS` needed. macOS exports an executable's symbols by default; modules there link with `-undefined dynamic_lookup`. Only the Lua objects the host actually links are exported: a module that calls a `lua_*`/`luaL_*` function the host never pulls in from the static library fails to load. In practice the API (`lapi`, `lauxlib`) comes in as a whole as soon as LuaEmbed is used.
- **Windows:** Lua is built as a SHARED library (`lua.dll`). The host EXE and every C module link against the import library; the DLL must be deployed alongside the application. Windows has no process-wide symbol table equivalent to POSIX's `dlopen`, so a single shared Lua image is the only clean way to share state across host and modules.

### Deploying `lua.dll` on Windows

LuaEmbed puts `lua.dll` into `${CMAKE_BINARY_DIR}/bin` (per configuration with Visual Studio: `bin/Release`, ...). As a subproject that is the *parent's* build directory, not the directory of your executable, and Windows looks for the DLL next to the executable. Copy it there after the build (CMake >= 3.21):

```cmake
add_custom_command(TARGET app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:app> $<TARGET_FILE_DIR:app>
    COMMAND_EXPAND_LISTS)
```

This works for an installed LuaEmbed as well (`lua.dll` sits in `<prefix>/bin`). With older CMake, copy `$<TARGET_FILE:luaembed::lua>` instead. For installation, `install(FILES $<TARGET_RUNTIME_DLLS:app> ...)` or `install(RUNTIME_DEPENDENCY_SET ...)` put it next to the installed executable.

## Loading a module from a script

Once enabled, the workflow is just Lua's normal `require()`. You need at least `LibBase` and `LibPackage` open, plus a search path pointing at wherever the module's shared library lives:

```c++
Lua::State lua(Lua::State::LibBase | Lua::State::LibPackage);

#ifdef _WIN32
lua.addModuleSearchPath("./plugins/?.dll", /*forNativeModule=*/true);
#else
lua.addModuleSearchPath("./plugins/?.so", /*forNativeModule=*/true);
#endif

lua.loadAndExecuteScript(R"(
    local uuid = require("uuid")
    id = uuid.v4()
)");
```

The native module itself is a regular Lua C extension: it exports `luaopen_<modulename>` and is linked against the same Lua headers as LuaEmbed uses. See [`plugins/uuid/`](../plugins/uuid/) for a bundled example that doubles as the `require()`-based smoke test in the test suite.

## C API and `extern "C"` compatibility

LuaEmbed builds Lua with its public API declared `extern "C"` so that C-language modules — LuaRocks packages, hand-written extensions, anything compiled with a C compiler — can link against the resulting library without name-mangling mismatches. A small C-only smoke test (`luaembed_c_linkage_check`) lives in the test suite as a regression guard for this contract.

## When *not* to enable this

If your application embeds Lua only to run scripts you control, leave this off. The static single-binary deployment is simpler: no shared library to ship, no search path to manage, no symbol-resolution edge cases. Enable C-module loading only when scripts need to pull in third-party native code at runtime.
