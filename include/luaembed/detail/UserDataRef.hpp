#ifndef LUAEMBED_DETAIL_USERDATA_REF_HPP
#define LUAEMBED_DETAIL_USERDATA_REF_HPP

// Internal header — two layouts share one metatable per bound class T:
//
//   owned      block of exactly sizeof(T) bytes holding the T itself
//              (State::createObject). __gc runs ~T.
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
#include "../Synchronize.hpp"

#include <cstddef>
#include <memory>
#include <type_traits>

struct lua_State;

namespace Lua {
namespace detail {

// ---------------------------------------------------------------------------
// Per-type registry key
// ---------------------------------------------------------------------------
// Metatables are registered by name (luaL_newmetatable). The default names are
// "luaembed." + the qualified type name and often exceed Lua's short-string
// limit (40 chars); a by-name registry lookup then hashes and compares the
// whole name on every typed access. The hot paths look the metatable up by a
// per-type light-userdata key instead (lua_rawgetp). The keyed entry is filled
// from the by-name entry on first use, so custom Lua::TypeName<T>
// specializations work unchanged, and each binary (host, plugin DLL) that
// instantiates its own key simply fills its own entry. luaL_newmetatable never
// replaces an existing metatable, so the keyed entry cannot go stale.
// `value` is deliberately non-const: linkers may fold identical read-only
// data (MSVC /OPT:ICF), which would give different types the same key.
template <typename T>
struct TypeKeyHolder { static inline char value = 0; };

template <typename T>
const void* typeKey() noexcept {
	return &TypeKeyHolder<std::remove_cv_t<T>>::value;
}

// Records that @p key owns the metatable name @p name in this lua_State.
// Returns false if the name is already claimed by a different key. Defined in
// src/UserDataRef.cpp.
bool claimMetatableName(lua_State* state, const char* name, const void* key);

// Pushes the metatable registered under @p name, looked up through @p key.
// Returns true if found; pushes nil and returns false otherwise.
// Defined in src/UserDataRef.cpp.
bool pushMetatable(lua_State* state, const void* key, const char* name);

// Sets the metatable registered under @p name (looked up via @p key) on the
// value at the top of the stack. Returns false, changing nothing, if no such
// metatable is registered. Defined in src/UserDataRef.cpp.
bool assignMetatable(lua_State* state, const void* key, const char* name);

// Raise a Lua error for the argument at @p index (> 0) of the running bound
// function, like luaL_argerror / luaL_typeerror: "bad argument #1 to 'f' (...)".
// A property setter or getter, called by luaembed's dispatcher instead of the
// script, names the property and the script's line: "bad value for property
// 'pos' (...)". Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseArgument(lua_State* state, int index, const char* message);
[[noreturn]] void raiseArgumentType(lua_State* state, int index, const char* expected);

// Throws std::logic_error: the class with this metatable is not registered.
// Defined in src/UserDataRef.cpp.
[[noreturn]] void throwNotRegistered(const char* metatableName);

// First half of constructing a bound object: pushes the metatable for
// (@p key, @p name) before the object exists, so a missing registration (or a
// memory error caching the lookup) cannot leave a constructed object without
// its __gc. Throws std::logic_error, stack unchanged, if none is registered.
// Defined in src/UserDataRef.cpp.
void pushMetatableForNew(lua_State* state, const void* key, const char* name);

// Sets the stack top to @p count: missing slots become nil, extra ones go.
void setArgumentSlots(lua_State* state, int count);

// Second half: [metatable, userdata] -> [userdata with that metatable].
// Cannot fail. Defined in src/UserDataRef.cpp.
void attachPushedMetatable(lua_State* state) noexcept;

// luaL_testudata through the keyed lookup: the userdata block at @p index if
// its metatable is the one registered under @p name, else nullptr.
// Leaves the stack as it found it. Defined in src/UserDataRef.cpp.
void* testUserDataKeyed(lua_State* state, int index, const void* key, const char* name);

template <typename T>
constexpr std::size_t referenceBlockSize() noexcept {
	return sizeof(T) == sizeof(void*) ? 2 * sizeof(void*) : sizeof(void*);
}

// False if the root owner of the reference userdata at @p index (its second
// user value) has been finalized: the owner's __gc ran and removed its
// metatable, so the pointer inside the reference dangles. One user-value read
// and one metatable test. Defined in src/UserDataRef.cpp.
bool referenceOwnerAlive(lua_State* state, int index) noexcept;

// Resolves a userdata block (already type-checked against T's metatable) to
// the T it denotes, for both layouts. nullptr passes through; so does a
// reference whose owner was already finalized (a later finalizer can still
// hold one — Lua finalizes newest first).
template <typename T>
T* resolveUserData(lua_State* state, int index, void* block) noexcept {
	if (block == nullptr) return nullptr;
	if (Basics::userDataSize(state, index) == sizeof(T)) {
		return static_cast<T*>(block);
	}
	if (!referenceOwnerAlive(state, index)) return nullptr;
	return *static_cast<T**>(block);
}

// Raises the Lua error for a reference whose owner was finalized. Never
// returns. Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseOwnerFinalized(lua_State* state, int index);

// True if the running C function was invoked by Lua's garbage collector as a
// finalizer (__gc), not called by a script. A script can reach every __gc
// through getmetatable / debug.getmetatable and call it with any value, or
// twice; finalizers that destroy something must check this first. Defined in
// src/UserDataRef.cpp.
bool calledAsFinalizer(lua_State* state) noexcept;

// True if the value at @p index is a full userdata whose metatable is the one
// registered under @p metatableName (luaL_testudata).
bool hasMetatable(lua_State* state, int index, const char* metatableName) noexcept;

// True if the userdata at @p index owns its T (owned layout).
template <typename T>
bool ownsObject(lua_State* state, int index) noexcept {
	return Basics::userDataSize(state, index) == sizeof(T);
}

// ---------------------------------------------------------------------------
// Inheritance: converting a userdata of a derived class to a base pointer.
// ---------------------------------------------------------------------------
// A derived metatable (Metatable::base) carries
//   __luaembed_resolve  light C function: block -> Derived* (both layouts)
//   __luaembed_bases    { [base metatable name] = light C function Derived* -> Base* }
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
                     const void* targetKey, bool raiseIfAmbiguous);

// Number of base steps from the value at @p index to the class registered
// under @p targetName (1 for a direct base); 0 if castUserDataTo finds no
// unambiguous conversion. Defined in src/UserDataRef.cpp.
int castDistance(lua_State* state, int index, const char* targetName, const void* targetKey);

/// Non-raising typed access: exact type or a registered derived type.
template <typename T>
T* testUserDataAs(lua_State* state, int index, const char* metatableName) {
	if (void* block = testUserDataKeyed(state, index, typeKey<T>(), metatableName)) {
		return resolveUserData<T>(state, index, block);
	}
	return static_cast<T*>(castUserDataTo(state, index, metatableName, typeKey<T>(), false));
}

/// Raising typed access: like testUserDataAs, but a mismatch raises
/// "bad argument (X expected, got Y)" (raiseArgumentType), and an ambiguous base
/// conversion raises a dedicated message.
template <typename T>
T* checkUserDataAs(lua_State* state, int index, const char* metatableName) {
	if (void* block = testUserDataKeyed(state, index, typeKey<T>(), metatableName)) {
		T* obj = resolveUserData<T>(state, index, block);
		if (obj == nullptr) raiseOwnerFinalized(state, index);
		return obj;
	}
	if (void* obj = castUserDataTo(state, index, metatableName, typeKey<T>(), true)) {
		return static_cast<T*>(obj);
	}
	raiseArgumentType(state, index, metatableName);
}

// Pushes a reference userdata for @p object carrying the metatable
// @p metatableName (if registered; looked up via @p key) and anchoring the
// value at @p anchorIndex as its user value. kNoAnchor leaves the user value
// nil: a reference whose lifetime the caller guarantees.
// Defined in src/UserDataRef.cpp.
constexpr int kNoAnchor = 0;

void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const void* key, const char* metatableName, int anchorIndex);

// ---------------------------------------------------------------------------
// Shared ownership (std::shared_ptr / std::unique_ptr handed to Lua)
// ---------------------------------------------------------------------------
// A shared object is pushed as a reference userdata (layout above) whose
// anchor is an internal "owner box": a small userdata holding a
// std::shared_ptr<void> with its own __gc. So the class metatable needs no
// extra __gc, and the
// original control block can be recovered for C++ (aliasing constructor).
// Pushing the same object (same type, same address) again yields the same
// Lua userdata while it is alive, so it works as a Lua table key.

// Pushes @p object as a shared-owned reference of the class registered under
// @p metatableName (looked up via @p key), keeping @p owner alive until Lua
// collects it. Defined in src/UserDataRef.cpp.
void pushSharedReference(lua_State* state, void* object, std::shared_ptr<void> owner,
                         std::size_t blockSize, const void* key, const char* metatableName);

// The owner of a shared-owned reference userdata at @p index; empty for
// anything else (owned objects, plain references, non-userdata).
std::shared_ptr<void> sharedOwnerAt(lua_State* state, int index);

// Pushes a lock guard for @p object (see Metatable::lockGuard): locks it with
// @p lock now, unlocks with @p unlock on __close, guard:unlock() or __gc. The
// guard anchors the value at @p anchorIndex so the object outlives the lock.
// Defined in src/UserDataRef.cpp.
void pushLockGuard(lua_State* state, void* object, LockFn lock, LockFn unlock,
                   int anchorIndex);

// Raises the Lua error for a bound function returning a shared_ptr that owns
// nothing. Never returns. Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseNotOwning(lua_State* state);

// Raises the argument error for a value that is a @p typeName but not shared-
// owned. Never returns. Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseNotShared(lua_State* state, int index, const char* typeName);

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_USERDATA_REF_HPP
