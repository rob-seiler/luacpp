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

struct UpcastSearch {
	const char* target;
	void*       found     = nullptr;
	bool        ambiguous = false;
};

// Expects a class metatable at @p mtIndex. Follows every declared base path
// depth-first and records where @p ptr lands as `target`. Two paths that land
// on different subobjects (a non-virtual diamond) mark the search ambiguous —
// the same case C++ rejects for static_cast. Two paths to one shared virtual
// base land on the same address and are fine. Leaves the stack as it found it.
void collectUpcasts(lua_State* L, int mtIndex, void* ptr, UpcastSearch& search, int depth) {
	if (search.ambiguous || depth > kMaxInheritanceDepth || !lua_checkstack(L, 4)) return;

	if (lua_getfield(L, mtIndex, kBasesField) != LUA_TTABLE) {
		lua_pop(L, 1);
		return;
	}
	const int bases = lua_gettop(L);

	lua_pushnil(L);
	while (!search.ambiguous && lua_next(L, bases) != 0) {
		// [bases, baseName, upcastFn]
		auto upcast = reinterpret_cast<UpcastFn>(lua_touserdata(L, -1));
		lua_pop(L, 1);
		const char* baseName = lua_tostring(L, -1); // key is a string: no conversion
		void* basePtr = upcast(ptr);
		if (std::strcmp(baseName, search.target) == 0) {
			if (search.found == nullptr) {
				search.found = basePtr;
			} else if (search.found != basePtr) {
				search.ambiguous = true;
			}
		} else {
			if (luaL_getmetatable(L, baseName) == LUA_TTABLE) {
				collectUpcasts(L, lua_gettop(L), basePtr, search, depth + 1);
			}
			lua_pop(L, 1); // base metatable (or nil)
		}
	}
	lua_settop(L, bases - 1); // drops bases and, on early exit, the key
}

} // namespace

void* castUserDataTo(lua_State* L, int index, const char* targetName, bool raiseIfAmbiguous) {
	if (lua_type(L, index) != LUA_TUSERDATA) return nullptr;
	index = lua_absindex(L, index);
	if (!lua_checkstack(L, 3) || !lua_getmetatable(L, index)) return nullptr;
	const int mt = lua_gettop(L);

	UpcastSearch search{targetName};
	if (lua_getfield(L, mt, kResolveField) == LUA_TLIGHTUSERDATA) {
		auto resolve = reinterpret_cast<ResolveFn>(lua_touserdata(L, -1));
		void* self = resolve(L, index, lua_touserdata(L, index));
		collectUpcasts(L, mt, self, search, 0);
	}

	if (search.ambiguous && raiseIfAmbiguous) {
		lua_getfield(L, mt, "__name");
		const char* from = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
		luaL_argerror(L, index, lua_pushfstring(L,
			"ambiguous conversion from %s to %s (non-virtual diamond)", from, targetName));
	}
	lua_settop(L, mt - 1);
	return search.ambiguous ? nullptr : search.found;
}

} // namespace detail
} // namespace Lua
