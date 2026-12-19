#include <IsolatedRun.hpp>
#include <lua/lua.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace Lua {

namespace {

// Per VM, in the registry: what every run reuses.
char kCacheKey;
constexpr int kHolderFactory = 1; // returns a closure with an upvalue of its own
constexpr int kMetatables = 2;    // { [real table] = stand-in metatable }, weak keys
constexpr int kSizeHint = 3;      // entries of the last environment

// Pushes the cache table, creating it on first use; returns its index.
int pushCache(lua_State* L) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kCacheKey) == LUA_TTABLE) return lua_gettop(L);
	lua_pop(L, 1);
	lua_createtable(L, 3, 0);
	// Every call makes a new local v, so every closure it returns has an
	// upvalue of its own: a holder for lua_upvaluejoin, without the parser.
	static const char factory[] = "local v return function() return v end";
	if (luaL_loadbufferx(L, factory, sizeof factory - 1, "=(isolated run)", "t") != LUA_OK) {
		lua_error(L);
	}
	lua_rawseti(L, -2, kHolderFactory);
	lua_newtable(L);
	lua_createtable(L, 0, 1);
	lua_pushliteral(L, "k");
	lua_setfield(L, -2, "__mode");
	lua_setmetatable(L, -2);
	lua_rawseti(L, -2, kMetatables);
	lua_pushvalue(L, -1);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &kCacheKey);
	return lua_gettop(L);
}

// Pushes a Lua closure with one upvalue of its own (see pushCache); returns
// its index.
int pushUpvalueHolder(lua_State* L, int cache) {
	lua_rawgeti(L, cache, kHolderFactory);
	lua_call(L, 0, 1);
	return lua_gettop(L);
}

// __newindex of a stand-in: upvalue 1 is the global's name.
int refuseWrite(lua_State* L) {
	const char* name = lua_tostring(L, lua_upvalueindex(1));
	return luaL_error(L, "attempt to modify read-only table '%s'", name != nullptr ? name : "?");
}

// The metamethods below get the real table as upvalue 1; the script never
// gets hold of it.
int standInNext(lua_State* L) {
	lua_settop(L, 2);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 2); // real, key
	if (lua_next(L, 2) == 0) return 0;
	return 2;
}

int standInPairs(lua_State* L) {
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_pushcclosure(L, standInNext, 1);
	lua_pushvalue(L, 1);
	lua_pushnil(L);
	return 3;
}

// Calling a stand-in calls the real table (a class table's constructor).
int standInCall(lua_State* L) {
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_replace(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

int standInLen(lua_State* L) {
	lua_len(L, lua_upvalueindex(1));
	return 1;
}

void setMetamethod(lua_State* L, int real, lua_CFunction f, const char* event) {
	lua_pushvalue(L, real);
	lua_pushcclosure(L, f, 1);
	lua_setfield(L, -2, event);
}

// Pushes the stand-in metatable for the table at @p real, named by the
// value at @p name. It is made once per real table and kept in
// @p metatables: scripts cannot reach it (__metatable), so runs share it.
// Returns its index.
int pushStandInMetatable(lua_State* L, int real, int name, int metatables) {
	lua_pushvalue(L, real);
	if (lua_rawget(L, metatables) == LUA_TTABLE) return lua_gettop(L);
	lua_pop(L, 1);
	lua_createtable(L, 0, 6);
	lua_pushvalue(L, real);
	lua_setfield(L, -2, "__index");
	lua_pushvalue(L, name);
	lua_pushcclosure(L, refuseWrite, 1);
	lua_setfield(L, -2, "__newindex");
	setMetamethod(L, real, standInPairs, "__pairs");
	setMetamethod(L, real, standInCall, "__call");
	setMetamethod(L, real, standInLen, "__len");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable");
	lua_pushvalue(L, real);
	lua_pushvalue(L, -2);
	lua_rawset(L, metatables);
	return lua_gettop(L);
}

// load / loadfile defaulting to the run's environment: upvalue 1 the
// original, 2 the position of the env argument, 3 the environment. An env
// passed explicitly (even nil) is kept.
int loaderInRun(lua_State* L) {
	const int envArg = static_cast<int>(lua_tointeger(L, lua_upvalueindex(2)));
	if (lua_gettop(L) < envArg) {
		lua_settop(L, envArg - 1);
		lua_pushvalue(L, lua_upvalueindex(3));
	}
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

// setmetatable refusing finalizers: upvalue 1 the original. Lua marks an
// object for finalization only if __gc is present when the metatable is
// set, so checking here is enough.
int setmetatableWithoutGc(lua_State* L) {
	if (lua_istable(L, 2)) {
		lua_pushliteral(L, "__gc");
		const bool hasGc = lua_rawget(L, 2) != LUA_TNIL;
		lua_pop(L, 1);
		if (hasGc) return luaL_error(L, "setmetatable: finalizers (__gc) are not allowed here");
	}
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

void wrapLoader(lua_State* L, int env, const char* name, int envArg) {
	lua_getfield(L, env, name);
	if (!lua_isfunction(L, -1)) {
		lua_pop(L, 1);
		return;
	}
	lua_pushinteger(L, envArg);
	lua_pushvalue(L, env);
	lua_pushcclosure(L, loaderInRun, 3);
	lua_setfield(L, env, name);
}

// Metatables shared by every run: getmetatable("") or getmetatable(io.stdout)
// would hand out a table (and through __index a library's real method
// table) that outlives every run.
void hideSharedMetatables(lua_State* L) {
	lua_pushliteral(L, "");
	if (lua_getmetatable(L, -1)) {
		lua_pushboolean(L, 0);
		lua_setfield(L, -2, "__metatable");
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	if (luaL_getmetatable(L, LUA_FILEHANDLE) == LUA_TTABLE) {
		lua_pushboolean(L, 0);
		lua_setfield(L, -2, "__metatable");
	}
	lua_pop(L, 1);
}

} // namespace

IsolatedRun::IsolatedRun(State& state, const IsolationOptions& options)
: m_state(state) {
	lua_State* L = state.getState();
	if (!lua_checkstack(L, 16)) throw std::runtime_error("luacpp: IsolatedRun: Lua stack overflow");
	const int top = lua_gettop(L);
	try {
		hideSharedMetatables(L);
		m_collectorWasRunning = lua_gc(L, LUA_GCISRUNNING) != 0;

		const int cache = pushCache(L);                     // top+1
		lua_rawgeti(L, cache, kMetatables);                 // top+2
		const int metatables = top + 2;
		lua_rawgeti(L, cache, kSizeHint);
		const int sizeHint = static_cast<int>(lua_tointeger(L, -1));
		lua_pop(L, 1);
		lua_createtable(L, 0, sizeHint);                    // top+3: environment
		const int env = top + 3;
		lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS); // top+4: real globals
		const int globals = top + 4;
		int entries = 1;                                    // _G
		lua_pushnil(L);
		while (lua_next(L, globals) != 0) {                 // key top+5, value top+6
			const int key = top + 5;
			const int value = top + 6;
			const char* name = lua_type(L, key) == LUA_TSTRING ? lua_tostring(L, key) : nullptr;
			const bool hidden = name != nullptr &&
			    std::find(options.hiddenGlobals.begin(), options.hiddenGlobals.end(), name) !=
			        options.hiddenGlobals.end();
			if (!hidden && !lua_rawequal(L, value, globals)) {
				lua_pushvalue(L, key);
				if (lua_istable(L, value)) {
					// A read-only stand-in: an empty table of its own per run.
					lua_newtable(L);
					const int metatable = pushStandInMetatable(L, value, key, metatables);
					lua_setmetatable(L, metatable - 1);
				} else {
					lua_pushvalue(L, value);
				}
				lua_rawset(L, env);
				++entries;
			}
			lua_pop(L, 1); // the value; the key stays for lua_next
		}
		lua_pop(L, 1); // real globals
		lua_pushinteger(L, entries);
		lua_rawseti(L, cache, kSizeHint);

		lua_pushvalue(L, env);
		lua_setfield(L, env, "_G");
		wrapLoader(L, env, "load", 4);     // load(chunk, chunkname, mode, env)
		wrapLoader(L, env, "loadfile", 3); // loadfile(filename, mode, env)
		if (options.refuseFinalizers) {
			lua_getfield(L, env, "setmetatable");
			if (lua_isfunction(L, -1)) {
				lua_pushcclosure(L, setmetatableWithoutGc, 1);
				lua_setfield(L, env, "setmetatable");
			} else {
				lua_pop(L, 1);
			}
		}
		m_environment = LuaRef::fromStack(L, env);
		lua_settop(L, top);
	} catch (...) {
		lua_settop(L, top);
		throw;
	}
}

void IsolatedRun::adopt(const LuaRef& chunk) {
	for (const auto& entry : m_chunks) {
		if (entry.first == chunk) return;
	}
	lua_State* L = m_state.getState();
	if (!lua_checkstack(L, 6)) throw std::runtime_error("luacpp: IsolatedRun: Lua stack overflow");
	const int top = lua_gettop(L);
	chunk.push(L); // throws for another VM or a dead one
	const int fn = top + 1;
	const char* upvalue = lua_type(L, fn) == LUA_TFUNCTION && !lua_iscfunction(L, fn)
	                          ? lua_getupvalue(L, fn, 1)
	                          : nullptr;
	if (upvalue == nullptr || std::strcmp(upvalue, "_ENV") != 0) {
		lua_settop(L, top);
		throw std::logic_error("luacpp: IsolatedRun: not a chunk (a Lua function whose first "
		                       "upvalue is _ENV)");
	}
	lua_pop(L, 1);
	try {
		// The chunk's _ENV upvalue is shared with every closure made in it.
		// Instead of changing its value, the chunk gets a new upvalue for
		// this run: closures of earlier runs keep theirs, closures of this
		// run keep this run's environment after it.
		const int cache = pushCache(L);
		const int kept = pushUpvalueHolder(L, cache); // keeps the chunk's own upvalue
		lua_upvaluejoin(L, kept, 1, fn, 1);
		LuaRef previous = LuaRef::fromStack(L, kept);
		const int fresh = pushUpvalueHolder(L, cache); // the run's upvalue
		m_environment.push(L);
		lua_setupvalue(L, fresh, 1);
		lua_upvaluejoin(L, fn, 1, fresh, 1);
		lua_settop(L, top);
		m_chunks.emplace_back(chunk, std::move(previous));
	} catch (...) {
		lua_settop(L, top);
		throw;
	}
}

IsolatedRun::~IsolatedRun() {
	lua_State* L = m_state.getState();
	for (const auto& entry : m_chunks) {
		// The chunk gets its own upvalue back (holder: a Lua closure).
		try {
			entry.first.push(L);
			entry.second.push(L);
			lua_upvaluejoin(L, -2, 1, -1, 1);
			lua_pop(L, 2);
		} catch (...) { // NOLINT(bugprone-empty-catch): the VM is gone; nothing to restore
		}
	}
	m_chunks.clear();
	m_environment.reset();
	// The collector as the host had it, whatever the script did to it.
	if (m_collectorWasRunning && lua_gc(L, LUA_GCISRUNNING) == 0) lua_gc(L, LUA_GCRESTART);
	m_state.collectGarbage();
	if (!m_collectorWasRunning && lua_gc(L, LUA_GCISRUNNING) != 0) lua_gc(L, LUA_GCSTOP);
}

} // namespace Lua
