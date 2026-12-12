#ifndef LUACPP_DETAIL_PUSH_RESULT_HPP
#define LUACPP_DETAIL_PUSH_RESULT_HPP

// Internal header — pulled in via <luacpp/Metatable.hpp>. Extracted to break
// the State.hpp <-> Metatable.hpp include cycle that MSVC's stricter GMF
// surfaces in C++20 module builds.

#include "../State.hpp"
#include "../Basics.hpp"
#include "../Type.hpp"
#include "UserDataRef.hpp"

#include <memory>
#include <type_traits>
#include <utility>

namespace Lua {

// Forward declaration; full definition in <luacpp/Metatable.hpp>. The call to
// Metatable<T>::create below is dependent on R, so the lookup happens at
// template instantiation — by which point any user pushing a class type into
// Lua must already have included Metatable.hpp.
template <typename T>
struct Metatable;

namespace detail {

/**
 * @brief Push a non-owning reference to @p obj (an object living elsewhere,
 *        e.g. a member of another userdata). The value at @p anchorIndex
 *        (typically the owning userdata) is kept alive for as long as the
 *        reference is reachable from Lua.
 *
 * Mutations through the reference reach @p obj. Lua has no const, so a
 * reference to a const object is writable from Lua. Needs only
 * Metatable<T>::metatableName(), so user specializations of Metatable<T> keep
 * working unchanged.
 */
template <typename T>
void pushReference(State& state, T* obj, int anchorIndex) {
	pushUserDataReference(state.getState(), obj, referenceBlockSize<T>(),
	                      Metatable<T>::metatableName(), anchorIndex);
}

/**
 * @brief Push a C++ value onto the Lua stack.
 *
 * Dispatch:
 *   - Primitive (number, bool, string): pushed directly.
 *   - Class type by value / rvalue: wrapped as userdata via
 *     Metatable<Clean>::create, moving the value into the userdata.
 *   - Class type by reference (T&, const T&): copied into a freshly
 *     constructed userdata. Forwarding ensures the source is copied, never
 *     moved-from.
 *   - Class pointer (T*): dereferenced and copied into a userdata, same as
 *     the reference case. nullptr becomes Lua nil.
 *
 * This is the path for results with no Lua-side owner to anchor to (free and
 * static functions): a copy is the only handle that cannot dangle. Bound
 * methods use pushResultAnchored instead, which aliases.
 */
template <typename R>
void pushResult(State& state, R&& result) {
	using Clean = std::remove_cv_t<std::remove_reference_t<R>>;

	if constexpr (std::is_pointer_v<Clean> &&
	              std::is_class_v<std::remove_pointer_t<Clean>>) {
		using Pointee = std::remove_cv_t<std::remove_pointer_t<Clean>>;
		if (result == nullptr) {
			Basics::pushNil(state.getState());
		} else {
			Metatable<Pointee>::create(state, *result);
		}
	} else if constexpr (Basics::getTypeFor<Clean>() == Type::None) {
		Metatable<Clean>::create(state, std::forward<R>(result));
	} else {
		state.pushToStack(std::forward<R>(result));
	}
}

/**
 * @brief Push a bound method's result, aliasing instead of copying where the
 *        result refers to an existing object.
 *
 *   - Class lvalue reference (T&, const T&) and class pointer (T*): pushed as
 *     a reference userdata (pushReference) that anchors the value
 *     at @p anchorIndex — the method's `self` — so `self` outlives the
 *     reference. Mutations through the reference reach the C++ object.
 *     nullptr becomes Lua nil.
 *   - Everything else (values, rvalues, primitives): same as pushResult.
 *
 * The anchor covers the common case of a method returning one of its own
 * members (or `*this`). A method returning a reference to an object that
 * `self` does not keep alive has the same lifetime contract as in C++.
 */
template <typename R>
void pushResultAnchored(State& state, R&& result, int anchorIndex) {
	using Clean = std::remove_cv_t<std::remove_reference_t<R>>;

	if constexpr (std::is_pointer_v<Clean> &&
	              std::is_class_v<std::remove_pointer_t<Clean>>) {
		using Pointee = std::remove_cv_t<std::remove_pointer_t<Clean>>;
		if (result == nullptr) {
			Basics::pushNil(state.getState());
		} else {
			pushReference<Pointee>(
				state, const_cast<Pointee*>(result), anchorIndex);
		}
	} else if constexpr (std::is_lvalue_reference_v<R> &&
	                     Basics::getTypeFor<Clean>() == Type::None) {
		pushReference<Clean>(
			state, const_cast<Clean*>(std::addressof(result)), anchorIndex);
	} else {
		pushResult(state, std::forward<R>(result));
	}
}

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_PUSH_RESULT_HPP
