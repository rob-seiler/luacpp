#ifndef LUACPP_DETAIL_USERDATA_REF_HPP
#define LUACPP_DETAIL_USERDATA_REF_HPP

// Internal header — two layouts share one metatable per bound class T:
//
//   owned      block of exactly sizeof(T) bytes holding the T itself
//              (State::createUserData / Metatable<T>::create). __gc runs ~T.
//   reference  block holding a single T* to an object owned elsewhere, plus
//              one user value that anchors the owner (the parent userdata),
//              so the owner cannot be collected while the reference lives.
//              __gc does nothing — the reference owns nothing.
//
// The layouts are told apart by block size: referenceBlockSize<T>() is chosen
// so that it never equals sizeof(T). That keeps the owned layout identical to
// a plain placement-new userdata — code that reads createUserData'd objects
// through a raw void* keeps working — and costs one lua_rawlen per typed
// access instead of an extra indirection or a second metatable.

#include "../Basics.hpp"

#include <cstddef>

struct lua_State;

namespace Lua {
namespace detail {

template <typename T>
constexpr std::size_t referenceBlockSize() noexcept {
	return sizeof(T) == sizeof(void*) ? 2 * sizeof(void*) : sizeof(void*);
}

// Resolves a userdata block (already type-checked against T's metatable) to
// the T it denotes, for both layouts. nullptr passes through.
template <typename T>
T* resolveUserData(lua_State* state, int index, void* block) noexcept {
	if (block == nullptr) return nullptr;
	if (Basics::userDataSize(state, index) == sizeof(T)) {
		return static_cast<T*>(block);
	}
	return *static_cast<T**>(block);
}

// True if the userdata at @p index owns its T (owned layout).
template <typename T>
bool ownsObject(lua_State* state, int index) noexcept {
	return Basics::userDataSize(state, index) == sizeof(T);
}

// ---------------------------------------------------------------------------
// Inheritance: converting a userdata of a derived class to a base pointer.
// ---------------------------------------------------------------------------
// A derived metatable (Bind::base<Derived, Base>) carries
//   __luacpp_resolve  light C function: block -> Derived* (both layouts)
//   __luacpp_bases    { [base metatable name] = light C function Derived* -> Base* }
// castUserDataTo walks that graph (depth-first, transitively) from the value's
// own metatable to @p targetName. The exact-type match is checked first by the
// callers below, so this only runs for inherited access.

using ResolveFn = void* (*)(lua_State*, int, void*);
using UpcastFn  = void* (*)(void*);

template <typename T>
void* resolveErased(lua_State* state, int index, void* block) noexcept {
	return resolveUserData<T>(state, index, block);
}

template <typename Derived, typename Base>
void* upcastErased(void* derived) noexcept {
	return static_cast<Base*>(static_cast<Derived*>(derived));
}

// Returns the value at @p index converted to the class registered under
// @p targetName via declared base relationships, or nullptr if it is not a
// userdata of a class derived from it. A conversion that reaches the target
// through two different subobjects (non-virtual diamond) is ambiguous: it
// yields nullptr, or raises a Lua argument error when @p raiseIfAmbiguous.
// Defined in src/UserDataRef.cpp.
void* castUserDataTo(lua_State* state, int index, const char* targetName,
                     bool raiseIfAmbiguous);

/// Non-raising typed access: exact type or a registered derived type.
template <typename T>
T* testUserDataAs(lua_State* state, int index, const char* metatableName) {
	if (void* block = Basics::testUserData(state, index, metatableName)) {
		return resolveUserData<T>(state, index, block);
	}
	return static_cast<T*>(castUserDataTo(state, index, metatableName, false));
}

/// Raising typed access: like testUserDataAs, but a mismatch raises Lua's
/// standard "bad argument (X expected, got Y)" error, and an ambiguous base
/// conversion raises a dedicated message.
template <typename T>
T* checkUserDataAs(lua_State* state, int index, const char* metatableName) {
	if (void* block = Basics::testUserData(state, index, metatableName)) {
		return resolveUserData<T>(state, index, block);
	}
	if (void* obj = castUserDataTo(state, index, metatableName, true)) {
		return static_cast<T*>(obj);
	}
	// Not a T and not derived from one: let luaL_checkudata raise its
	// standard error message. It never returns here.
	Basics::checkUserData(state, index, metatableName);
	return nullptr;
}

// Pushes a reference userdata for @p object carrying the metatable
// @p metatableName (if registered) and anchoring the value at @p anchorIndex
// as its user value. Defined in src/UserDataRef.cpp.
void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const char* metatableName, int anchorIndex);

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_USERDATA_REF_HPP
