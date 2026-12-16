// Consumer of luacpp through find_package / add_subdirectory (see CMakeLists.txt).
#include <luacpp/State.hpp>
#include <lua/lua.hpp>

int main() {
	Lua::State state;
	lua_State* L = state.getState();
	return luaL_dostring(L, "x = 40 + 2") == 0 && lua_getglobal(L, "x") == LUA_TNUMBER &&
	               lua_tointeger(L, -1) == 42
	           ? 0 : 1;
}
