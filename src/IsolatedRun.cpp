#include <IsolatedRun.hpp>
#include <lua/lua.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace Lua {

namespace {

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

// Pushes a read-only stand-in for the table at @p real, named by the value
// at @p name.
void pushStandIn(lua_State* L, int real, int name) {
	lua_newtable(L);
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
	lua_setmetatable(L, -2);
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

// getmetatable("") would hand out a table that outlives every run.
void hideStringMetatable(lua_State* L) {
	lua_pushliteral(L, "");
	if (lua_getmetatable(L, -1)) {
		lua_pushboolean(L, 0);
		lua_setfield(L, -2, "__metatable");
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
}

} // namespace

IsolatedRun::IsolatedRun(State& state, const IsolationOptions& options)
: m_state(state) {
	lua_State* L = state.getState();
	if (!lua_checkstack(L, 12)) throw std::runtime_error("luacpp: IsolatedRun: Lua stack overflow");
	const int top = lua_gettop(L);
	try {
		hideStringMetatable(L);
		m_collectorWasRunning = lua_gc(L, LUA_GCISRUNNING) != 0;

		lua_newtable(L);                                    // top+1: environment
		const int env = top + 1;
		lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS); // top+2: real globals
		const int globals = top + 2;
		lua_pushnil(L);
		while (lua_next(L, globals) != 0) {                 // key top+3, value top+4
			const int key = top + 3;
			const int value = top + 4;
			const char* name = lua_type(L, key) == LUA_TSTRING ? lua_tostring(L, key) : nullptr;
			const bool hidden = name != nullptr &&
			    std::find(options.hiddenGlobals.begin(), options.hiddenGlobals.end(), name) !=
			        options.hiddenGlobals.end();
			if (!hidden && !lua_rawequal(L, value, globals)) {
				lua_pushvalue(L, key);
				if (lua_istable(L, value)) {
					pushStandIn(L, value, key);
				} else {
					lua_pushvalue(L, value);
				}
				lua_rawset(L, env);
			}
			lua_pop(L, 1); // the value; the key stays for lua_next
		}
		lua_pop(L, 1); // real globals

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
	const int top = lua_gettop(L);
	chunk.push(L);
	const char* upvalue = lua_type(L, -1) == LUA_TFUNCTION && !lua_iscfunction(L, -1)
	                          ? lua_getupvalue(L, -1, 1)
	                          : nullptr;
	if (upvalue == nullptr || std::strcmp(upvalue, "_ENV") != 0) {
		lua_settop(L, top);
		throw std::logic_error("luacpp: IsolatedRun: not a chunk (a Lua function whose first "
		                       "upvalue is _ENV)");
	}
	LuaRef previous = LuaRef::fromStack(L, -1);
	lua_settop(L, top);
	m_chunks.emplace_back(chunk, std::move(previous));
	chunk.setEnvironment(m_environment);
}

IsolatedRun::~IsolatedRun() {
	try {
		for (const auto& entry : m_chunks) entry.first.setEnvironment(entry.second);
	} catch (...) { // NOLINT(bugprone-empty-catch): the VM is gone; nothing to restore
	}
	m_chunks.clear();
	m_environment.reset();
	lua_State* L = m_state.getState();
	if (m_collectorWasRunning && lua_gc(L, LUA_GCISRUNNING) == 0) lua_gc(L, LUA_GCRESTART);
	m_state.collectGarbage();
}

} // namespace Lua
