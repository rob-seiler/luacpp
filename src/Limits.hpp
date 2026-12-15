#ifndef LUACPP_SRC_LIMITS_HPP
#define LUACPP_SRC_LIMITS_HPP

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

// The single lua_Hook luacpp installs: dispatches the user's debug hook and
// enforces interrupt / instruction budget.
void masterHook(lua_State* L, lua_Debug* ar);

// (Re)installs masterHook on the main thread (and @p thread, if another one)
// with the mask/count the user hook and the budget need, or removes it.
void applyHook(StateContext* ctx, lua_State* thread = nullptr) noexcept;

// lua_Alloc wrapper counting ctx->memoryUsed and enforcing ctx->memoryLimit;
// ud is the StateContext.
void* limitedAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize);

// Installs limitedAlloc around the VM's allocator (once). Owned States do
// this at construction: Lua's own count (lua_gc) misses external strings,
// which Lua 5.5 uses for long strings built by luaL_Buffer.
void trackMemory(StateContext* ctx) noexcept;

// True (and cleared) if an abort changed the VM hook. The plain
// load first keeps the common case free of a locked instruction.
inline bool takeHookDirty(StateContext* ctx) noexcept {
	return ctx->hookDirty.load(std::memory_order_relaxed) && ctx->hookDirty.exchange(false);
}

// Brackets one State::callFunction pcall: the outermost call resets the
// budget and interrupt flag; finish() maps an aborted call to the
// Interrupted / BudgetExceeded status. Inline: it is on every host->Lua call.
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

	int finish(int rc) noexcept {
		m_finished = true;
		if (rc != 0 && m_ctx->abortReason != AbortNone) {
			rc = static_cast<int>(m_ctx->abortReason == AbortInterrupted
			                          ? LuaError::Status::Interrupted
			                          : LuaError::Status::BudgetExceeded);
		}
		if (--m_ctx->protectedDepth == 0) {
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

// Applies restrictedBaseLibrary / binaryChunks to the opened base library.
void applyBasePolicy(lua_State* L, const StateContext* ctx);

// Load mode for luacpp's own loaders: "t" when binary chunks are disallowed.
const char* chunkMode(lua_State* L) noexcept;

} // namespace detail
} // namespace Lua

#endif // LUACPP_SRC_LIMITS_HPP
