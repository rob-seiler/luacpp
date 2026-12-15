#include "Limits.hpp"

#include <State.hpp>
#include <lua/lua.hpp>

#include <algorithm>
#include <numeric>

namespace Lua {
namespace detail {

namespace {

// Limit granularity: the count hook fires every kLimitStep instructions, so a
// budget is enforced, and an interrupt seen, within one step.
constexpr std::uint64_t kLimitStep = 1000;

int hookEventMask(int event) {
	return event == LUA_HOOKTAILCALL ? LUA_MASKCALL : (1 << event);
}

// Pushes the "t" variant of a loader: calls the original (upvalue 1) with
// argument N (upvalue 2) forced to "t". Arguments after N keep their
// none-vs-nil distinction (load's env).
int textOnlyLoader(lua_State* L) {
	const int modeArg = static_cast<int>(lua_tointeger(L, lua_upvalueindex(2)));
	if (lua_gettop(L) < modeArg) lua_settop(L, modeArg);
	lua_pushliteral(L, "t");
	lua_replace(L, modeArg);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

int dofileCont(lua_State* L, int, lua_KContext) {
	return lua_gettop(L) - 1;
}

// dofile, text chunks only (mirrors luaB_dofile).
int textOnlyDofile(lua_State* L) {
	const char* fname = luaL_optstring(L, 1, nullptr);
	lua_settop(L, 1);
	if (luaL_loadfilex(L, fname, "t") != LUA_OK) return lua_error(L);
	lua_callk(L, 0, LUA_MULTRET, 0, dofileCont);
	return dofileCont(L, 0, 0);
}

void wrapLoader(lua_State* L, const char* name, int modeArg) {
	if (Basics::pushGlobal(L, name) != Type::Function) {
		lua_pop(L, 1);
		return;
	}
	lua_pushinteger(L, modeArg);
	lua_pushcclosure(L, textOnlyLoader, 2);
	Basics::setGlobal(L, name);
}

// After an abort, hook every instruction: a script pcall catching the error
// would otherwise get up to a whole step, and with a loop around the pcall
// the next check would land inside the pcall again (and again). ProtectedCall
// restores the regular hook when the outermost call ends.
void abortEveryInstruction(StateContext* ctx, lua_State* L) {
	if (lua_gethookcount(L) == 1 && lua_gethookcount(ctx->state) == 1) return;
	ctx->hookDirty.store(true);
	lua_sethook(L, &masterHook, lua_gethookmask(L) | LUA_MASKCOUNT, 1);
	if (L != ctx->state) {
		lua_sethook(ctx->state, &masterHook, lua_gethookmask(ctx->state) | LUA_MASKCOUNT, 1);
	}
}

} // namespace

void masterHook(lua_State* L, lua_Debug* ar) {
	StateContext* ctx = StateRegistry::find(L);
	if (ctx == nullptr) return;

	// Raise only inside a luacpp protected call: an error from Lua code the
	// host runs unprotected (e.g. a metamethod) would go to the panic handler.
	const bool protectedCall = ctx->protectedDepth > 0;
	bool callUser = false;
	if (protectedCall && ctx->interruptRequested.load(std::memory_order_relaxed)) {
		ctx->abortReason = AbortInterrupted;
		abortEveryInstruction(ctx, L);
		luaL_error(L, "script interrupted");
	}

	if (ar->event == LUA_HOOKCOUNT) {
		// The thread's own count: an abort may have switched it to 1, and
		// coroutines keep the count they were created with.
		const int step = std::max(lua_gethookcount(L), 1);
		if (ctx->instructionBudget != 0 && protectedCall) {
			if (ctx->budgetLeft <= static_cast<std::uint64_t>(step)) {
				ctx->budgetLeft = 0; // stays exhausted
				ctx->abortReason = AbortBudget;
				abortEveryInstruction(ctx, L);
				luaL_error(L, "instruction budget exceeded");
			}
			ctx->budgetLeft -= static_cast<std::uint64_t>(step);
		}
		if (ctx->debugHook && (ctx->debugMask & LUA_MASKCOUNT) && ctx->debugCount > 0) {
			ctx->debugCountLeft -= step;
			if (ctx->debugCountLeft <= 0) {
				ctx->debugCountLeft += ctx->debugCount;
				if (ctx->debugCountLeft <= 0) ctx->debugCountLeft = ctx->debugCount;
				callUser = true;
			}
		}
	} else {
		callUser = ctx->debugHook && (ctx->debugMask & hookEventMask(ar->event));
	}
	if (callUser) {
		State state(ctx, L); // borrowed view (friend access)
		ctx->debugHook(state, reinterpret_cast<const DebugInfo&>(*ar));
	}
}

void applyHook(StateContext* ctx, lua_State* thread) noexcept {
	int mask = 0;
	int count = 0;
	if (ctx->debugHook) {
		mask = ctx->debugMask & ~LUA_MASKCOUNT;
		if ((ctx->debugMask & LUA_MASKCOUNT) && ctx->debugCount > 0) count = ctx->debugCount;
	}
	// The budget needs a count hook to count, interrupt() one to be seen.
	std::uint64_t limitStep = 0;
	if (ctx->instructionBudget != 0) limitStep = std::min(ctx->instructionBudget, kLimitStep);
	else if (ctx->interruptible)     limitStep = kLimitStep;
	if (limitStep != 0) {
		const int step = static_cast<int>(limitStep);
		count = count != 0 ? std::gcd(count, step) : step;
	}
	if (count != 0) mask |= LUA_MASKCOUNT;

	auto install = [&](lua_State* L) {
		if (mask != 0) lua_sethook(L, &masterHook, mask, count);
		else           lua_sethook(L, nullptr, 0, 0);
	};
	install(ctx->state);
	if (thread != nullptr && thread != ctx->state) install(thread);
}

void* limitedAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
	auto* ctx = static_cast<StateContext*>(ud);
	const std::size_t old = ptr != nullptr ? osize : 0; // osize is a type tag for new blocks
	// Only growth inside a protected call may fail: Lua requires shrinking to
	// succeed, and an unprotected allocation failure aborts the process.
	if (nsize > old && ctx->memoryLimit != 0 && ctx->protectedDepth > 0 &&
	    ctx->memoryUsed + (nsize - old) > ctx->memoryLimit) {
		return nullptr;
	}
	void* result = ctx->baseAlloc(ctx->baseAllocData, ptr, osize, nsize);
	if (nsize == 0 || result != nullptr) {
		ctx->memoryUsed = ctx->memoryUsed >= old ? ctx->memoryUsed - old : 0;
		ctx->memoryUsed += nsize;
	}
	return result;
}

void trackMemory(StateContext* ctx) noexcept {
	if (ctx->baseAlloc != nullptr) return;
	lua_State* L = ctx->state;
	ctx->baseAlloc = lua_getallocf(L, &ctx->baseAllocData);
	ctx->memoryUsed = static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNT)) * 1024 +
	                  static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNTB));
	lua_setallocf(L, &limitedAlloc, ctx);
}

void applyBasePolicy(lua_State* L, const StateContext* ctx) {
	if (ctx->restrictedBaseLibrary) {
		lua_pushnil(L);
		Basics::setGlobal(L, "dofile");
		lua_pushnil(L);
		Basics::setGlobal(L, "loadfile");
	}
	if (ctx->restrictedBaseLibrary || !ctx->binaryChunks) {
		wrapLoader(L, "load", 3);     // load(chunk, chunkname, mode, env)
	}
	if (!ctx->restrictedBaseLibrary && !ctx->binaryChunks) {
		wrapLoader(L, "loadfile", 2); // loadfile(filename, mode, env)
		lua_pushcfunction(L, textOnlyDofile);
		Basics::setGlobal(L, "dofile");
	}
}

const char* chunkMode(lua_State* L) noexcept {
	const StateContext* ctx = StateRegistry::find(L);
	return (ctx != nullptr && !ctx->binaryChunks) ? "t" : nullptr;
}

} // namespace detail
} // namespace Lua
