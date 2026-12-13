#include <detail/UserDataRef.hpp>
#include "InheritanceFields.hpp"

#include <lua/lua.hpp>

#include <cstring>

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

namespace {

// Expects a class metatable at @p mtIndex. Follows its declared bases
// depth-first; returns @p ptr converted to @p target, or nullptr. Leaves the
// stack as it found it.
void* upcastVia(lua_State* L, int mtIndex, void* ptr, const char* target, int depth) {
	if (depth > kMaxInheritanceDepth || !lua_checkstack(L, 4)) return nullptr;

	if (lua_getfield(L, mtIndex, kBasesField) != LUA_TTABLE) {
		lua_pop(L, 1);
		return nullptr;
	}
	const int bases = lua_gettop(L);

	void* result = nullptr;
	lua_pushnil(L);
	while (result == nullptr && lua_next(L, bases) != 0) {
		// [bases, baseName, upcastFn]
		auto upcast = reinterpret_cast<UpcastFn>(lua_touserdata(L, -1));
		lua_pop(L, 1);
		const char* baseName = lua_tostring(L, -1); // key is a string: no conversion
		void* basePtr = upcast(ptr);
		if (std::strcmp(baseName, target) == 0) {
			result = basePtr;
		} else {
			if (luaL_getmetatable(L, baseName) == LUA_TTABLE) {
				result = upcastVia(L, lua_gettop(L), basePtr, target, depth + 1);
			}
			lua_pop(L, 1); // base metatable (or nil)
		}
	}
	lua_settop(L, bases - 1); // drops bases and, on early exit, the key
	return result;
}

} // namespace

void* castUserDataTo(lua_State* L, int index, const char* targetName) {
	if (lua_type(L, index) != LUA_TUSERDATA) return nullptr;
	index = lua_absindex(L, index);
	if (!lua_checkstack(L, 3) || !lua_getmetatable(L, index)) return nullptr;
	const int mt = lua_gettop(L);

	void* result = nullptr;
	if (lua_getfield(L, mt, kResolveField) == LUA_TLIGHTUSERDATA) {
		auto resolve = reinterpret_cast<ResolveFn>(lua_touserdata(L, -1));
		void* self = resolve(L, index, lua_touserdata(L, index));
		result = upcastVia(L, mt, self, targetName, 0);
	}
	lua_settop(L, mt - 1);
	return result;
}

} // namespace detail
} // namespace Lua
