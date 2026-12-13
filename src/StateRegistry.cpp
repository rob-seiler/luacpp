#include <detail/StateRegistry.hpp>
#include <lua/lua.hpp>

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
} // namespace

lua_State* StateRegistry::newVM() {
	lua_State* state = luaL_newstate();
	if (!state) throw std::bad_alloc{};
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
	// Detach Lua-side callbacks before close so finalizers can't trigger
	// our trampolines on a half-destroyed context.
	lua_setwarnf(ctx->state, nullptr, nullptr);
	lua_sethook (ctx->state, nullptr, 0, 0);

	lua_close(ctx->state);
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
