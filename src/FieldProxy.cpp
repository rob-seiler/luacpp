#include <FieldProxy.hpp>
#include <LuaRef.hpp>
#include <lua/lua.hpp>
#include <luaembed_fastpath.h>

#include <stdexcept>
#include <string>

namespace Lua {
namespace detail {

void reservePathStack(lua_State* state) {
	// The root, a key and its value; lua_checkstack, as there may be no
	// protected frame on the host side.
	if (!lua_checkstack(state, 3)) {
		throw std::runtime_error("luaembed: FieldProxy: Lua stack overflow");
	}
}

void pushGlobalsTable(lua_State* state) {
	lua_rawgeti(state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
}

Type rawGetStep(lua_State* state) {
	const int type = lua_rawget(state, -2);
	lua_remove(state, -2);
	return static_cast<Type>(type);
}

Type rawFieldStep(lua_State* state, const char* key) {
	return static_cast<Type>(luaembed_rawfield(state, key));
}

Type rawIndexStep(lua_State* state, long long key) {
	return static_cast<Type>(luaembed_rawindex(state, static_cast<lua_Integer>(key)));
}

bool globalFieldStep(lua_State* state, const char* key, Type& type) {
	type = static_cast<Type>(luaembed_rawgetglobal(state, key));
	return true;
}

bool refFieldStep(lua_State* state, const LuaRef& ref, const char* key, Type& type) {
	const int t = luaembed_rawgetreffield(state, LuaRefAccess::registryIndex(ref), key);
	if (t == LUA_TNONE) return false;
	type = static_cast<Type>(t);
	return true;
}

void rawSetStep(lua_State* state) {
	lua_rawset(state, -3);
}

void rawSetIndexStep(lua_State* state, long long key) {
	lua_rawseti(state, -2, static_cast<lua_Integer>(key));
}

void RefRoot::push(lua_State* state) const {
	ref->push(state);
}

void appendPathKey(std::string& path, const char* key) {
	if (!path.empty()) path += '.';
	path += key != nullptr ? key : "(null)";
}

void appendPathKey(std::string& path, long long key) {
	path += '[';
	path += std::to_string(key);
	path += ']';
}

} // namespace detail
} // namespace Lua
