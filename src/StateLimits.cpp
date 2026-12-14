#include <State.hpp>
#include <lua/lua.hpp>

#include "Limits.hpp"

namespace Lua {

void Limits::setInstructionBudget(std::uint64_t instructions) {
	detail::StateContext* ctx = m_state.m_context;
	ctx->instructionBudget = instructions;
	ctx->budgetLeft = instructions;
	detail::applyHook(ctx, m_state.getState());
}

std::uint64_t Limits::instructionBudget() const noexcept {
	return m_state.m_context->instructionBudget;
}

void Limits::setMemoryLimit(std::size_t bytes) {
	detail::StateContext* ctx = m_state.m_context;
	detail::trackMemory(ctx); // no-op for owned States (tracked from the start)
	ctx->memoryLimit = bytes;
}

std::size_t Limits::memoryLimit() const noexcept {
	return m_state.m_context->memoryLimit;
}

std::size_t Limits::memoryUsed() const noexcept {
	const detail::StateContext* ctx = m_state.m_context;
	if (ctx->baseAlloc != nullptr) return ctx->memoryUsed;
	// A wrapped foreign VM before setMemoryLimit: Lua's count (without
	// external strings).
	lua_State* L = ctx->state;
	return static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNT)) * 1024 +
	       static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNTB));
}

void Limits::interrupt() noexcept {
	detail::StateContext* ctx = m_state.m_context;
	ctx->interruptRequested.store(true, std::memory_order_relaxed);
	ctx->hookDirty.store(true);
	// lua_sethook may be called asynchronously (lua.c does it from a signal
	// handler): a per-instruction count hook reaches the running script at
	// its next instruction.
	lua_sethook(ctx->state, &detail::masterHook, lua_gethookmask(ctx->state) | LUA_MASKCOUNT, 1);
}

} // namespace Lua
