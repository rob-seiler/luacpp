#ifndef LUAEMBED_DETAIL_CREATEOBJECT_HPP
#define LUAEMBED_DETAIL_CREATEOBJECT_HPP

// Internal header: constructing a C++ object inside a Lua userdata.

#include "../Basics.hpp"
#include "../StackGuard.hpp"
#include "TypeName.hpp"
#include "UserDataRef.hpp"

#include <new>
#include <utility>

struct lua_State;

namespace Lua {
namespace detail {

/// Constructs a T in a new userdata without metatable, left on the stack.
template <typename T, typename... Args>
T* constructUserData(lua_State* state, Args&&... args) {
	// Lua aligns userdata memory only for LUAI_MAXALIGN (lua_Number,
	// double, void*, lua_Integer, long): 8 bytes, less than
	// std::max_align_t on most 64-bit ABIs. Placement new of a more
	// strictly aligned T there would be misaligned.
	union LuaMaxAlign { double n; void* p; long long i; long l; };
	static_assert(alignof(T) <= alignof(LuaMaxAlign),
	              "luaembed: over-aligned types (alignment beyond Lua's userdata alignment, 8 bytes) "
	              "cannot live in a Lua userdata by value; bind them through "
	              "std::shared_ptr<T> (or std::unique_ptr<T>) instead");
	void* userData = Basics::allocateUserData(state, sizeof(T));
	StackGuard guard(state); // T's constructor throws: drop the empty userdata
	T* obj = new (userData) T(std::forward<Args>(args)...);
	guard.release();
	return obj;
}

/// Constructs a T in a new userdata with its metatable, left on the stack.
/// Throws std::logic_error, stack unchanged, if T is not registered.
template <typename T, typename... Args>
T* createObject(lua_State* state, Args&&... args) {
	// Metatable first: an object that exists has its __gc (#73).
	pushMetatableForNew(state, typeKey<T>(), metatableName<T>());
	StackGuard guard(state); // T's constructor throws: drop the metatable
	T* obj = constructUserData<T>(state, std::forward<Args>(args)...);
	guard.release();
	attachPushedMetatable(state);
	return obj;
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_CREATEOBJECT_HPP
