#ifndef LUAEMBED_DETAIL_TYPE_TRAITS_HPP
#define LUAEMBED_DETAIL_TYPE_TRAITS_HPP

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
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace Lua {

class LuaRef;
class Generic;
template <typename T> class ArrayView;
class AnyArrayView;
class Options;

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

template <typename T> struct is_shared_ptr : std::false_type {};
template <typename T> struct is_shared_ptr<std::shared_ptr<T>> : std::true_type {};
template <typename T>
inline constexpr bool is_shared_ptr_v = is_shared_ptr<remove_cvref_t<T>>::value;

template <typename T> struct is_unique_ptr : std::false_type {};
template <typename T, typename D> struct is_unique_ptr<std::unique_ptr<T, D>> : std::true_type {};
template <typename T>
inline constexpr bool is_unique_ptr_v = is_unique_ptr<remove_cvref_t<T>>::value;

template <typename T> struct is_weak_ptr : std::false_type {};
template <typename T> struct is_weak_ptr<std::weak_ptr<T>> : std::true_type {};
template <typename T>
inline constexpr bool is_weak_ptr_v = is_weak_ptr<remove_cvref_t<T>>::value;

template <typename T> struct is_reference_wrapper : std::false_type {};
template <typename T> struct is_reference_wrapper<std::reference_wrapper<T>> : std::true_type {};
template <typename T>
inline constexpr bool is_reference_wrapper_v = is_reference_wrapper<remove_cvref_t<T>>::value;

/// std::shared_ptr / std::unique_ptr / std::weak_ptr / std::reference_wrapper:
/// handles to a bound class, never bound classes themselves.
template <typename T>
inline constexpr bool is_smart_ptr_v =
	is_shared_ptr_v<T> || is_unique_ptr_v<T> || is_weak_ptr_v<T> ||
	is_reference_wrapper_v<T>;

template <typename T> struct is_std_function : std::false_type {};
template <typename F> struct is_std_function<std::function<F>> : std::true_type {};
template <typename T>
inline constexpr bool is_std_function_v = is_std_function<remove_cvref_t<T>>::value;

template <typename T> struct is_array_view : std::false_type {};
template <typename T> struct is_array_view<ArrayView<T>> : std::true_type {};
template <> struct is_array_view<AnyArrayView> : std::true_type {};
template <typename T>
inline constexpr bool is_array_view_v = is_array_view<remove_cvref_t<T>>::value;

/// A class type that lives in Lua as userdata with Metatable<T>.
template <typename T>
inline constexpr bool is_bound_class_v =
	std::is_class_v<remove_cvref_t<T>> &&
	Basics::getTypeFor<remove_cvref_t<T>>() == Type::None &&
	!std::is_same_v<remove_cvref_t<T>, LuaRef> &&
	!is_optional_v<T> &&
	!is_tuple_like_v<T> &&
	!is_smart_ptr_v<T> &&
	!is_array_view_v<T> &&
	!is_std_function_v<T> &&
	!std::is_same_v<remove_cvref_t<T>, Options> &&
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

// Types that point into Lua-owned string memory instead of owning a copy.
// Valid only while the Lua value stays on the stack — never as a value that
// outlives a pop. Looks through std::optional and tuple/pair elements.
template <typename T>
struct is_borrowed_string
	: std::bool_constant<std::is_same_v<T, std::string_view> ||
	                     std::is_same_v<T, const char*> ||
	                     std::is_same_v<T, char*>> {};
template <typename T>
struct is_borrowed_string<std::optional<T>> : is_borrowed_string<remove_cvref_t<T>> {};
template <typename... Ts>
struct is_borrowed_string<std::tuple<Ts...>>
	: std::bool_constant<(is_borrowed_string<remove_cvref_t<Ts>>::value || ...)> {};
template <typename A, typename B>
struct is_borrowed_string<std::pair<A, B>>
	: std::bool_constant<is_borrowed_string<remove_cvref_t<A>>::value ||
	                     is_borrowed_string<remove_cvref_t<B>>::value> {};
template <typename T>
inline constexpr bool is_borrowed_string_v = is_borrowed_string<remove_cvref_t<T>>::value;

template <typename T>
struct contains_tuple : std::false_type {};
template <typename... Ts>
struct contains_tuple<std::tuple<Ts...>>
	: std::bool_constant<(is_tuple_like_v<Ts> || ...)> {};
template <typename A, typename B>
struct contains_tuple<std::pair<A, B>>
	: std::bool_constant<is_tuple_like_v<A> || is_tuple_like_v<B>> {};
// std::optional<tuple> would push 1 value when empty but N when engaged.
template <typename T>
struct contains_tuple<std::optional<T>> : std::bool_constant<is_tuple_like_v<T>> {};

// Plain values whose push is a single Lua API call and cannot throw a C++
// exception (a Lua memory error is not one: it unwinds through Lua). The host
// call paths skip their StackGuard for these. Pointers are not listed: a
// bound class pointer pushes through Metatable and may throw.
template <typename T>
inline constexpr bool is_nothrow_push_v =
	std::is_arithmetic_v<T> || std::is_enum_v<T> ||
	std::is_same_v<T, const char*> || std::is_same_v<T, std::string_view> ||
	std::is_same_v<T, std::string>;

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_TYPE_TRAITS_HPP
