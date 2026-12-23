#ifndef LUAEMBED_DETAIL_PUSH_RESULT_HPP
#define LUAEMBED_DETAIL_PUSH_RESULT_HPP

// Internal header — pulled in via <luaembed/Metatable.hpp>. Extracted to break
// the State.hpp <-> Metatable.hpp include cycle that MSVC's stricter GMF
// surfaces in C++20 module builds.

#include "../State.hpp"
#include "../Basics.hpp"
#include "../Type.hpp"
#include "TypeTraits.hpp"
#include "UserDataRef.hpp"

#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace Lua {

// Forward declaration; full definition in <luaembed/Metatable.hpp>. The call to
// Metatable<T>::create below is dependent on R, so the lookup happens at
// template instantiation — by which point any user pushing a class type into
// Lua must already have included Metatable.hpp.
template <typename T>
struct Metatable;

namespace detail {

/**
 * @brief Per-call context of a generated trampoline (bound method, property,
 *        free function, operator).
 *
 * Most calls only need the raw lua_State. A full State wrapper costs a
 * registry lookup plus refcounting on every call, so it is built lazily —
 * only when a Metatable<T>::create (which takes State&, and may be specialized
 * by users) actually runs.
 */
class CallState {
public:
	explicit CallState(lua_State* state) noexcept : m_state(state) {}
	CallState(const CallState&) = delete;
	CallState& operator=(const CallState&) = delete;

	lua_State* getState() const noexcept { return m_state; }

	State& wrapper() {
		if (!m_wrapper) m_wrapper.emplace(m_state);
		return *m_wrapper;
	}

private:
	lua_State* m_state;
	std::optional<State> m_wrapper;
};

inline State& wrapperOf(State& state) noexcept { return state; }
inline State& wrapperOf(CallState& call) { return call.wrapper(); }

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
void pushReference(lua_State* state, T* obj, int anchorIndex) {
	pushUserDataReference(state, obj, referenceBlockSize<T>(), typeKey<T>(),
	                      Metatable<T>::metatableName(), anchorIndex);
}

// Shared shape check for both push paths: a tuple element must occupy exactly
// one Lua slot, so tuples cannot nest, and a result's value count must not
// depend on runtime state (std::optional<tuple>).
template <typename R>
constexpr void assertPushable() {
	static_assert(!contains_tuple<remove_cvref_t<R>>::value,
	              "luaembed: nested std::tuple/std::pair and std::optional<tuple> "
	              "results are not supported — each element must map to a single "
	              "Lua value");
	// A C function is guaranteed LUA_MINSTACK (20) free slots; pushing a
	// reference briefly needs two more. Stay well inside that without a
	// runtime lua_checkstack on every call.
	static_assert(resultCount<R>() <= 16,
	              "luaembed: at most 16 return values per call");
}

/**
 * @brief Push a C++ value onto the Lua stack; returns the number of Lua
 *        values pushed.
 *
 * Dispatch:
 *   - Primitive (number, bool, string): pushed directly.
 *   - std::optional<T>: nil when empty, otherwise T as below.
 *   - std::tuple / std::pair: each element pushed in order (multiple return
 *     values); returns the element count.
 *   - Bound class by value / rvalue: wrapped as userdata via
 *     Metatable<Clean>::create, moving the value into the userdata.
 *   - Bound class by reference (T&, const T&): copied into a freshly
 *     constructed userdata. Forwarding ensures the source is copied, never
 *     moved-from.
 *   - Bound class pointer (T*): dereferenced and copied into a userdata, same
 *     as the reference case. nullptr becomes Lua nil.
 *
 * This is the path for results with no Lua-side owner to anchor to (free and
 * static functions): a copy is the only handle that cannot dangle. Bound
 * methods use pushResultAnchored instead, which aliases.
 */
template <typename R, typename Ctx>
int pushResult(Ctx& state, R&& result) {
	using Clean = remove_cvref_t<R>;
	assertPushable<R>();

	if constexpr (is_tuple_like_v<Clean>) {
		std::apply([&state](auto&&... element) {
			(pushResult(state, std::forward<decltype(element)>(element)), ...);
		}, std::forward<R>(result));
		return resultCount<Clean>();
	} else if constexpr (is_optional_v<Clean>) {
		if (!result) {
			Basics::pushNil(state.getState());
			return 1;
		}
		return pushResult(state, *std::forward<R>(result));
	} else if constexpr (std::is_pointer_v<Clean> &&
	                     is_bound_class_v<std::remove_pointer_t<Clean>>) {
		using Pointee = std::remove_cv_t<std::remove_pointer_t<Clean>>;
		if (result == nullptr) {
			Basics::pushNil(state.getState());
		} else {
			Metatable<Pointee>::create(wrapperOf(state), *result);
		}
		return 1;
	} else if constexpr (is_bound_class_v<Clean>) {
		Metatable<Clean>::create(wrapperOf(state), std::forward<R>(result));
		return 1;
	} else if constexpr (is_shared_ptr_v<Clean>) {
		// Inside a Lua call: a Lua error, not the C++ exception Stack::push
		// throws for host-side pushes.
		if (!Stack<Clean>::ownsObject(result)) raiseNotOwning(state.getState());
		Stack<Clean>::push(state.getState(), result);
		return 1;
	} else if constexpr (is_unique_ptr_v<Clean>) {
		static_assert(!std::is_lvalue_reference_v<R>,
		              "luaembed: a std::unique_ptr lvalue cannot be handed to Lua from a "
		              "free function (ownership stays in C++); return it by value, or "
		              "return T& / T* instead");
		Stack<Clean>::push(state.getState(), std::move(result));
		return 1;
	} else {
		Stack<std::decay_t<R>>::push(state.getState(), std::forward<R>(result));
		return 1;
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
 *   - std::tuple / std::pair: unwrapped element-wise with the same rules, so
 *     a `std::tuple<Vec&, int>` yields a reference and a number.
 *   - std::optional: the contained value is always copied (a reference could
 *     outlive it, see below); a contained pointer is still a reference.
 *   - Everything else (values, rvalues, primitives): same as pushResult.
 *
 * Returns the number of Lua values pushed.
 *
 * The anchor covers the common case of a method returning one of its own
 * members (or `*this`). A method returning a reference to an object that
 * `self` does not keep alive has the same lifetime contract as in C++.
 */
template <typename R, typename Ctx>
int pushResultAnchored(Ctx& state, R&& result, int anchorIndex) {
	using Clean = remove_cvref_t<R>;
	assertPushable<R>();

	if constexpr (is_tuple_like_v<Clean>) {
		std::apply([&state, anchorIndex](auto&&... element) {
			(pushResultAnchored(state, std::forward<decltype(element)>(element), anchorIndex), ...);
		}, std::forward<R>(result));
		return resultCount<Clean>();
	} else if constexpr (is_optional_v<Clean>) {
		if (!result) {
			Basics::pushNil(state.getState());
			return 1;
		}
		// The contained value is copied, never referenced: the anchor keeps
		// `self` alive but not the optional's contents — a later reset()
		// (e.g. `obj.opt = nil` from Lua) would destroy what a reference
		// points at. A contained pointer or reference_wrapper is not owned by
		// the optional, so it keeps reference semantics (anchored to self).
		if constexpr (std::is_pointer_v<typename Clean::value_type> ||
		              is_reference_wrapper_v<typename Clean::value_type>) {
			return pushResultAnchored(state, *result, anchorIndex);
		} else {
			return pushResult(state, *std::forward<R>(result));
		}
	} else if constexpr (std::is_pointer_v<Clean> &&
	                     is_bound_class_v<std::remove_pointer_t<Clean>>) {
		using Pointee = std::remove_cv_t<std::remove_pointer_t<Clean>>;
		if (result == nullptr) {
			Basics::pushNil(state.getState());
		} else {
			pushReference<Pointee>(
				state.getState(), const_cast<Pointee*>(result), anchorIndex);
		}
		return 1;
	} else if constexpr (is_reference_wrapper_v<Clean>) {
		// Explicit reference from a method/property: anchored like T&.
		using Pointee = std::remove_cv_t<typename Clean::type>;
		pushReference<Pointee>(state.getState(), const_cast<Pointee*>(&result.get()), anchorIndex);
		return 1;
	} else if constexpr (std::is_lvalue_reference_v<R> && is_unique_ptr_v<Clean>) {
		// A unique_ptr member (or a reference to one): ownership stays with
		// `self`, Lua gets a reference to the pointee anchored to `self`.
		using Pointee = std::remove_cv_t<typename Clean::element_type>;
		if (!result) {
			Basics::pushNil(state.getState());
		} else {
			pushReference<Pointee>(state.getState(), const_cast<Pointee*>(result.get()), anchorIndex);
		}
		return 1;
	} else if constexpr (std::is_lvalue_reference_v<R> && is_bound_class_v<Clean>) {
		pushReference<Clean>(
			state.getState(), const_cast<Clean*>(std::addressof(result)), anchorIndex);
		return 1;
	} else {
		return pushResult(state, std::forward<R>(result));
	}
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_PUSH_RESULT_HPP
