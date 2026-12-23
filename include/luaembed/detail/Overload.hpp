#ifndef LUAEMBED_DETAIL_OVERLOAD_HPP
#define LUAEMBED_DETAIL_OVERLOAD_HPP

// Internal header — overload resolution for bound functions, methods and
// constructors registered with several signatures under one name (#81).
//
// Each candidate is checked against the Lua arguments with the rules its
// parameters are read with (Stack<T>::tryGet); every argument gets a Match
// rank. A candidate wins if it is at least as good as every other viable
// candidate for each argument and better for at least one (C++'s rule);
// otherwise the call is ambiguous. Ranking creates no values (no string
// copies, no references) and runs no metamethods.

#include "../Basics.hpp"
#include "../Metatable.hpp"
#include "../Stack.hpp"
#include "../Type.hpp"
#include "CallGuard.hpp"
#include "TypeTraits.hpp"
#include "UserDataRef.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

class LuaRef;
class Options;
class Generic;

namespace detail {

/// How well a Lua argument fits a parameter; higher is better.
enum class Match : std::uint8_t {
	None       = 0,   ///< not viable
	Missing    = 1,   ///< no argument for an optional parameter
	Loose      = 2,   ///< nil for std::optional / Options, any value for LuaRef
	Conversion = 100, ///< lossless conversion: 2.0 to int, 2 to double, derived to direct base
	Exact      = 200, ///< exact Lua type: integer to integral, float to floating, exact class
	Absent     = 201, ///< the candidate has no parameter here and no argument was given
};

/// Derived to a base @p distance steps up: a nearer base ranks higher, as
/// C++ prefers Derived* -> Base* over Derived* -> BaseOfBase*.
constexpr Match baseConversion(int distance) noexcept {
	constexpr int kFloor = static_cast<int>(Match::Loose) + 1;
	const int rank = static_cast<int>(Match::Conversion) - (distance - 1);
	return static_cast<Match>(rank < kFloor ? kFloor : rank);
}

/// Number of Lua arguments from stack index @p first on (src/Overload.cpp).
int overloadArgCount(lua_State* state, int first) noexcept;

/// Index of the winning candidate; -1 if none is viable, -2 if ambiguous.
/// @p ranks holds @p width Match values per candidate; on -2, @p tied marks
/// the best candidates (none better than another). src/Overload.cpp.
int pickOverload(const Match* ranks, const bool* viable, int count, int width, bool* tied) noexcept;

using SignatureFn = std::string (*)();

/// Raises "bad call to 'f' (integer, string): no matching overload; candidates: ..."
/// or "... ambiguous between ...". src/Overload.cpp.
[[noreturn]] void raiseOverloadError(lua_State* state, int first, int nargs, const SignatureFn* signatures,
                                     const bool* listed, int count, bool ambiguous);

template <typename T> struct is_shared_class_handle : std::false_type {};
template <typename T> struct is_shared_class_handle<std::shared_ptr<T>> : std::true_type { using Class = std::remove_cv_t<T>; };
template <typename T> struct is_shared_class_handle<std::weak_ptr<T>> : std::true_type { using Class = std::remove_cv_t<T>; };
template <typename T> struct is_shared_class_handle<std::reference_wrapper<T>> : std::true_type { using Class = std::remove_cv_t<T>; };

// Exact class, a registered derived class (base conversion), or neither.
template <typename T>
Match classMatch(lua_State* state, int index) {
	const char* name = Metatable<T>::metatableName();
	if (testUserDataKeyed(state, index, typeKey<T>(), name) != nullptr) return Match::Exact;
	const int distance = castDistance(state, index, name, typeKey<T>());
	return distance > 0 ? baseConversion(distance) : Match::None;
}

/// How the Lua value at @p index (of type @p type; None past the arguments)
/// fits a parameter declared as @p Arg.
template <typename Arg>
Match matchArgument(lua_State* state, int index, Type type) {
	using V = remove_cvref_t<Arg>;
	if constexpr (is_optional_v<V>) {
		if (type == Type::None) return Match::Missing;
		if (type == Type::Nil) return Match::Loose;
		return matchArgument<typename V::value_type>(state, index, type);
	} else if constexpr (std::is_same_v<V, LuaRef> || std::is_same_v<V, Generic>) {
		return type == Type::None ? Match::Missing : Match::Loose;
	} else if constexpr (std::is_same_v<V, Options>) {
		if (type == Type::Table) return Match::Exact;
		if (type == Type::Nil) return Match::Loose;
		return type == Type::None ? Match::Missing : Match::None;
	} else if constexpr (std::is_same_v<V, bool>) {
		return type == Type::Boolean ? Match::Exact : Match::None;
	} else if constexpr (std::is_same_v<V, const char*> || std::is_same_v<V, std::string_view> ||
	                     std::is_same_v<V, std::string>) {
		return type == Type::String ? Match::Exact : Match::None;
	} else if constexpr (std::is_floating_point_v<V>) {
		if (type != Type::Number || !Stack<V>::tryGet(state, index)) return Match::None;
		return Basics::isInteger(state, index) ? Match::Conversion : Match::Exact;
	} else if constexpr (std::is_integral_v<V> || std::is_enum_v<V>) {
		if (type != Type::Number || !Stack<V>::tryGet(state, index)) return Match::None;
		return Basics::isInteger(state, index) ? Match::Exact : Match::Conversion;
	} else if constexpr (is_std_function_v<V>) {
		return type == Type::Function ? Match::Exact : Match::None;
	} else if constexpr (std::is_pointer_v<V> && is_bound_class_v<std::remove_pointer_t<V>>) {
		return classMatch<std::remove_cv_t<std::remove_pointer_t<V>>>(state, index);
	} else if constexpr (is_bound_class_v<V>) {
		return classMatch<V>(state, index);
	} else {
		// Anything else (smart pointers, user Stack specializations): its own
		// tryGet decides; nil / none count as loose / missing.
		if (!Stack<V>::tryGet(state, index)) return Match::None;
		if (type == Type::None) return Match::Missing;
		if (type == Type::Nil) return Match::Loose;
		if constexpr (is_shared_class_handle<V>::value) {
			return classMatch<typename is_shared_class_handle<V>::Class>(state, index);
		} else {
			return Match::Conversion;
		}
	}
}

/// Ranks the arguments from @p first on against @p Params; false if not
/// viable. Fills @p out[0 .. width).
template <typename Params, std::size_t... I>
bool rankCandidate(lua_State* state, int first, int nargs, Match* out, int width, std::index_sequence<I...>) {
	constexpr int count = static_cast<int>(sizeof...(I));
	if (nargs > count) return false; // more arguments than parameters
	bool viable = true;
	((out[I] = matchArgument<std::tuple_element_t<I, Params>>(
	      state, first + static_cast<int>(I),
	      static_cast<int>(I) < nargs ? Basics::getType(state, first + static_cast<int>(I)) : Type::None),
	  viable = viable && out[I] != Match::None),
	 ...);
	for (int i = count; i < width; ++i) out[i] = Match::Absent;
	return viable;
}

/// Lua-facing name of a parameter type: "integer", "number", "string",
/// "boolean", "function", "table", "any", a class's metatable name; "?"
/// marks an optional one.
template <typename Arg>
std::string parameterName() {
	using V = remove_cvref_t<Arg>;
	if constexpr (is_optional_v<V>) {
		return parameterName<typename V::value_type>() + "?";
	} else if constexpr (std::is_same_v<V, LuaRef> || std::is_same_v<V, Generic>) {
		return "any";
	} else if constexpr (std::is_same_v<V, Options>) {
		return "table?";
	} else if constexpr (std::is_same_v<V, bool>) {
		return "boolean";
	} else if constexpr (std::is_same_v<V, const char*> || std::is_same_v<V, std::string_view> ||
	                     std::is_same_v<V, std::string>) {
		return "string";
	} else if constexpr (std::is_floating_point_v<V>) {
		return "number";
	} else if constexpr (std::is_integral_v<V> || std::is_enum_v<V>) {
		return "integer";
	} else if constexpr (is_std_function_v<V>) {
		return "function";
	} else if constexpr (std::is_pointer_v<V> && is_bound_class_v<std::remove_pointer_t<V>>) {
		return Metatable<std::remove_cv_t<std::remove_pointer_t<V>>>::metatableName();
	} else if constexpr (is_bound_class_v<V>) {
		return Metatable<V>::metatableName();
	} else if constexpr (is_shared_class_handle<V>::value) {
		return Metatable<typename is_shared_class_handle<V>::Class>::metatableName();
	} else {
		return "value";
	}
}

template <typename Params, std::size_t... I>
std::string signatureOf(std::index_sequence<I...>) {
	std::string result = "(";
	((result += (I == 0 ? "" : ", ") + parameterName<std::tuple_element_t<I, Params>>()), ...);
	return result + ")";
}

template <typename Params>
std::string signatureOf() {
	return signatureOf<Params>(std::make_index_sequence<std::tuple_size_v<Params>>{});
}

template <typename Tuple> struct decayed_params;
template <typename... A> struct decayed_params<std::tuple<A...>> { using type = std::tuple<remove_cvref_t<A>...>; };

// No two candidates with the same parameter list: every call would be ambiguous.
template <typename First, typename... Rest>
constexpr bool distinctSignatures() {
	if constexpr (sizeof...(Rest) == 0) {
		return true;
	} else {
		return (!std::is_same_v<typename decayed_params<First>::type, typename decayed_params<Rest>::type> &&
		        ...) &&
		       distinctSignatures<Rest...>();
	}
}

/**
 * The C function behind an overloaded name: ranks every candidate, calls
 * the winner's own wrapper (which reads its arguments as usual) or raises.
 * A Candidate has `Params` (std::tuple of its parameter types) and a
 * `static int call(lua_State*)`. Arguments start at stack index @p First.
 */
template <int First, typename... Candidates>
int overloadWrapper(lua_State* state) {
	constexpr int count = static_cast<int>(sizeof...(Candidates));
	constexpr int width = std::max({1, static_cast<int>(std::tuple_size_v<typename Candidates::Params>)...});
	const int nargs = overloadArgCount(state, First);
	Match ranks[count][width];
	int c = 0;
	const bool viable[count] = {
		rankCandidate<typename Candidates::Params>(
			state, First, nargs, ranks[c++], width,
			std::make_index_sequence<std::tuple_size_v<typename Candidates::Params>>{})...};
	bool tied[count] = {};
	const int winner = pickOverload(&ranks[0][0], viable, count, width, tied);
	if (winner >= 0) {
		constexpr Basics::NativeFunction calls[] = {&Candidates::call...};
		return calls[winner](state);
	}
	// The message allocates: a std::bad_alloc becomes a Lua error.
	return callCatching(state, [&]() -> int {
		constexpr SignatureFn signatures[] = {&signatureOf<typename Candidates::Params>...};
		if (winner == -1) {
			bool all[sizeof...(Candidates)];
			std::fill(std::begin(all), std::end(all), true);
			raiseOverloadError(state, First, nargs, signatures, all, count, false);
		}
		raiseOverloadError(state, First, nargs, signatures, tied, count, true);
	});
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_OVERLOAD_HPP
