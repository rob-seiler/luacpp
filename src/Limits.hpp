#ifndef LUAEMBED_SRC_LIMITS_HPP
#define LUAEMBED_SRC_LIMITS_HPP

// Internal: hook multiplexing, memory-limit allocator, protected-call
// bookkeeping and StatePolicy enforcement. Defined in src/Limits.cpp.

#include <detail/StateRegistry.hpp>

#include <cstddef>
#include <cstdint>

struct lua_State;
struct lua_Debug;

namespace Lua {
namespace detail {

enum AbortReason : std::uint8_t { AbortNone = 0, AbortInterrupted = 1, AbortBudget = 2 };

// The single lua_Hook luaembed installs: dispatches the user's debug hook and
// enforces interrupt / instruction budget.
void masterHook(lua_State* L, lua_Debug* ar);

// (Re)installs masterHook on the main thread (and @p thread, if another one)
// with the mask/count the user hook and the budget need, or removes it.
void applyHook(StateContext* ctx, lua_State* thread = nullptr) noexcept;

// lua_Alloc wrapper counting MemoryTracker::used and enforcing its limit;
// ud is the MemoryTracker.
void* limitedAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize);

// The allocator of VMs luaembed makes without a custom one (luaL_newstate's
// l_alloc). limitedAlloc calls it directly instead of through the pointer.
void* defaultAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept;

// Installs limitedAlloc around the VM's allocator (once). Owned States do
// this at construction: Lua's own count (lua_gc) misses external strings,
// which Lua 5.5 uses for long strings built by luaL_Buffer. Throws
// bad_alloc (the tracker is a heap block).
void trackMemory(StateContext* ctx);

// True (and cleared) if an abort changed the VM hook. The plain
// load first keeps the common case free of a locked instruction.
inline bool takeHookDirty(StateContext* ctx) noexcept {
	return ctx->hookDirty.load(std::memory_order_relaxed) && ctx->hookDirty.exchange(false);
}

// Brackets one host-side pcall (State::callFunction, the error object's
// __tostring): the outermost call resets the budget and interrupt flag;
// finish() maps an aborted call to the Interrupted / BudgetExceeded status.
// Inline: it is on every host->Lua call.
class ProtectedCall {
public:
	ProtectedCall(StateContext* ctx, lua_State* thread) noexcept : m_ctx(ctx), m_thread(thread) {
		if (ctx->protectedDepth++ == 0) {
			ctx->interruptRequested.store(false, std::memory_order_relaxed);
			ctx->abortReason = AbortNone;
			ctx->budgetLeft = ctx->instructionBudget;
			// A coroutine called directly gets the limits' count hook too.
			if (takeHookDirty(ctx) ||
			    (thread != ctx->state && (ctx->instructionBudget != 0 || ctx->interruptible))) {
				applyHook(ctx, thread);
			}
		}
	}

	~ProtectedCall() {
		if (!m_finished) finish(0);
	}

	// The outermost call maps an abort even when rc is 0: a script pcall can
	// catch it and return without running another instruction (`return
	// pcall(f)`). Then the results are still on the stack and the caller
	// must replace them with an error object (State::callFunction does).
	int finish(int rc) noexcept {
		m_finished = true;
		const bool outermost = --m_ctx->protectedDepth == 0;
		if (m_ctx->abortReason != AbortNone && (rc != 0 || outermost)) {
			rc = static_cast<int>(m_ctx->abortReason == AbortInterrupted
			                          ? LuaError::Status::Interrupted
			                          : LuaError::Status::BudgetExceeded);
		}
		if (outermost) {
			m_ctx->abortReason = AbortNone;
			m_ctx->interruptRequested.store(false, std::memory_order_relaxed);
			// An abort switched to a per-instruction hook: restore
			// (also on the calling thread, if it is a coroutine).
			if (takeHookDirty(m_ctx)) applyHook(m_ctx, m_thread);
		}
		return rc;
	}

	ProtectedCall(const ProtectedCall&) = delete;
	ProtectedCall& operator=(const ProtectedCall&) = delete;

private:
	StateContext* m_ctx;
	lua_State* m_thread;
	bool m_finished = false;
};

// Applies restrictedBaseLibrary / binaryChunks / refuseFinalizers to the
// opened base library.
void applyBasePolicy(lua_State* L, const StateContext* ctx);

// setmetatable refusing a metatable with __gc; upvalue 1 the original.
int setmetatableWithoutGc(lua_State* L);

// Library bits (State::Library) of the libraries StatePolicy::
// excludedFunctions names; throws std::invalid_argument for an unknown
// library prefix.
std::uint32_t librariesWithExclusions(const StateContext* ctx);

// Removes the excluded functions of the libraries in @p opened (bits);
// throws std::invalid_argument for one that does not exist.
// A library opened again keeps its table (package.loaded), so a function
// already removed is no error then.
void applyExclusions(lua_State* L, StateContext* ctx, std::uint32_t opened);

// Load mode for luaembed's own loaders: @p requested ("t", "b", "bt"; null
// for any), narrowed to text when binary chunks are disallowed ("" if
// nothing is left: the load then fails with Lua's own mode error).
const char* chunkMode(lua_State* L, const char* requested = nullptr) noexcept;

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_SRC_LIMITS_HPP
