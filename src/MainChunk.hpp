#ifndef LUAEMBED_SRC_MAINCHUNK_HPP
#define LUAEMBED_SRC_MAINCHUNK_HPP

#include <lua/lua.hpp>

#include <cstring>

namespace Lua {
namespace detail {

/// Whether the value at @p index is a Lua function whose first upvalue is
/// _ENV. Without debug info (string.dump(f, true), luac -s) upvalues have no
/// names; a main chunk still has exactly one, _ENV.
inline bool hasEnvironmentUpvalue(lua_State* L, int index) {
	if (lua_type(L, index) != LUA_TFUNCTION || lua_iscfunction(L, index)) return false;
	index = lua_absindex(L, index);
	const char* name = lua_getupvalue(L, index, 1);
	if (name == nullptr) return false;
	lua_pop(L, 1);
	if (std::strcmp(name, "_ENV") == 0) return true;
	if (std::strcmp(name, "(no name)") != 0) return false;
	lua_Debug ar;
	lua_pushvalue(L, index);
	lua_getinfo(L, ">S", &ar); // pops the function
	return std::strcmp(ar.what, "main") == 0;
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_SRC_MAINCHUNK_HPP
