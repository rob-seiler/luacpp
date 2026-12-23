// Fast paths through Lua internals, for luaembed's hot paths (#90), and a
// memory error raise.
// Defined in luaembed_fastpath.cpp, compiled into luaembed_lua with the Lua
// sources unchanged. Not installed: only luaembed's own sources use it.
//
// Include after lua.h (inside Lua) or <lua/lua.hpp> (luaembed): LUA_API gives
// the C linkage and, for lua.dll, the dllexport / dllimport.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// luaL_testudata against the metatable stored in the registry under the
/// light-userdata key @p key (lua_rawgetp). Returns the userdata block when
/// the value at @p idx is a full userdata with exactly that metatable, else
/// NULL. Sets *@p decided to 0 when it cannot tell (no table under @p key
/// yet, or a pseudo-index): the caller then takes the API path. Stack
/// unchanged.
LUA_API void* luaembed_testudata(lua_State* L, int idx, const void* key, int* decided);

/// The block of the full userdata at @p idx in *@p udata, and the block of
/// the full userdata registered for its metatable in the map stored in the
/// registry under @p mapKey ({ [metatable] = userdata }), as the result.
/// NULL (and *@p udata unchanged) when the value is no full userdata, has no
/// metatable or no entry, or @p idx is a pseudo-index. Stack unchanged.
LUA_API void* luaembed_classdata(lua_State* L, int idx, const void* mapKey, void** udata);

/// Pushes the global @p name, read raw (no __index on _G), and returns its
/// type: lua_rawget on the globals table without the four API calls. Needs
/// one free stack slot. Raises a memory error like lua_pushstring.
LUA_API int luaembed_rawgetglobal(lua_State* L, const char* name);

/// Pushes field @p name, read raw, of the table the registry holds under
/// @p ref (a luaL_ref reference) and returns its type: the field lookup of a
/// LuaRef in one call. Returns LUA_TNONE, nothing pushed, when the registry
/// holds no table under @p ref. Needs one free stack slot. Raises a memory
/// error like lua_pushstring.
LUA_API int luaembed_rawgetreffield(lua_State* L, int ref, const char* name);

/// Replaces the table on top of the stack by its field @p name, read raw, and
/// returns the field's type: one step of a path, without a push. The value on
/// top must be a table. Raises a memory error like lua_pushstring.
LUA_API int luaembed_rawfield(lua_State* L, const char* name);

/// luaembed_rawfield for the integer key @p n.
LUA_API int luaembed_rawindex(lua_State* L, lua_Integer n);

/// Raises the value on top as lua_error does, or with @p memoryError a
/// memory error (status LUA_ERRMEM, Lua's own "not enough memory" message),
/// which lua_error cannot raise. Does not return.
LUA_API int luaembed_raise(lua_State* L, int memoryError);

#ifdef __cplusplus
}
#endif
