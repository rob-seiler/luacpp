#include <detail/StateRegistry.hpp>
#include <lua/lua.hpp>

#include "Limits.hpp" // masterHook
#include "LuaCompat.hpp"

#include <cstdio>
#include <cstring>
#include <new>

namespace Lua {
namespace detail {

namespace {
// Registry key: only its address matters (lua_rawgetp/rawsetp). Light
// userdata keys cannot collide with anything a script or another library
// stores under string or integer keys.
// Writable on purpose: the linker may fold identical read-only constants
// (MSVC /OPT:ICF), which would give two registry keys the same address.
char kContextKey = 0;

// All threads of a VM share the registry, so the context is found from any
// coroutine. The main thread is still needed once, at creation: it is the
// lua_State that lua_close must receive.
lua_State* mainThreadOf(lua_State* state) {
	lua_rawgeti(state, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD);
	lua_State* main = lua_tothread(state, -1);
	lua_pop(state, 1);
	return main ? main : state;
}

// Protected body of the registry insert: [ctx-lightuserdata] -> registry.
int storeContext(lua_State* state) {
	lua_rawsetp(state, LUA_REGISTRYINDEX, &kContextKey);
	return 0;
}
// luaL_newstate's panic handler and warning functions are static in
// lauxlib.c; a VM made with lua_newstate (custom allocator) gets these
// equivalents so it behaves the same.
int panicHandler(lua_State* L) {
	const char* msg = (lua_type(L, -1) == LUA_TSTRING) ? lua_tostring(L, -1)
	                                                    : "error object is not a string";
	std::fprintf(stderr, "PANIC: unprotected error in call to Lua API (%s)\n", msg);
	std::fflush(stderr);
	return 0; // back to Lua, which aborts
}

void warnOn(void* ud, const char* message, int tocont);
void warnCont(void* ud, const char* message, int tocont);
void warnOff(void* ud, const char* message, int tocont);

// "@on"/"@off" control messages; true if @p message was one.
bool warnControl(lua_State* L, const char* message, int tocont) {
	if (tocont || *message != '@') return false;
	if (std::strcmp(message + 1, "off") == 0) {
		lua_setwarnf(L, warnOff, L);
	} else if (std::strcmp(message + 1, "on") == 0) {
		lua_setwarnf(L, warnOn, L);
	}
	return true;
}

void warnCont(void* ud, const char* message, int tocont) {
	auto* L = static_cast<lua_State*>(ud);
	std::fputs(message, stderr);
	if (tocont) {
		lua_setwarnf(L, warnCont, L);
	} else {
		std::fputs("\n", stderr);
		std::fflush(stderr);
		lua_setwarnf(L, warnOn, L);
	}
}

void warnOn(void* ud, const char* message, int tocont) {
	if (warnControl(static_cast<lua_State*>(ud), message, tocont)) return;
	std::fputs("Lua warning: ", stderr);
	warnCont(ud, message, tocont);
}

void warnOff(void* ud, const char* message, int tocont) {
	warnControl(static_cast<lua_State*>(ud), message, tocont);
}

// The warn function of a new VM: warnings off until "@on", as luaL_newstate
// does in Lua 5.4 (in 5.5 it starts with warnings on).
// @p L must be the main thread (it is the warn function's ud).
void setDefaultWarnf(lua_State* L) {
	lua_setwarnf(L, warnOff, L);
}
} // namespace

lua_State* StateRegistry::newVM() {
	// luaL_newstate with our copy of its allocator, which limitedAlloc can
	// call directly.
	lua_State* state = detail::newState(&defaultAlloc, nullptr);
	if (!state) throw std::bad_alloc{};
	lua_atpanic(state, &panicHandler);
	setDefaultWarnf(state);
	return state;
}

lua_State* StateRegistry::newVM(void* (*alloc)(void*, void*, std::size_t, std::size_t), void* ud) {
	if (alloc == nullptr) return newVM();
	lua_State* state = detail::newState(alloc, ud);
	if (!state) throw std::bad_alloc{};
	lua_atpanic(state, &panicHandler);
	setDefaultWarnf(state);
	return state;
}

StateContext* StateRegistry::acquire(lua_State* state, bool& isMain) {
	if (StateContext* ctx = find(state)) {
		isMain = false;
		++ctx->refCount;
		return ctx;
	}

	lua_State* main = mainThreadOf(state);
	StateContext* ctx = nullptr;
	try {
		ctx = new StateContext(main);
		ctx->policy.logger = std::make_unique<StreamLogger>();
	} catch (...) {
		delete ctx;
		// Close-on-throw only for the ownership-transfer case (caller gave
		// us the main thread). Sub-thread callers don't own the VM, and
		// lua_close on a sub-thread is UB per Lua's docs anyway.
		if (state == main) {
			lua_close(state);
		}
		throw;
	}

	// The registry insert may allocate (table growth). Run it protected: an
	// unprotected memory error would go to the panic handler and abort().
	lua_pushcfunction(state, &storeContext);
	lua_pushlightuserdata(state, ctx);
	if (lua_pcall(state, 1, 0, 0) != LUA_OK) {
		lua_pop(state, 1); // error object
		delete ctx;
		if (state == main) {
			lua_close(state);
		}
		throw std::bad_alloc{};
	}

	isMain = true;
	ctx->ownsVM = (state == main);
	++ctx->refCount;
	return ctx;
}

void StateRegistry::release(StateContext* ctx) noexcept {
	if (--ctx->refCount != 0) return;
	// Guard against re-entry from __gc finalizers that construct + drop a
	// transient wrapper during lua_close. They still find `ctx` through the
	// registry, which lua_close tears down only after running finalizers.
	if (ctx->closing) return;

	ctx->closing = true;
	if (!ctx->ownsVM) {
		// Borrowed VM (first wrapped through a coroutine): leave it running and
		// undo what refers to the context. None of these calls allocates.
		lua_State* L = ctx->state;
		// The VM's previous warn function cannot be restored (there is no
		// lua_getwarnf): fall back to a new VM's default, off until
		// warn("@on"), rather than leaving none.
		if (ctx->warning.logger) setDefaultWarnf(L);
		if (lua_gethook(L) == &masterHook) lua_sethook(L, nullptr, 0, 0);
		if (MemoryTracker* mem = ctx->memory) {
#if LUAEMBED_HAS_EXTERNAL_STRINGS
			// Long strings built by luaL_Buffer keep limitedAlloc and the
			// tracker as their allocator and free through it whenever they are
			// collected: the wrapper stays, unlimited, and the tracker frees
			// itself with the VM's last block (limitedAlloc).
			mem->ctx = nullptr;
			mem->limit = 0;
#else
			lua_setallocf(L, mem->baseAlloc, mem->baseAllocData);
			delete mem;
#endif
		}
		lua_pushnil(L);
		lua_rawsetp(L, LUA_REGISTRYINDEX, &kContextKey); // existing key: no allocation
		delete ctx;
		return;
	}
	// Detach Lua-side callbacks before close so finalizers can't trigger
	// our trampolines on a half-destroyed context.
	lua_setwarnf(ctx->state, nullptr, nullptr);
	lua_sethook (ctx->state, nullptr, 0, 0);

	lua_close(ctx->state);
	delete ctx->memory; // after lua_close: its last frees go through it
	delete ctx;
}

StateContext* StateRegistry::find(lua_State* state) noexcept {
	lua_rawgetp(state, LUA_REGISTRYINDEX, &kContextKey);
	auto* ctx = static_cast<StateContext*>(lua_touserdata(state, -1));
	lua_pop(state, 1);
	return ctx;
}

StateContext* StateRegistry::retain(StateContext* ctx) noexcept {
	++ctx->refCount;
	return ctx;
}

} // namespace detail
} // namespace Lua
