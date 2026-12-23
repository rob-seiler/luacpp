#ifndef LUAEMBED_DETAIL_CONVERT_HPP
#define LUAEMBED_DETAIL_CONVERT_HPP

// Internal header — checked conversion of Lua numbers and strings to C++.
//
// Integers convert only from a value with an exact integer representation
// (2 and 2.0, not 2.5) that fits the target type; floats only from a number
// whose magnitude fits (1e300 into a float is undefined behaviour). Nothing
// converts from another Lua type: no string <-> number coercion.
//
// check* raise a Lua argument error (callback context, under a pcall);
// test* return false instead (host side, where an error has no pcall).

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

struct lua_State;

namespace Lua {
namespace detail {

/// Accepted range of an integral type, as int64.
struct IntegerRange {
	std::int64_t min;
	std::int64_t max;
};

/// 64-bit types take every Lua integer: uint64_t wraps like lua_Unsigned,
/// matching how it is pushed.
template <typename T>
constexpr IntegerRange integerRange() noexcept {
	if constexpr (sizeof(T) >= sizeof(std::int64_t)) {
		return {std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()};
	} else {
		return {static_cast<std::int64_t>(std::numeric_limits<T>::min()),
		        static_cast<std::int64_t>(std::numeric_limits<T>::max())};
	}
}

/// Largest finite magnitude a floating-point type takes from a double.
template <typename T>
constexpr double floatLimit() noexcept {
	if constexpr (sizeof(T) < sizeof(double)) {
		return static_cast<double>(std::numeric_limits<T>::max());
	} else {
		return std::numeric_limits<double>::infinity();
	}
}

std::int64_t checkInteger(lua_State* state, int index, IntegerRange range);
bool testInteger(lua_State* state, int index, IntegerRange range, std::int64_t& out) noexcept;

/// inf and nan pass; a finite value beyond @p limit does not.
double checkNumber(lua_State* state, int index, double limit);
bool testNumber(lua_State* state, int index, double limit, double& out) noexcept;

/// A Lua boolean: no truthiness (0, "" and nil are not booleans).
bool checkBoolean(lua_State* state, int index);

/// A Lua string (numbers are not converted). @p len receives its length.
const char* checkString(lua_State* state, int index, std::size_t* len);

/// @p value as an integer of @p range: an exact integer value, in range.
bool doubleToInteger(double value, IntegerRange range, std::int64_t& out) noexcept;

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_CONVERT_HPP
