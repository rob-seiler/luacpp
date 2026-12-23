#ifndef LUAEMBED_DETAIL_STATEREGISTRY_HPP
#define LUAEMBED_DETAIL_STATEREGISTRY_HPP

#include "../Debug.hpp"
#include "../ErrorHandling.hpp"
#include "../WarningHandling.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct lua_State;

namespace Lua {

class State;

namespace detail {

using DebugHook = std::function<void(State&, const DebugInfo&)>;

struct StateContext;

// The memory-limit allocator wrapper's ud (src/Limits.cpp, limitedAlloc).
// Separate from StateContext because Lua 5.5 records the allocator in force
// inside long strings built by luaL_Buffer and frees them through it later:
// a borrowed VM can outlive its context, so on release the tracker is
// detached (ctx = nullptr, pass-through) and deletes itself on the VM's last
// free, at lua_close.
struct MemoryTracker {
	void* (*baseAlloc)(void*, void*, std::size_t, std::size_t) = nullptr;
	void*         baseAllocData = nullptr;
	std::size_t   used = 0;       // bytes allocated through the wrapper
	std::size_t   limit = 0;      // 0 = unlimited
	StateContext* ctx = nullptr;  // nullptr once detached
	// False once a free exceeded the count: then 0 no longer proves the VM
	// is gone, and a detached tracker is leaked rather than freed early.
	bool          exact = true;
};

// Per-VM shared state for all State wrappers around the same lua_State.
// Lifetime is driven by an intrusive refCount; `closing` guards re-entry
// from __gc finalizers that briefly construct and drop transient wrappers
// inside lua_close.
struct StateContext {
	lua_State* const state;
	ErrorPolicy      policy;
	DebugHook        debugHook;        // empty when none installed
	int              debugMask = 0;    // the user's lua_sethook mask/count; the
	int              debugCount = 0;   // VM hook itself is the multiplexer in
	int              debugCountLeft = 0; // src/Limits.cpp (detail::applyHook)
	WarningState     warning;
	bool             tracebackEnabled = false; // opt-in pcall message handler (Diagnostics::setTracebackEnabled)
	std::string      pendingTraceback;         // set by the msgh, consumed by State::popErrorFromStack
	// Set when the State that registered methods dies while the VM lives on:
	// its registerMethod closures must not dispatch any more (dispatchMethod).
	bool             methodsDetached = false;
	// Liveness token LuaRefs hold weakly; made on the first ref, gone with
	// the context (src/LuaRef.cpp).
	std::shared_ptr<void> refToken;

	// Limits (state.limits) — see src/Limits.cpp.
	std::uint64_t     instructionBudget = 0; // per outermost protected call; 0 = off
	std::uint64_t     budgetLeft = 0;
	bool              interruptible = false;     // count hook during protected calls
	std::atomic<bool> interruptRequested{false}; // the only field set from another thread
	std::atomic<bool> hookDirty{false};          // an abort switched to a per-instruction hook
	std::uint8_t      abortReason = 0;           // detail::AbortReason
	int               protectedDepth = 0;        // nesting of State::callFunction
	// Memory limit: an allocator wrapper, installed at construction (owned
	// VMs) or on first setMemoryLimit (borrowed ones); nullptr before.
	MemoryTracker*    memory = nullptr;

	// StatePolicy (fixed at construction).
	bool              binaryChunks = true;
	bool              restrictedBaseLibrary = false;
	bool              refuseFinalizers = false;
	std::vector<std::string> excludedFunctions;
	std::uint32_t     exclusionsApplied = 0; // library bits already checked

	uint32_t         refCount;
	bool             closing;
	// The first wrapper got the main thread (a VM luaembed created, or a
	// foreign one handed over): the last release closes the VM. A context
	// first made for a foreign coroutine only borrows the VM.
	bool             ownsVM = false;

	explicit StateContext(lua_State* s) noexcept
		: state(s), refCount(0), closing(false) {}

	StateContext(const StateContext&) = delete;
	StateContext& operator=(const StateContext&) = delete;
};

// VM-keyed bookkeeping. Internal to luaembed.
//
// There is no process-global table: each VM's StateContext is heap-allocated
// and its address is stored in that VM's own Lua registry (light userdata
// under a private key). Lookup is one lua_rawgetp — the same for the main
// thread and every coroutine, since all threads of a VM share the registry —
// and VMs living on different OS threads share no luaembed state at all, so no
// locking is needed. A single VM is, as always in Lua, single-threaded.
class StateRegistry {
public:
	// Fresh VM via luaL_newstate, or lua_newstate with @p alloc (with
	// luaL_newstate's panic and warning setup). Throws bad_alloc on failure.
	static lua_State* newVM();
	static lua_State* newVM(void* (*alloc)(void*, void*, std::size_t, std::size_t), void* ud);

	// Look up or create the context for `state`, ++refCount. Sets `isMain`
	// to true if this call inserted the entry. On insert failure, closes
	// `state` iff it was a main thread (sub-thread callers don't own the
	// broader VM); rethrows.
	static StateContext* acquire(lua_State* state, bool& isMain);

	// --refCount; on zero, close the VM and free the context.
	static void release(StateContext* ctx) noexcept;

	// Non-owning lookup. Returns nullptr when no context exists.
	static StateContext* find(lua_State* state) noexcept;

	// ++refCount on a ctx the caller already resolved (typically via
	// find() in a Lua trampoline). Lets the borrowed-view State ctor
	// skip a redundant mainThreadOf+map-lookup.
	static StateContext* retain(StateContext* ctx) noexcept;
};

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_STATEREGISTRY_HPP
