#include <detail/Convert.hpp>
#include <detail/UserDataRef.hpp>

#include <lua/lua.hpp>

#include <cmath>
#include <cstdlib>

namespace Lua {
namespace detail {

namespace {

// Argument error for a stack index, a plain error for pseudo-indices
// (upvalues), where "bad argument #-1001002" would mislead.
[[noreturn]] void raise(lua_State* L, int index, const char* message) {
	if (index > 0) raiseArgument(L, index, message);
	luaL_error(L, "%s", message);
	std::abort(); // not reached: both raise
}

bool inRange(lua_Integer value, IntegerRange range) {
	return value >= range.min && value <= range.max;
}

} // namespace

bool doubleToInteger(double value, IntegerRange range, std::int64_t& out) noexcept {
	// Same bounds as Lua's float -> integer conversion: [-2^63, 2^63).
	if (!(value >= -9223372036854775808.0 && value < 9223372036854775808.0)) return false;
	const auto i = static_cast<std::int64_t>(value);
	if (static_cast<double>(i) != value || i < range.min || i > range.max) return false;
	out = i;
	return true;
}

std::int64_t checkInteger(lua_State* L, int index, IntegerRange range) {
	if (lua_type(L, index) != LUA_TNUMBER) {
		if (index > 0) raiseArgumentType(L, index, "number");
		luaL_error(L, "number expected, got %s", luaL_typename(L, index));
	}
	int isInteger = 0;
	const lua_Integer value = lua_tointegerx(L, index, &isInteger);
	if (!isInteger) raise(L, index, "number has no integer representation");
	if (!inRange(value, range)) {
		raise(L, index, lua_pushfstring(L, "value %I out of range (%I..%I)", value,
		                                static_cast<lua_Integer>(range.min),
		                                static_cast<lua_Integer>(range.max)));
	}
	return value;
}

// No out-parameter for Lua: the common integer case stays two API calls
// without an address-taken local. A float takes Lua's exact float -> integer
// conversion (doubleToInteger); strings are no numbers here.
bool testInteger(lua_State* L, int index, IntegerRange range, std::int64_t& out) noexcept {
	if (lua_isinteger(L, index)) {
		const lua_Integer value = lua_tointegerx(L, index, nullptr);
		if (!inRange(value, range)) return false;
		out = value;
		return true;
	}
	if (lua_type(L, index) != LUA_TNUMBER) return false;
	return doubleToInteger(static_cast<double>(lua_tonumberx(L, index, nullptr)), range, out);
}


double checkNumber(lua_State* L, int index, double limit) {
	if (lua_type(L, index) != LUA_TNUMBER) {
		if (index > 0) raiseArgumentType(L, index, "number");
		luaL_error(L, "number expected, got %s", luaL_typename(L, index));
	}
	const double value = static_cast<double>(lua_tonumber(L, index));
	if (std::isfinite(value) && std::fabs(value) > limit) {
		raise(L, index, lua_pushfstring(L, "value %f out of range", value));
	}
	return value;
}

bool testNumber(lua_State* L, int index, double limit, double& out) noexcept {
	if (lua_type(L, index) != LUA_TNUMBER) return false;
	const double value = static_cast<double>(lua_tonumber(L, index));
	if (std::isfinite(value) && std::fabs(value) > limit) return false;
	out = value;
	return true;
}

bool checkBoolean(lua_State* L, int index) {
	if (lua_type(L, index) != LUA_TBOOLEAN) {
		if (index > 0) raiseArgumentType(L, index, "boolean");
		luaL_error(L, "boolean expected, got %s", luaL_typename(L, index));
	}
	return lua_toboolean(L, index) != 0;
}

const char* checkString(lua_State* L, int index, std::size_t* len) {
	if (lua_type(L, index) != LUA_TSTRING) {
		if (index > 0) raiseArgumentType(L, index, "string");
		luaL_error(L, "string expected, got %s", luaL_typename(L, index));
	}
	return lua_tolstring(L, index, len);
}

} // namespace detail
} // namespace Lua
