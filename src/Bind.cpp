#include <detail/Bind.hpp>
#include <detail/UserDataRef.hpp>
#include <Basics.hpp>
#include "InheritanceFields.hpp"

#include <lua/lua.hpp>

#include <stdexcept>
#include <string>

namespace Lua {
namespace detail {

namespace {

bool findMember(lua_State* L, int mtIdx, const char* sub, int keyIdx, int depth);

// Looks up key @p keyIdx in the sub-table @p sub of every declared base of the
// metatable at @p mtIdx (kBasesField), depth-first and transitively. On a hit
// pushes the value and returns true; otherwise pushes nothing.
bool findInBases(lua_State* L, int mtIdx, const char* sub, int keyIdx, int depth) {
	if (depth > kMaxInheritanceDepth || !lua_checkstack(L, 5)) return false;

	if (lua_getfield(L, mtIdx, kBasesField) != LUA_TTABLE) {
		lua_pop(L, 1);
		return false;
	}
	const int bases = lua_gettop(L);
	lua_pushnil(L);
	while (lua_next(L, bases) != 0) {
		lua_pop(L, 1); // upcast function; keep the base name as the key
		if (luaL_getmetatable(L, lua_tostring(L, -1)) == LUA_TTABLE &&
		    findMember(L, lua_gettop(L), sub, keyIdx, depth + 1)) {
			// [bases, baseName, baseMt, value]
			lua_replace(L, bases);
			lua_settop(L, bases);
			return true;
		}
		lua_pop(L, 1); // base metatable (or nil)
	}
	lua_pop(L, 1); // bases
	return false;
}

// Own sub-table @p sub ("__methods", "__getters", "__setters") of the
// metatable at @p mtIdx first, then its bases. Pushes the value on a hit.
bool findMember(lua_State* L, int mtIdx, const char* sub, int keyIdx, int depth) {
	if (lua_getfield(L, mtIdx, sub) == LUA_TTABLE) {
		lua_pushvalue(L, keyIdx);
		if (lua_rawget(L, -2) != LUA_TNIL) {
			lua_remove(L, -2); // the sub-table
			return true;
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	return findInBases(L, mtIdx, sub, keyIdx, depth);
}

// Own sub-table only: one getfield + one rawget. Pushes the value on a hit.
bool findOwn(lua_State* L, int mtIdx, const char* sub, int keyIdx) {
	if (lua_getfield(L, mtIdx, sub) == LUA_TTABLE) {
		lua_pushvalue(L, keyIdx);
		if (lua_rawget(L, -2) != LUA_TNIL) {
			lua_remove(L, -2);
			return true;
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	return false;
}

// Bases only. A hit is copied into the own sub-table, so the next lookup of
// that key is an own hit. Pushes the value on a hit.
bool findInheritedCached(lua_State* L, int mtIdx, const char* sub, int keyIdx) {
	if (!findInBases(L, mtIdx, sub, keyIdx, 0)) return false;
	if (lua_getfield(L, mtIdx, sub) == LUA_TTABLE) {
		lua_pushvalue(L, keyIdx);
		lua_pushvalue(L, -3);
		lua_rawset(L, -3);
	}
	lua_pop(L, 1); // own sub-table (or non-table)
	return true;
}

int callGetter(lua_State* L) {
	// Stack: [self, key, ..., getter]
	lua_pushvalue(L, 1);
	lua_call(L, 1, 1);
	return 1;
}

int propertyIndexDispatcher(lua_State* L) {
	// Stack: [self, key]
	if (!lua_getmetatable(L, 1)) {
		lua_pushnil(L);
		return 1;
	}
	const int mt = lua_gettop(L);

	// All own members (methods, then properties) before anything inherited:
	// a derived class's own property must not be hidden by a base method of
	// the same name.
	if (findOwn(L, mt, "__methods", 2)) return 1;
	if (findOwn(L, mt, "__getters", 2)) return callGetter(L);
	if (findInheritedCached(L, mt, "__methods", 2)) return 1;
	if (findInheritedCached(L, mt, "__getters", 2)) return callGetter(L);

	lua_pushnil(L);
	return 1;
}

int propertyNewindexDispatcher(lua_State* L) {
	// Stack: [self, key, value]
	if (!lua_getmetatable(L, 1)) {
		return luaL_error(L, "userdata has no metatable");
	}
	const int mt = lua_gettop(L);

	if (findOwn(L, mt, "__setters", 2) || findInheritedCached(L, mt, "__setters", 2)) {
		lua_pushvalue(L, 1);
		lua_pushvalue(L, 3);
		lua_call(L, 2, 0);
		return 0;
	}

	return luaL_error(L, "attempt to set unknown property '%s'",
	                  luaL_optstring(L, 2, "?"));
}

// Installs the __index/__newindex dispatchers and the three sub-tables
// (__methods, __getters, __setters) on the metatable currently at top of stack.
// Idempotent: only installs once per metatable. Leaves the metatable on the stack.
void ensureDispatchersInstalled(lua_State* L) {
	lua_getfield(L, -1, "__methods");
	bool alreadyInstalled = lua_istable(L, -1);
	lua_pop(L, 1);
	if (alreadyInstalled) {
		return;
	}

	lua_newtable(L);
	lua_setfield(L, -2, "__methods");
	lua_newtable(L);
	lua_setfield(L, -2, "__getters");
	lua_newtable(L);
	lua_setfield(L, -2, "__setters");

	lua_pushcfunction(L, propertyIndexDispatcher);
	lua_setfield(L, -2, "__index");
	lua_pushcfunction(L, propertyNewindexDispatcher);
	lua_setfield(L, -2, "__newindex");
}

} // anonymous namespace

void addMethodToMetatable(lua_State* L,
                          const char* metatableName,
                          const char* methodName,
                          Basics::NativeFunction func) {
	if (luaL_getmetatable(L, metatableName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throw std::runtime_error(
			std::string("Bind::method('") + methodName +
			"'): metatable '" + metatableName +
			"' not found. Call Metatable<T>::registerMetatable(state) first.");
	}
	ensureDispatchersInstalled(L);

	lua_getfield(L, -1, "__methods");
	lua_pushcfunction(L, func);
	lua_setfield(L, -2, methodName);
	lua_pop(L, 2); // __methods + metatable
}

void addPropertyToMetatable(lua_State* L,
                            const char* metatableName,
                            const char* propertyName,
                            Basics::NativeFunction getter,
                            Basics::NativeFunction setter) {
	if (luaL_getmetatable(L, metatableName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throw std::runtime_error(
			std::string("Bind::property('") + propertyName +
			"'): metatable '" + metatableName +
			"' not found. Call Metatable<T>::registerMetatable(state) first.");
	}
	ensureDispatchersInstalled(L);

	lua_getfield(L, -1, "__getters");
	lua_pushcfunction(L, getter);
	lua_setfield(L, -2, propertyName);
	lua_pop(L, 1);

	lua_getfield(L, -1, "__setters");
	lua_pushcfunction(L, setter);
	lua_setfield(L, -2, propertyName);
	lua_pop(L, 1);

	lua_pop(L, 1); // metatable
}

void addBaseToMetatable(lua_State* L,
                        const char* derivedName,
                        const char* baseName,
                        ResolveFn resolve,
                        UpcastFn upcast) {
	if (luaL_getmetatable(L, baseName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throw std::runtime_error(
			std::string("Bind::base: base metatable '") + baseName +
			"' not found. Call Metatable<Base>::registerMetatable(state) first.");
	}
	lua_pop(L, 1);

	if (luaL_getmetatable(L, derivedName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throw std::runtime_error(
			std::string("Bind::base: metatable '") + derivedName +
			"' not found. Call Metatable<Derived>::registerMetatable(state) first.");
	}
	// The __index/__newindex dispatchers do the inherited lookup, so a
	// derived class needs them even before it binds a member of its own.
	ensureDispatchersInstalled(L);

	lua_pushlightuserdata(L, reinterpret_cast<void*>(resolve));
	lua_setfield(L, -2, kResolveField);

	if (lua_getfield(L, -1, kBasesField) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_setfield(L, -3, kBasesField);
	}
	lua_pushlightuserdata(L, reinterpret_cast<void*>(upcast));
	lua_setfield(L, -2, baseName);
	lua_pop(L, 2); // bases + metatable
}

void assignTopToTableField(lua_State* L,
                           const char* tableName,
                           const char* fieldName) {
	// Stack on entry: [..., value]
	if (lua_getglobal(L, tableName) != LUA_TTABLE) {
		lua_pop(L, 2); // discard non-table and the value
		throw std::runtime_error(
			std::string("Bind: cannot assign field '") + fieldName +
			"' — global '" + tableName +
			"' is not a table. Call Bind::constructor<T,...>(state, \"" +
			tableName + "\") first.");
	}
	// Stack: [..., value, table]
	lua_insert(L, -2); // [..., table, value]
	lua_setfield(L, -2, fieldName); // pops the value; sets table[field]=value
	lua_pop(L, 1); // pop the table
}

void setCallMetatableOnGlobal(lua_State* L,
                              const char* tableName,
                              Basics::NativeFunction callFn) {
	if (lua_getglobal(L, tableName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throw std::runtime_error(
			std::string("Bind: cannot attach __call metatable — global '") +
			tableName + "' is not a table.");
	}
	// Stack: [..., table]
	lua_newtable(L); // anonymous metatable, not registered by name
	lua_pushcfunction(L, callFn);
	lua_setfield(L, -2, "__call");
	lua_setmetatable(L, -2); // pops metatable, attaches to table
	lua_pop(L, 1); // pop the table
}

} // namespace detail
} // namespace Lua
