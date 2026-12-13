#include <detail/UserDataRef.hpp>
#include "InheritanceFields.hpp"

#include <lua/lua.hpp>

#include <cstring>

namespace Lua {
namespace detail {

bool pushMetatable(lua_State* state, const void* key, const char* name) {
	if (lua_rawgetp(state, LUA_REGISTRYINDEX, key) == LUA_TTABLE) return true;
	lua_pop(state, 1);
	if (luaL_getmetatable(state, name) != LUA_TTABLE) return false; // nil pushed
	lua_pushvalue(state, -1);
	lua_rawsetp(state, LUA_REGISTRYINDEX, key);
	return true;
}

bool assignMetatable(lua_State* state, const void* key, const char* name) {
	if (!pushMetatable(state, key, name)) {
		lua_pop(state, 1);
		return false;
	}
	lua_setmetatable(state, -2);
	return true;
}

void* testUserDataKeyed(lua_State* state, int index, const void* key, const char* name) {
	void* block = lua_touserdata(state, index);
	if (block == nullptr || !lua_getmetatable(state, index)) return nullptr;
	const bool match = pushMetatable(state, key, name) && lua_rawequal(state, -1, -2);
	lua_pop(state, 2);
	return match ? block : nullptr;
}

void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const void* key, const char* metatableName, int anchorIndex) {
	// Resolve before pushing: a relative anchor index would shift.
	const int anchor = lua_absindex(state, anchorIndex);

	void** slot = static_cast<void**>(lua_newuserdatauv(state, blockSize, 1));
	*slot = object;

	if (pushMetatable(state, key, metatableName)) {
		lua_setmetatable(state, -2);
	} else {
		lua_pop(state, 1);
	}

	lua_pushvalue(state, anchor);
	lua_setiuservalue(state, -2, 1);
}

namespace {

constexpr int kMaxPath = kMaxInheritanceDepth + 1;

struct UpcastSearch {
	const char* target;
	void*       found     = nullptr;
	bool        ambiguous = false;
	// Path of the current DFS position, and the one that produced `found`.
	UpcastFn    path[kMaxPath] = {};
	int         foundLength = 0;
};

// Expects a class metatable at @p mtIndex. Follows every declared base path
// depth-first and records where @p ptr lands as `target`. Two paths that land
// on different subobjects (a non-virtual diamond) mark the search ambiguous —
// the same case C++ rejects for static_cast. Two paths to one shared virtual
// base land on the same address and are fine. Leaves the stack as it found it.
void collectUpcasts(lua_State* L, int mtIndex, void* ptr, UpcastSearch& search, int depth) {
	if (search.ambiguous || depth >= kMaxPath || !lua_checkstack(L, 4)) return;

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
		search.path[depth] = upcast;
		if (std::strcmp(baseName, search.target) == 0) {
			if (search.found == nullptr) {
				search.found = basePtr;
				search.foundLength = depth + 1;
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

// Stores the found path in the cast cache of the metatable at @p mt.
void cachePath(lua_State* L, int mt, const void* targetKey, const UpcastSearch& search) {
	if (lua_getfield(L, mt, kCastCacheField) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_setfield(L, mt, kCastCacheField);
	}
	const std::size_t bytes = sizeof(UpcastFn) * static_cast<std::size_t>(search.foundLength);
	void* block = lua_newuserdatauv(L, bytes, 0);
	std::memcpy(block, search.path, bytes);
	lua_rawsetp(L, -2, targetKey);
	lua_pop(L, 1);
}

} // namespace

void* castUserDataTo(lua_State* L, int index, const char* targetName,
                     const void* targetKey, bool raiseIfAmbiguous) {
	if (lua_type(L, index) != LUA_TUSERDATA) return nullptr;
	index = lua_absindex(L, index);
	if (!lua_checkstack(L, 3) || !lua_getmetatable(L, index)) return nullptr;
	const int mt = lua_gettop(L);

	if (lua_getfield(L, mt, kResolveField) != LUA_TLIGHTUSERDATA) {
		lua_settop(L, mt - 1);
		return nullptr; // no declared bases
	}
	auto resolve = reinterpret_cast<ResolveFn>(lua_touserdata(L, -1));
	void* self = resolve(L, index, lua_touserdata(L, index));

	// Cached path: apply it without walking the graph.
	if (lua_getfield(L, mt, kCastCacheField) == LUA_TTABLE &&
	    lua_rawgetp(L, -1, targetKey) == LUA_TUSERDATA) {
		const auto* path = static_cast<const UpcastFn*>(lua_touserdata(L, -1));
		const std::size_t n = lua_rawlen(L, -1) / sizeof(UpcastFn);
		for (std::size_t i = 0; i < n; ++i) self = path[i](self);
		lua_settop(L, mt - 1);
		return self;
	}
	lua_settop(L, mt);

	UpcastSearch search{targetName};
	collectUpcasts(L, mt, self, search, 0);
	if (search.found != nullptr && !search.ambiguous) {
		cachePath(L, mt, targetKey, search);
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
