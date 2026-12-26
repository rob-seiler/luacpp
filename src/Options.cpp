#include <Options.hpp>
#include <detail/UserDataRef.hpp>
#include <lua/lua.hpp>

#include <cstdlib>

namespace Lua {

Options::Options(lua_State* L, int index) : m_state(L), m_index(0) {
	const int type = lua_type(L, index);
	if (type == LUA_TTABLE) {
		m_index = lua_absindex(L, index);
	} else if (type != LUA_TNIL && type != LUA_TNONE) {
		if (index > 0) detail::raiseArgumentType(L, index, "table");
		luaL_error(L, "option table expected, got %s", luaL_typename(L, index));
	}
}

bool Options::pushField(const char* name) const {
	luaL_checkstack(m_state, 2, "too many values to read an option");
	if (m_index == 0) {
		lua_pushnil(m_state);
		return false;
	}
	lua_pushstring(m_state, name);
	return lua_rawget(m_state, m_index) != LUA_TNIL;
}

void Options::raiseBadOption(const char* name, Basics::NativeFunction describer) const {
	lua_State* L = m_state;
	// Cold path: rerun the read as Stack<T>::get, protected, for the message
	// an argument of that type would get ("number expected, got string").
	const char* reason = nullptr;
	if (lua_checkstack(L, 2)) {
		lua_pushcfunction(L, describer);
		lua_pushvalue(L, -2);
		if (lua_pcall(L, 1, 0, 0) != LUA_OK) reason = lua_tostring(L, -1);
	}
	if (reason == nullptr) reason = lua_pushfstring(L, "unexpected %s", luaL_typename(L, -1));
	// The called function's name, as luaL_argerror finds it.
	lua_Debug ar;
	const char* function = "?";
	if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "n", &ar) && ar.name != nullptr) function = ar.name;
	luaL_error(L, "bad option '%s' to '%s' (%s)", name, function, reason);
	std::abort(); // luaL_error does not return
}

} // namespace Lua
