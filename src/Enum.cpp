#include <detail/Enum.hpp>
#include <detail/UserDataRef.hpp>
#include <Basics.hpp>

#include <lua/lua.hpp>

namespace Lua {
namespace detail {

namespace {

// registry[key] = { name = luaName, checked = bool, values = { [value] = name } }

// Pushes the registry entry of the enum, or returns false (pushing nothing).
bool pushEntry(lua_State* L, const void* key) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, key) == LUA_TTABLE) return true;
	lua_pop(L, 1);
	return false;
}

// Name for error messages: the bound Lua name if any, else @p fallback.
// Pushes it (a string) and returns it.
const char* pushEnumName(lua_State* L, const void* key, const char* fallback) {
	if (pushEntry(L, key)) {
		lua_getfield(L, -1, "name");
		lua_remove(L, -2);
		if (lua_isstring(L, -1)) return lua_tostring(L, -1);
		lua_pop(L, 1);
	}
	lua_pushstring(L, fallback);
	return lua_tostring(L, -1);
}

bool readInteger(lua_State* L, int index, lua_Integer& out) {
	if (lua_type(L, index) != LUA_TNUMBER) return false; // no string coercion
	int isInt = 0;
	out = lua_tointegerx(L, index, &isInt);
	return isInt != 0;
}

// True unless the enum is bound with value checking and @p value is not one
// of its values.
bool isAllowed(lua_State* L, const void* key, lua_Integer value) {
	if (!pushEntry(L, key)) return true;
	lua_getfield(L, -1, "checked");
	const bool checked = lua_toboolean(L, -1) != 0;
	lua_pop(L, 1);
	bool allowed = true;
	if (checked) {
		lua_getfield(L, -1, "values");
		allowed = lua_rawgeti(L, -1, value) != LUA_TNIL;
		lua_pop(L, 2);
	}
	lua_pop(L, 1);
	return allowed;
}

// __index of a bound enum table: only reached for names that do not exist.
int enumUnknownName(lua_State* L) {
	return luaL_error(L, "%s has no value '%s'", lua_tostring(L, lua_upvalueindex(1)),
	                  luaL_tolstring(L, 2, nullptr));
}

// __call of a bound enum table: Color(4) -> "Blue", nil for other values.
// Upvalue: { [value] = name }.
int enumNameOf(lua_State* L) {
	// Stack: [enumTable, value]
	lua_Integer value = 0;
	if (!readInteger(L, 2, value)) {
		lua_pushnil(L);
		return 1;
	}
	lua_rawgeti(L, lua_upvalueindex(1), value);
	return 1;
}

int enumNoNewName(lua_State* L) {
	return luaL_error(L, "cannot add '%s' to enum %s", luaL_tolstring(L, 2, nullptr),
	                  lua_tostring(L, lua_upvalueindex(1)));
}

} // namespace

std::int64_t checkEnumValue(lua_State* L, int index, const void* key,
                            const char* fallbackName, EnumRange range) {
	lua_Integer value = 0;
	if (!readInteger(L, index, value)) {
		const char* name = pushEnumName(L, key, fallbackName);
		raiseArgumentType(L, index, name);
	}
	if (value < range.min || value > range.max) {
		const char* name = pushEnumName(L, key, fallbackName);
		raiseArgument(L, index, lua_pushfstring(L, "%I is out of range for %s", value, name));
	}
	if (!isAllowed(L, key, value)) {
		const char* name = pushEnumName(L, key, fallbackName);
		raiseArgument(L, index, lua_pushfstring(L, "invalid %s value %I", name, value));
	}
	return value;
}

bool testEnumValue(lua_State* L, int index, const void* key, EnumRange range,
                   std::int64_t& out) {
	lua_Integer value = 0;
	if (!readInteger(L, index, value) || value < range.min || value > range.max ||
	    !isAllowed(L, key, value)) {
		return false;
	}
	out = value;
	return true;
}

void registerEnum(lua_State* L, const void* key, const char* luaName,
                  const char* const* names, const std::int64_t* values, std::size_t count,
                  bool checked) {
	luaL_checkstack(L, 6, "luaembed: registerEnum");

	// { [value] = name }: membership for value checking and the reverse
	// lookup Color(4) -> "Blue". With aliases the first name wins.
	lua_createtable(L, 0, static_cast<int>(count));
	const int valueNames = lua_gettop(L);
	for (std::size_t i = 0; i < count; ++i) {
		if (lua_rawgeti(L, valueNames, values[i]) == LUA_TNIL) {
			lua_pushstring(L, names[i]);
			lua_rawseti(L, valueNames, values[i]);
		}
		lua_pop(L, 1);
	}

	// Registry entry (replaces an earlier binding of the same enum).
	lua_createtable(L, 0, 3);
	lua_pushstring(L, luaName);
	lua_setfield(L, -2, "name");
	lua_pushboolean(L, checked);
	lua_setfield(L, -2, "checked");
	lua_pushvalue(L, valueNames);
	lua_setfield(L, -2, "values");
	lua_rawsetp(L, LUA_REGISTRYINDEX, key);

	// Global table: Color.Red etc. Unknown names raise instead of reading nil.
	lua_createtable(L, 0, static_cast<int>(count));
	for (std::size_t i = 0; i < count; ++i) {
		lua_pushinteger(L, values[i]);
		lua_setfield(L, -2, names[i]);
	}
	lua_createtable(L, 0, 3);
	lua_pushvalue(L, valueNames);
	lua_pushcclosure(L, enumNameOf, 1);
	lua_setfield(L, -2, "__call");
	lua_pushstring(L, luaName);
	lua_pushcclosure(L, enumUnknownName, 1);
	lua_setfield(L, -2, "__index");
	lua_pushstring(L, luaName);
	lua_pushcclosure(L, enumNoNewName, 1);
	lua_setfield(L, -2, "__newindex");
	lua_setmetatable(L, -2);
	Basics::setGlobal(L, luaName);
	lua_pop(L, 1); // valueNames
}

bool isEnumDescribed(lua_State* L, const void* key) {
	bool described = false;
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, key) == LUA_TTABLE) {
		described = lua_getfield(L, -1, "described") == LUA_TBOOLEAN;
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	return described;
}

void markEnumDescribed(lua_State* L, const void* key) {
	lua_rawgetp(L, LUA_REGISTRYINDEX, key); // the entry registerEnum made
	lua_pushboolean(L, 1);
	lua_setfield(L, -2, "described");
	lua_pop(L, 1);
}

} // namespace detail
} // namespace Lua
