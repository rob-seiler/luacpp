#ifndef LUACPP_DETAIL_ARGUMENT_EXTRACTOR_HPP
#define LUACPP_DETAIL_ARGUMENT_EXTRACTOR_HPP

#include "../State.hpp"
#include "../Metatable.hpp"
#include "../Basics.hpp"
#include "TypeTraits.hpp"

#include <optional>
#include <type_traits>

namespace Lua {
namespace detail {

// Extraction for Lua value types: numbers, booleans, strings, pointers,
// std::optional of those. Returns the value by value (decayed) so that
// parameters declared as `const std::string&` or `std::string_view` bind to a
// temporary that lives until the end of the call expression.
template <typename Arg, typename Enable = void>
struct ArgumentExtractor {
	using Value = remove_cvref_t<Arg>;
	static Value extract(State& state, int index) {
		return Stack<Value>::get(state.getState(), index);
	}
};

// Extraction for bound class arguments (T, T&, const T&).
//
// The body returns `*ud` — an lvalue reference to the userdata-owned object.
// What happens at the call site depends on `Arg`:
//   - `const T&` / `T&`: the reference binds directly to the userdata storage.
//     No copy, no move; the referenced object lives as long as Lua's GC keeps
//     the userdata.
//   - `T` (by value): the return value is copy-constructed from `*ud`. This
//     requires `T` to be copy-constructible — binding a method that takes a
//     non-copyable class by value will fail to compile here. Use `const T&`
//     or `T*` for non-copyable types.
//   - `T&&` (rvalue ref): would require `std::move(*ud)` to bind. Currently
//     unsupported; such a signature also fails to compile here. Rvalue-ref
//     parameters on bound methods are a deliberate gap — pass by value or
//     `const T&` instead.
//
// Pointer arguments (`T*`) take the primary template path and go through
// `Stack<T*>::get`, which does its own `checkUserData` + cast and returns the
// userdata pointer directly (no copy).
template <typename Arg>
struct ArgumentExtractor<Arg, std::enable_if_t<is_bound_class_v<Arg>>> {
	static Arg extract(State& state, int index) {
		return *checkUserData<remove_cvref_t<Arg>>(state.getState(), index);
	}
};

// Extraction for std::optional<T> (by value or const&): nil or an absent
// argument yields nullopt; anything else is extracted as T with T's own type
// check, so a value of the wrong type still raises instead of silently
// becoming nullopt. Works for bound classes too (the object is copied).
template <typename Arg>
struct ArgumentExtractor<Arg, std::enable_if_t<is_optional_v<Arg>>> {
	using Value = remove_cvref_t<Arg>;
	using Inner = typename Value::value_type;

	static Value extract(State& state, int index) {
		const Type t = Basics::getType(state.getState(), index);
		if (t == Type::Nil || t == Type::None) return std::nullopt;
		return Value(ArgumentExtractor<Inner>::extract(state, index));
	}
};

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_ARGUMENT_EXTRACTOR_HPP
