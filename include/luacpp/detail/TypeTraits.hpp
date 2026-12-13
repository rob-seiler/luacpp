#ifndef LUACPP_DETAIL_TYPE_TRAITS_HPP
#define LUACPP_DETAIL_TYPE_TRAITS_HPP

// Internal header — classifies C++ types for the push/extract dispatch.
//
// Several class types are *values* to Lua, not bound classes: std::string and
// friends map to Lua strings, std::optional<T> to "T or nil", std::tuple /
// std::pair to multiple values. Only what is left — a class with no Lua value
// mapping — lives in Lua as userdata under Metatable<T>. Keeping that decision
// in one trait stops "is a class" from silently meaning "is userdata".

#include "../Basics.hpp"
#include "../Type.hpp"

#include <cstddef>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace Lua {

class Generic;

namespace detail {

template <typename T>
using remove_cvref_t = std::remove_cv_t<std::remove_reference_t<T>>;

template <typename T> struct is_optional : std::false_type {};
template <typename T> struct is_optional<std::optional<T>> : std::true_type {};
template <typename T>
inline constexpr bool is_optional_v = is_optional<remove_cvref_t<T>>::value;

template <typename T> struct is_tuple_like : std::false_type {};
template <typename... Ts> struct is_tuple_like<std::tuple<Ts...>> : std::true_type {};
template <typename A, typename B> struct is_tuple_like<std::pair<A, B>> : std::true_type {};
template <typename T>
inline constexpr bool is_tuple_like_v = is_tuple_like<remove_cvref_t<T>>::value;

/// A class type that lives in Lua as userdata with Metatable<T>.
template <typename T>
inline constexpr bool is_bound_class_v =
	std::is_class_v<remove_cvref_t<T>> &&
	Basics::getTypeFor<remove_cvref_t<T>>() == Type::None &&
	!is_optional_v<T> &&
	!is_tuple_like_v<T> &&
	!std::is_same_v<remove_cvref_t<T>, Generic>;

/// Number of Lua values a C++ result occupies on the stack.
template <typename T>
constexpr int resultCount() noexcept {
	if constexpr (std::is_void_v<T>) {
		return 0;
	} else if constexpr (is_tuple_like_v<T>) {
		return static_cast<int>(std::tuple_size_v<remove_cvref_t<T>>);
	} else {
		return 1;
	}
}

template <typename T>
struct contains_tuple : std::false_type {};
template <typename... Ts>
struct contains_tuple<std::tuple<Ts...>>
	: std::bool_constant<(is_tuple_like_v<Ts> || ...)> {};
template <typename A, typename B>
struct contains_tuple<std::pair<A, B>>
	: std::bool_constant<is_tuple_like_v<A> || is_tuple_like_v<B>> {};

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_TYPE_TRAITS_HPP
