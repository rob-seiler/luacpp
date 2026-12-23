// Fast paths through Lua internals (#90), and the one raise the API lacks.
// Compiled into luaembed_lua next to the unchanged Lua sources, so the internal
// headers match the Lua being built. The lookups are read-only: nothing
// allocates except luaS_new, grows the stack, writes to a table or needs a
// GC barrier.
//
// Lua 5.4 and 5.5 differ in the table lookups: 5.4 returns a pointer to the
// value, 5.5 copies it out and returns its tag.

#include "lua.h"

#include "lapi.h"
#include "ldo.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"
#include "ltable.h"

#include "luaembed_fastpath.h"

namespace {

// index2value of lapi.c (static there) for stack indices; nullptr for the
// pseudo-indices, which the callers leave to the API.
const TValue* stackValue(lua_State* L, int idx) {
	CallInfo* ci = L->ci;
	if (idx > 0) {
		StkId o = ci->func.p + idx;
		if (o >= L->top.p) return &G(L)->nilvalue;
		return s2v(o);
	}
	if (idx > LUA_REGISTRYINDEX) return s2v(L->top.p + idx);
	return nullptr;
}

// Raw lookups: true and the value in @p out when present.
bool lookup([[maybe_unused]] lua_State* L, Table* t, const TValue* key, TValue* out) {
#if LUA_VERSION_NUM >= 505
	return !tagisempty(luaH_get(t, key, out));
#else
	const TValue* v = luaH_get(t, key);
	if (isempty(v)) return false;
	setobj(L, out, v);
	return true;
#endif
}

bool lookupInt([[maybe_unused]] lua_State* L, Table* t, lua_Integer key, TValue* out) {
#if LUA_VERSION_NUM >= 505
	return !tagisempty(luaH_getint(t, key, out));
#else
	const TValue* v = luaH_getint(t, key);
	if (isempty(v)) return false;
	setobj(L, out, v);
	return true;
#endif
}

bool lookupStr([[maybe_unused]] lua_State* L, Table* t, TString* key, TValue* out) {
#if LUA_VERSION_NUM >= 505
	return !tagisempty(luaH_getstr(t, key, out));
#else
	const TValue* v = luaH_getstr(t, key);
	if (isempty(v)) return false;
	setobj(L, out, v);
	return true;
#endif
}

Table* registry(lua_State* L) {
	return hvalue(&G(L)->l_registry);
}

} // namespace

LUA_API void* luaembed_testudata(lua_State* L, int idx, const void* key, int* decided) {
	lua_lock(L);
	*decided = 0;
	const TValue* o = stackValue(L, idx);
	void* block = nullptr;
	if (o != nullptr) {
		TValue k;
		TValue registered;
		setpvalue(&k, const_cast<void*>(key));
		if (lookup(L, registry(L), &k, &registered) && ttistable(&registered)) {
			*decided = 1;
			if (ttisfulluserdata(o) && uvalue(o)->metatable == hvalue(&registered)) {
				block = getudatamem(uvalue(o));
			}
		}
	}
	lua_unlock(L);
	return block;
}

LUA_API void* luaembed_classdata(lua_State* L, int idx, const void* mapKey, void** udata) {
	lua_lock(L);
	void* result = nullptr;
	const TValue* o = stackValue(L, idx);
	if (o != nullptr && ttisfulluserdata(o) && uvalue(o)->metatable != nullptr) {
		TValue k;
		TValue map;
		setpvalue(&k, const_cast<void*>(mapKey));
		if (lookup(L, registry(L), &k, &map) && ttistable(&map)) {
			TValue entry;
			sethvalue(L, &k, uvalue(o)->metatable);
			if (lookup(L, hvalue(&map), &k, &entry) && ttisfulluserdata(&entry)) {
				*udata = getudatamem(uvalue(o));
				result = getudatamem(uvalue(&entry));
			}
		}
	}
	lua_unlock(L);
	return result;
}

LUA_API int luaembed_rawgetglobal(lua_State* L, const char* name) {
	lua_lock(L);
	TValue globals;
	TValue* top = s2v(L->top.p);
	setnilvalue(top);
	if (lookupInt(L, registry(L), LUA_RIDX_GLOBALS, &globals) && ttistable(&globals)) {
		// Not yet on the stack: no allocation follows that could collect it.
		TString* key = luaS_new(L, name);
		if (!lookupStr(L, hvalue(&globals), key, top)) setnilvalue(top);
	}
	api_incr_top(L);
	lua_unlock(L);
	return ttype(s2v(L->top.p - 1));
}

LUA_API int luaembed_rawgetreffield(lua_State* L, int ref, const char* name) {
	lua_lock(L);
	int type = LUA_TNONE;
	TValue table;
	if (lookupInt(L, registry(L), ref, &table) && ttistable(&table)) {
		// The table stays referenced by the registry while luaS_new allocates.
		TString* key = luaS_new(L, name);
		TValue* top = s2v(L->top.p);
		if (!lookupStr(L, hvalue(&table), key, top)) setnilvalue(top);
		api_incr_top(L);
		type = ttype(s2v(L->top.p - 1));
	}
	lua_unlock(L);
	return type;
}

LUA_API int luaembed_rawfield(lua_State* L, const char* name) {
	lua_lock(L);
	TValue* top = s2v(L->top.p - 1);
	// The table stays on the stack while luaS_new allocates; the field
	// overwrites it only after the lookup.
	TString* key = luaS_new(L, name);
	if (!lookupStr(L, hvalue(top), key, top)) setnilvalue(top);
	const int type = ttype(top);
	lua_unlock(L);
	return type;
}

LUA_API int luaembed_rawindex(lua_State* L, lua_Integer n) {
	lua_lock(L);
	TValue* top = s2v(L->top.p - 1);
	if (!lookupInt(L, hvalue(top), n, top)) setnilvalue(top);
	const int type = ttype(top);
	lua_unlock(L);
	return type;
}

LUA_API int luaembed_raise(lua_State* L, int memoryError) {
	if (memoryError) {
		// As luaM_error: the protected call catching it sets the preallocated
		// "not enough memory" message, and its status is LUA_ERRMEM.
		luaD_throw(L, LUA_ERRMEM);
	}
	return lua_error(L);
}
