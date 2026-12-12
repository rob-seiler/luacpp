#include <detail/UserDataRef.hpp>

#include <lua/lua.hpp>

namespace Lua {
namespace detail {

void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const char* metatableName, int anchorIndex) {
	// Resolve before pushing: a relative anchor index would shift.
	const int anchor = lua_absindex(state, anchorIndex);

	void** slot = static_cast<void**>(lua_newuserdatauv(state, blockSize, 1));
	*slot = object;

	if (luaL_getmetatable(state, metatableName) == LUA_TTABLE) {
		lua_setmetatable(state, -2);
	} else {
		lua_pop(state, 1);
	}

	lua_pushvalue(state, anchor);
	lua_setiuservalue(state, -2, 1);
}

} // namespace detail
} // namespace Lua
