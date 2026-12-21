#include <detail/Overload.hpp>
#include <lua/lua.hpp>

#include <cstddef>
#include <cstdlib>
#include <string>

namespace Lua {
namespace detail {

namespace {

const Match* row(const Match* ranks, int candidate, int width) noexcept {
	return ranks + static_cast<std::ptrdiff_t>(candidate) * width;
}

// a is at least as good as b for every argument and better for one.
bool dominates(const Match* a, const Match* b, int width) noexcept {
	bool better = false;
	for (int i = 0; i < width; ++i) {
		if (a[i] < b[i]) return false;
		if (a[i] > b[i]) better = true;
	}
	return better;
}

// The type of argument @p index as an error message shows it: integer and
// float apart, a bound object by its metatable name (raw, no metamethods).
std::string argumentName(lua_State* L, int index) {
	switch (lua_type(L, index)) {
	case LUA_TNUMBER:
		return lua_isinteger(L, index) ? "integer" : "number";
	case LUA_TUSERDATA: {
		const int field = luaL_getmetafield(L, index, "__name"); // pushes only if found
		if (field == LUA_TSTRING) {
			std::string name = lua_tostring(L, -1);
			lua_pop(L, 1);
			return name;
		}
		if (field != LUA_TNIL) lua_pop(L, 1);
		return "userdata";
	}
	default:
		return luaL_typename(L, index);
	}
}

} // namespace

int overloadArgCount(lua_State* L, int first) noexcept {
	const int n = lua_gettop(L) - first + 1;
	return n > 0 ? n : 0;
}

int pickOverload(const Match* ranks, const bool* viable, int count, int width, bool* tied) noexcept {
	int anyViable = 0;
	for (int c = 0; c < count; ++c) {
		if (!viable[c]) continue;
		++anyViable;
		bool beatsAll = true;
		for (int d = 0; d < count && beatsAll; ++d) {
			if (d != c && viable[d] && !dominates(row(ranks, c, width), row(ranks, d, width), width)) beatsAll = false;
		}
		if (beatsAll) return c;
	}
	if (anyViable == 0) return -1;
	// Ambiguous: the viable candidates no other one beats.
	for (int c = 0; c < count; ++c) {
		tied[c] = viable[c];
		for (int d = 0; d < count && tied[c]; ++d) {
			if (d != c && viable[d] && dominates(row(ranks, d, width), row(ranks, c, width), width)) tied[c] = false;
		}
	}
	return -2;
}

void raiseOverloadError(lua_State* L, int first, int nargs, const SignatureFn* signatures,
                        const bool* listed, int count, bool ambiguous) {
	luaL_checkstack(L, 2, nullptr);
	lua_Debug ar;
	std::string function = "?";
	if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "n", &ar) && ar.name != nullptr) function = ar.name;

	std::string message = "bad call to '" + function + "' (";
	for (int i = 0; i < nargs; ++i) {
		if (i > 0) message += ", ";
		message += argumentName(L, first + i);
	}
	message += ambiguous ? "): ambiguous between " : "): no matching overload; candidates: ";
	bool firstListed = true;
	for (int c = 0; c < count; ++c) {
		if (!listed[c]) continue;
		if (!firstListed) message += ", ";
		message += function + signatures[c]();
		firstListed = false;
	}
	lua_pushlstring(L, message.data(), message.size());
	luaL_where(L, 1);
	lua_insert(L, -2);
	lua_concat(L, 2);
	lua_error(L);
	std::abort();
}

} // namespace detail
} // namespace Lua
