#pragma once

#include <luaembed/State.hpp>
#include <lua/lua.hpp>

#include <stdexcept>
#include <string>

namespace Lua {

// Unwrap the optional<T> returned by State::readVariable<T> or throw if the
// variable is missing / has the wrong type. Throwing fails the surrounding
// gtest loudly instead of letting a default-T value silently propagate.
// Used across the test suite (was duplicated in six TUs before extraction).
template <typename T>
T readVar(State& s, const char* name) {
	auto v = s.variables.read<T>(name);
	if (!v) {
		throw std::runtime_error(
		    std::string("readVar: '") + name + "' missing or wrong type");
	}
	return *v;
}

// lua_newstate with a custom allocator; Lua 5.5 added the seed parameter.
inline lua_State* newRawState(lua_Alloc alloc, void* ud) {
#if LUA_VERSION_NUM >= 505
	return lua_newstate(alloc, ud, 0);
#else
	return lua_newstate(alloc, ud);
#endif
}

#ifdef LUAEMBED_TEST_DATA_DIR
// Resolve a fixture under test/data (absolute, so tests run from any cwd).
inline Lua::File dataFile(const char* name) {
	return Lua::File(LUAEMBED_TEST_DATA_DIR) / name;
}
#endif

} // namespace Lua
