#ifndef LUAEMBED_SRC_LUA_COMPAT_HPP
#define LUAEMBED_SRC_LUA_COMPAT_HPP

// Private to src/: the Lua C API calls that differ between Lua 5.4 and 5.5.
// Everything else luaembed uses is the same in both.

#include <detail/Config.hpp>
#include <lua/lua.hpp>

static_assert(LUAEMBED_LUA_VERSION_NUM == LUA_VERSION_NUM,
              "luaembed: LUAEMBED_LUA_VERSION_NUM does not match the Lua headers "
              "(set LUAEMBED_LUA_VERSION in CMake, not the define)");

namespace Lua {
namespace detail {

/// luaL_openselectedlibs: requires the libraries in @p load and adds those in
/// @p preload (and not in @p load) to package.preload. Bit i is the i-th
/// library of Lua 5.5's linit.c, as State::Library.
inline void openSelectedLibs(lua_State* L, int load, int preload) {
#if LUA_VERSION_NUM >= 505
	luaL_openselectedlibs(L, load, preload);
#else
	// Lua 5.5's luaL_openselectedlibs (linit.c), on the 5.4 API.
	static const luaL_Reg libs[] = {
		{LUA_GNAME, luaopen_base},
		{LUA_LOADLIBNAME, luaopen_package},
		{LUA_COLIBNAME, luaopen_coroutine},
		{LUA_DBLIBNAME, luaopen_debug},
		{LUA_IOLIBNAME, luaopen_io},
		{LUA_MATHLIBNAME, luaopen_math},
		{LUA_OSLIBNAME, luaopen_os},
		{LUA_STRLIBNAME, luaopen_string},
		{LUA_TABLIBNAME, luaopen_table},
		{LUA_UTF8LIBNAME, luaopen_utf8},
	};
	luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_PRELOAD_TABLE);
	int mask = 1;
	for (const luaL_Reg& lib : libs) {
		if (load & mask) {
			luaL_requiref(L, lib.name, lib.func, 1);
			lua_pop(L, 1);
		} else if (preload & mask) {
			lua_pushcfunction(L, lib.func);
			lua_setfield(L, -2, lib.name);
		}
		mask <<= 1;
	}
	lua_pop(L, 1); // the preload table
#endif
}

/// lua_newstate with a custom allocator (5.5 also takes a hash seed).
inline lua_State* newState(lua_Alloc alloc, void* ud) {
#if LUA_VERSION_NUM >= 505
	return lua_newstate(alloc, ud, luaL_makeseed(nullptr));
#else
	return lua_newstate(alloc, ud);
#endif
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_SRC_LUA_COMPAT_HPP
