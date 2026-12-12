#ifndef LUACPP_DETAIL_STATEREGISTRY_HPP
#define LUACPP_DETAIL_STATEREGISTRY_HPP

#include "../Debug.hpp"
#include "../ErrorHandling.hpp"
#include "../WarningHandling.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct lua_State;

namespace Lua {

class State;

namespace detail {

using DebugHook = std::function<void(State&, const DebugInfo&)>;

// Per-VM shared state for all State wrappers around the same lua_State.
// Lifetime is driven by an intrusive refCount; `closing` guards re-entry
// from __gc finalizers that briefly construct and drop transient wrappers
// inside lua_close.
struct StateContext {
	lua_State* const state;
	ErrorPolicy      policy;
	DebugHook        debugHook;        // empty when none installed
	WarningState     warning;
	bool             tracebackEnabled = false; // opt-in pcall message handler (Diagnostics::setTracebackEnabled)
	std::string      pendingTraceback;         // set by the msgh, consumed by State::popErrorFromStack
	uint32_t         refCount;
	bool             closing;

	explicit StateContext(lua_State* s) noexcept
		: state(s), refCount(0), closing(false) {}

	StateContext(const StateContext&) = delete;
	StateContext& operator=(const StateContext&) = delete;
};

// VM-keyed bookkeeping. Internal to luacpp.
//
// There is no process-global table: each VM's StateContext is heap-allocated
// and its address is stored in that VM's own Lua registry (light userdata
// under a private key). Lookup is one lua_rawgetp — the same for the main
// thread and every coroutine, since all threads of a VM share the registry —
// and VMs living on different OS threads share no luacpp state at all, so no
// locking is needed. A single VM is, as always in Lua, single-threaded.
class StateRegistry {
public:
	// Fresh VM via luaL_newstate. Throws bad_alloc on failure.
	static lua_State* newVM();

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

#endif // LUACPP_DETAIL_STATEREGISTRY_HPP
