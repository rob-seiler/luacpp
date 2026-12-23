#ifndef LUAEMBED_STACK_HPP
#define LUAEMBED_STACK_HPP

#include "Basics.hpp"
#include "detail/Convert.hpp"
#include "detail/Enum.hpp"
#include "detail/TypeName.hpp"
#include "detail/TypeTraits.hpp"
#include "detail/UserDataRef.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

// Forward declaration for Metatable
template <typename T>
struct Metatable;

namespace detail {

// Lua-facing name of an unbound enum in error messages: the qualified C++ name.
template <typename E>
const char* enumFallbackName() noexcept {
	return metatableNameFor<E>() + MetatableNamePrefix.size();
}

// Values of E's underlying type, so a Lua integer never truncates silently
// (300 into a uint8_t-based enum). 64-bit types take every Lua integer.
template <typename E>
constexpr EnumRange enumRange() noexcept {
	return integerRange<std::underlying_type_t<E>>();
}

// Marker trait: detects whether <luaembed/Metatable.hpp> is included at the
// point where Stack<T*> is instantiated for a class type. The primary
// template is `false`; Metatable.hpp adds a partial specialization that
// matches once Metatable<T> is fully defined. The static_assert in
// Stack<T*>::get below uses this to produce a precise diagnostic instead
// of an "incomplete type" cascade when the user forgets the include.
template <typename T, typename = void>
struct metatable_visible : std::false_type {};

} // namespace detail

template <typename T>
struct Stack {
	static void push(lua_State* state, T value) {
		if constexpr (std::is_same_v<T, bool>) {
			Basics::pushBoolean(state, value);
		} else if constexpr (std::is_floating_point_v<T>) {
			Basics::pushNumber(state, value);
		} else if constexpr (std::is_integral_v<T>) {
			Basics::pushInteger(state, value);
		} else if constexpr (std::is_enum_v<T>) {
			Basics::pushInteger(state, static_cast<int64_t>(
				static_cast<std::underlying_type_t<T>>(value)));
		} else if constexpr (std::is_same_v<T, const char*>) {
			Basics::pushString(state, value);
		} else if constexpr (std::is_same_v<T, std::string_view>) {
			Basics::pushString(state, value.data(), value.length());
		} else if constexpr (std::is_same_v<T, std::string>) {
			Basics::pushString(state, value.c_str(), value.length());
		} else if constexpr (std::is_same_v<T, Basics::NativeFunction>) {
			Basics::pushCFunction(state, value);
		} else if constexpr (std::is_pointer_v<T>) {
			Basics::pushLightUserData(state, value);
		} else {
			static_assert(sizeof(T) != sizeof(T), "Unsupported type");
		}
	}

	// Callback context: a value that does not convert raises a Lua error
	// (see detail/Convert.hpp): no string <-> number coercion, integers only
	// from exact integer values in T's range, bool only from a boolean (no
	// Lua truthiness: 0 and "" are not booleans).
	static T get(lua_State* state, int index) {
		if constexpr (std::is_same_v<T, const char*>) {
			return detail::checkString(state, index, nullptr);
		} else if constexpr (std::is_same_v<T, std::string_view>) {
			size_t len = 0;
			const char* str = detail::checkString(state, index, &len);
			return std::string_view(str, len);
		} else if constexpr (std::is_same_v<T, std::string>) {
			size_t len = 0;
			const char* str = detail::checkString(state, index, &len);
			return std::string(str, len);
		} else if constexpr (std::is_pointer_v<T>) {
			using PointeeType = std::remove_cv_t<std::remove_pointer_t<T>>;
			// For class types, use type-safe checkUserData
			if constexpr (std::is_class_v<PointeeType>) {
				static_assert(detail::metatable_visible<PointeeType>::value,
					"Stack<T*>::get for a class type reads a bound object and requires "
					"<luaembed/Metatable.hpp> (or <luaembed/Bind.hpp>). A raw pointer "
					"pushed as light userdata reads back as void*.");
				return detail::checkUserDataAs<PointeeType>(
					state, index, Metatable<PointeeType>::metatableName());
			} else {
				// For non-class pointers (e.g., void*), use asUserData
				return static_cast<T>(Basics::asUserData(state, index));
			}
		} else if constexpr (std::is_same_v<T, bool>) {
			return detail::checkBoolean(state, index);
		} else if constexpr (std::is_floating_point_v<T>) {
			return static_cast<T>(detail::checkNumber(state, index, detail::floatLimit<T>()));
		} else if constexpr (std::is_integral_v<T>) {
			return static_cast<T>(detail::checkInteger(state, index, detail::integerRange<T>()));
		} else if constexpr (std::is_enum_v<T>) {
			// An integer, and one of the bound values if the enum is bound
			// with value checking (Bind::enumeration); raises otherwise.
			return static_cast<T>(static_cast<std::underlying_type_t<T>>(
				detail::checkEnumValue(state, index, detail::typeKey<T>(),
				                       detail::enumFallbackName<T>(), detail::enumRange<T>())));
		} else {
			static_assert(sizeof(T) != sizeof(T), "Unsupported type");
		}
	}

	/**
	 * @brief Non-throwing read. Returns nullopt when the value at @p index
	 *        does not match T:
	 *          - class pointer T*: full userdata with a different (or no)
	 *            metatable name yields nullopt
	 *          - non-class pointer T* (void*, int*, …): anything other than
	 *            Lua light userdata yields nullopt — full userdata is opaque
	 *            without a metatable to identify the pointee type, so we
	 *            refuse to misrepresent it as T*
	 *          - value types: exact Lua-type match required (no number<->
	 *            string coercion); integers need an exact integer value in
	 *            T's range, floats a magnitude T can hold
	 *
	 * Use at C++/host boundaries (readVariable) where a mismatch must be a
	 * query result. get() is for callback context, where a mismatch should
	 * raise a Lua error to the enclosing pcall.
	 */
	static std::optional<T> tryGet(lua_State* state, int index) {
		if constexpr (std::is_same_v<T, const char*> || std::is_same_v<T, std::string_view> ||
		              std::is_same_v<T, std::string>) {
			// Before the pointer branch: const char* is a string, not light userdata.
			if (Basics::getType(state, index) != Type::String) return std::nullopt;
			return get(state, index);
		} else if constexpr (std::is_enum_v<T>) {
			std::int64_t value = 0;
			if (!detail::testEnumValue(state, index, detail::typeKey<T>(),
			                           detail::enumRange<T>(), value)) {
				return std::nullopt;
			}
			return static_cast<T>(static_cast<std::underlying_type_t<T>>(value));
		} else if constexpr (std::is_pointer_v<T>) {
			using PointeeType = std::remove_cv_t<std::remove_pointer_t<T>>;
			if constexpr (std::is_class_v<PointeeType>) {
				static_assert(detail::metatable_visible<PointeeType>::value,
					"Stack<T*>::tryGet for a class type reads a bound object and requires "
					"<luaembed/Metatable.hpp> (or <luaembed/Bind.hpp>). A raw pointer "
					"pushed as light userdata reads back as void*.");
				T obj = detail::testUserDataAs<PointeeType>(
					state, index, Metatable<PointeeType>::metatableName());
				if (obj == nullptr) return std::nullopt;
				return obj;
			} else {
				// Non-class pointers — only accept light userdata. Full
				// userdata has a metatable we have no way to verify here, so
				// returning its raw pointer would silently violate the
				// "wrong type → nullopt" contract this method advertises.
				if (Basics::getType(state, index) != Type::LightUserData) {
					return std::nullopt;
				}
				return static_cast<T>(Basics::asUserData(state, index));
			}
		} else if constexpr (std::is_floating_point_v<T>) {
			double value = 0;
			if (!detail::testNumber(state, index, detail::floatLimit<T>(), value)) return std::nullopt;
			return static_cast<T>(value);
		} else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
			std::int64_t value = 0;
			if (!detail::testInteger(state, index, detail::integerRange<T>(), value)) return std::nullopt;
			return static_cast<T>(value);
		} else {
			// Value types: require an exact Lua-type match before extracting,
			// so we don't lean on Lua's implicit number<->string coercion.
			if (Basics::getTypeFor<T>() != Basics::getType(state, index)) {
				return std::nullopt;
			}
			return get(state, index);
		}
	}
};

/**
 * @brief std::optional<T> maps to "T or nil".
 *
 * push: nullopt becomes nil, otherwise T is pushed as usual.
 * get:  nil or an absent argument (none) yields nullopt, otherwise Stack<T>::get.
 * tryGet: nil/none is a successful read (engaged outer optional holding
 *         nullopt); a value of the wrong type is a mismatch (outer nullopt).
 */
template <typename T>
struct Stack<std::optional<T>> {
	static void push(lua_State* state, const std::optional<T>& value) {
		if (value) {
			Stack<T>::push(state, *value);
		} else {
			Basics::pushNil(state);
		}
	}

	static std::optional<T> get(lua_State* state, int index) {
		if (isNilOrNone(state, index)) return std::nullopt;
		return Stack<T>::get(state, index);
	}

	static std::optional<std::optional<T>> tryGet(lua_State* state, int index) {
		if (isNilOrNone(state, index)) {
			return std::optional<std::optional<T>>(std::in_place, std::nullopt);
		}
		std::optional<T> inner = Stack<T>::tryGet(state, index);
		if (!inner) return std::nullopt;
		return std::optional<std::optional<T>>(std::in_place, std::move(inner));
	}

private:
	static bool isNilOrNone(lua_State* state, int index) {
		const Type t = Basics::getType(state, index);
		return t == Type::Nil || t == Type::None;
	}
};

namespace detail {
template <typename> inline constexpr bool dependent_false_v = false;

inline bool isNilOrNone(lua_State* state, int index) {
	const Type t = Basics::getType(state, index);
	return t == Type::Nil || t == Type::None;
}
} // namespace detail

/**
 * @brief std::shared_ptr<T> of a bound class T: shared ownership with Lua.
 *
 * push: nullptr becomes nil; otherwise Lua gets a reference to the object and
 *       keeps a share of ownership until it collects the value. Pushing the
 *       same object again yields the same Lua value while it is alive.
 * get:  nil yields an empty shared_ptr. Otherwise a T (or a class derived from
 *       T) that is shared-owned, i.e. was pushed as a shared_ptr/unique_ptr or
 *       created by binding.sharedConstructor; the result shares the original
 *       control block. Any other T (created by binding.constructor, or a
 *       reference into another object) raises.
 *
 * A shared_ptr must own its object: a non-null shared_ptr with an empty
 * control block (aliasing constructor with an empty owner) keeps nothing
 * alive and is rejected — push throws std::invalid_argument; a bound function
 * returning one raises a Lua error. Use std::reference_wrapper (std::ref) for
 * a non-owning reference. A shared_ptr with a
 * no-op deleter cannot be detected and carries no lifetime guarantee either.
 *
 * Only the reference count is thread-safe, not T itself, and a Lua state must
 * be used from one thread at a time. When Lua holds the last share, ~T runs in
 * Lua's garbage collector on the thread using the state.
 */
template <typename T>
struct Stack<std::shared_ptr<T>> {
	using Class = std::remove_cv_t<T>;

	static void push(lua_State* state, const std::shared_ptr<T>& value) {
		assertBound();
		if (!value) {
			Basics::pushNil(state);
			return;
		}
		if (!ownsObject(value)) {
			throw std::invalid_argument(
				"luaembed: std::shared_ptr does not own its object (empty control "
				"block); pass std::ref(object) for a non-owning reference");
		}
		std::shared_ptr<Class> object = std::const_pointer_cast<Class>(value);
		Class* raw = object.get();
		detail::pushSharedReference(state, raw, std::shared_ptr<void>(std::move(object)),
		                            detail::referenceBlockSize<Class>(),
		                            detail::typeKey<Class>(), Metatable<Class>::metatableName());
	}

	static std::shared_ptr<T> get(lua_State* state, int index) {
		assertBound();
		if (detail::isNilOrNone(state, index)) return nullptr;
		const char* name = Metatable<Class>::metatableName();
		Class* object = detail::checkUserDataAs<Class>(state, index, name);
		std::shared_ptr<void> owner = detail::sharedOwnerAt(state, index);
		if (!owner) detail::raiseNotShared(state, index, name);
		return std::shared_ptr<T>(owner, object);
	}

	static std::optional<std::shared_ptr<T>> tryGet(lua_State* state, int index) {
		assertBound();
		if (detail::isNilOrNone(state, index)) return std::shared_ptr<T>();
		Class* object = detail::testUserDataAs<Class>(
			state, index, Metatable<Class>::metatableName());
		if (object == nullptr) return std::nullopt;
		std::shared_ptr<void> owner = detail::sharedOwnerAt(state, index);
		if (!owner) return std::nullopt;
		return std::shared_ptr<T>(owner, object);
	}

	/// False for a non-null shared_ptr that owns nothing (empty control block).
	static bool ownsObject(const std::shared_ptr<T>& value) noexcept {
		return !value || value.use_count() > 0;
	}

private:
	static constexpr void assertBound() {
		static_assert(detail::is_bound_class_v<Class>,
		              "luaembed: std::shared_ptr<T> needs a bound class T");
		static_assert(detail::metatable_visible<Class>::value,
		              "luaembed: std::shared_ptr<T> requires <luaembed/Metatable.hpp>");
	}
};

/**
 * @brief std::weak_ptr<T> as a parameter / read: taken from a shared-owned
 *        value like std::shared_ptr<T> (nil yields an empty weak_ptr). Lua
 *        itself keeps its share; the weak_ptr expires once every owner,
 *        Lua included, has let go. Pushing a weak_ptr is not supported.
 */
template <typename T>
struct Stack<std::weak_ptr<T>> {
	template <typename U = T>
	static void push(lua_State*, const std::weak_ptr<U>&) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: pushing std::weak_ptr is not supported; push lock() "
		              "(a std::shared_ptr) instead");
	}
	static std::weak_ptr<T> get(lua_State* state, int index) {
		return Stack<std::shared_ptr<T>>::get(state, index);
	}
	static std::optional<std::weak_ptr<T>> tryGet(lua_State* state, int index) {
		auto shared = Stack<std::shared_ptr<T>>::tryGet(state, index);
		if (!shared) return std::nullopt;
		return std::weak_ptr<T>(*shared);
	}
};

/**
 * @brief std::unique_ptr<T, D> as a result / write: Lua takes ownership (the
 *        object is shared-owned from then on, deleter included, so it can be
 *        handed back to C++ as std::shared_ptr<T>). Taking a unique_ptr back
 *        from Lua is not supported — use T&, T* or std::shared_ptr<T>.
 */
template <typename T, typename D>
struct Stack<std::unique_ptr<T, D>> {
	static void push(lua_State* state, std::unique_ptr<T, D> value) {
		Stack<std::shared_ptr<T>>::push(state, std::shared_ptr<T>(std::move(value)));
	}
	template <typename U = T>
	static std::unique_ptr<U, D> get(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: a std::unique_ptr parameter would take ownership away "
		              "from Lua, which is not supported; take T&, T* or std::shared_ptr<T>");
		return nullptr;
	}
	template <typename U = T>
	static std::optional<std::unique_ptr<U, D>> tryGet(lua_State* state, int index) {
		return get<U>(state, index);
	}
};

/**
 * @brief std::reference_wrapper<T> of a bound class T: an explicit
 *        non-owning reference.
 *
 * push: Lua gets a reference to the object (writes go through to it) that
 *       keeps nothing alive — the caller guarantees the object outlives every
 *       Lua use. The way to hand a global or long-lived object to Lua by
 *       reference from a free function or variables.write (a plain T& / T*
 *       result of a free function is copied). From a bound method or property
 *       the reference is additionally anchored to `self`, like T&.
 * get:  any T (or derived) value; the wrapper refers to the Lua-side object.
 *       Lua has no const: a reference_wrapper<const T> is writable from Lua.
 */
template <typename T>
struct Stack<std::reference_wrapper<T>> {
	using Class = std::remove_cv_t<T>;

	static void push(lua_State* state, std::reference_wrapper<T> value) {
		assertBound();
		detail::pushUserDataReference(state, const_cast<Class*>(&value.get()),
		                              detail::referenceBlockSize<Class>(), detail::typeKey<Class>(),
		                              Metatable<Class>::metatableName(), detail::kNoAnchor);
	}

	static std::reference_wrapper<T> get(lua_State* state, int index) {
		assertBound();
		return std::ref(*static_cast<T*>(detail::checkUserDataAs<Class>(
			state, index, Metatable<Class>::metatableName())));
	}

	static std::optional<std::reference_wrapper<T>> tryGet(lua_State* state, int index) {
		assertBound();
		Class* object = detail::testUserDataAs<Class>(state, index, Metatable<Class>::metatableName());
		if (object == nullptr) return std::nullopt;
		return std::ref(*static_cast<T*>(object));
	}

private:
	static constexpr void assertBound() {
		static_assert(detail::is_bound_class_v<Class>,
		              "luaembed: std::reference_wrapper<T> needs a bound class T");
		static_assert(detail::metatable_visible<Class>::value,
		              "luaembed: std::reference_wrapper<T> requires <luaembed/Metatable.hpp>");
	}
};

// Specialization for const std::string&
template <>
struct Stack<const std::string&> {
	static void push(lua_State* state, const std::string& value);
};

// Specialization for Generic
class Generic;
template <>
struct Stack<Generic> {
	static void push(lua_State* state, Generic value);
};

//convenience functions for template deduction
template <typename T>
void pushToStack(lua_State* state, T value) {
	Stack<T>::push(state, value);
}

template <typename T>
T getStackValue(lua_State* state, int index) {
	return Stack<T>::get(state, index);
}

} // namespace Lua

#endif // LUAEMBED_STACK_HPP
