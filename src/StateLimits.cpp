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
	ctx->memory->limit = bytes;
}

std::size_t Limits::memoryLimit() const noexcept {
	const detail::MemoryTracker* mem = m_state.m_context->memory;
	return mem != nullptr ? mem->limit : 0;
}

std::size_t Limits::memoryUsed() const noexcept {
	const detail::StateContext* ctx = m_state.m_context;
	if (ctx->memory != nullptr) return ctx->memory->used;
	lua_State* L = ctx->state;
	// A tracker an earlier wrapper of this VM left behind (detached) still
	// counts every block: the count setMemoryLimit will adopt.
	void* ud = nullptr;
	if (lua_getallocf(L, &ud) == &detail::limitedAlloc) {
		return static_cast<const detail::MemoryTracker*>(ud)->used;
	}
	// A wrapped foreign VM before setMemoryLimit: Lua's count (without
	// external strings, which Lua 5.5's string buffers make).
	return static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNT)) * 1024 +
	       static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNTB));
}

void Limits::setInterruptible(bool on) {
	detail::StateContext* ctx = m_state.m_context;
	ctx->interruptible = on;
	detail::applyHook(ctx, m_state.getState());
}

bool Limits::interruptible() const noexcept {
	return m_state.m_context->interruptible;
}

void Limits::interrupt() noexcept {
	// Only the flag: lua_sethook from another thread races with the running VM
	// (it walks and writes the thread's CallInfo chain). The count hook the
	// executing thread installed (setInterruptible) picks the flag up.
	m_state.m_context->interruptRequested.store(true, std::memory_order_relaxed);
}

} // namespace Lua
