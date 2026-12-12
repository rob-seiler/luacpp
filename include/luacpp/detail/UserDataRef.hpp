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

// Pushes a reference userdata for @p object carrying the metatable
// @p metatableName (if registered) and anchoring the value at @p anchorIndex
// as its user value. Defined in src/UserDataRef.cpp.
void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const char* metatableName, int anchorIndex);

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_USERDATA_REF_HPP
