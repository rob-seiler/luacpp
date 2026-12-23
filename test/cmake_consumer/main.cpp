// Consumer of luaembed through find_package / add_subdirectory (see CMakeLists.txt).
#include <luaembed/State.hpp>
#include <luaembed/Version.hpp>
#include <lua/lua.hpp>

// The version header is found (build tree and installed).
static_assert(Lua::LuaEmbedVersion.getMajor() == LUAEMBED_VERSION_MAJOR &&
                  Lua::LuaEmbedVersion.getMinor() == LUAEMBED_VERSION_MINOR &&
                  Lua::LuaEmbedVersion.getPatch() == LUAEMBED_VERSION_PATCH,
              "LuaEmbedVersion does not match the version header");

int main() {
	Lua::State state;
	lua_State* L = state.getState();
	return luaL_dostring(L, "x = 40 + 2") == 0 && lua_getglobal(L, "x") == LUA_TNUMBER &&
	               lua_tointeger(L, -1) == 42 && lua_version(L) == LUA_VERSION_NUM
	           ? 0 : 1;
}
