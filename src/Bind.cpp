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

// Metatable layout of a bound class (all created by ensureDispatchersInstalled):
//   __methods / __getters / __setters  own members, raw.
//       Each sub-table has a metatable whose __index chains to the same
//       sub-table of the declared bases (a table for one base, a closure over
//       the ordered base list for several). Inherited lookups follow these
//       live chains, so nothing is copied and nothing can go stale.
//   __index    __methods itself while neither the class nor any ancestor has a
//              property (method calls never enter C), otherwise
//              propertyIndexDispatcher.
//   __newindex propertyNewindexDispatcher.
//   kDerivedField  {derivedName = true}: reverse edges, used to switch derived
//                  classes to the dispatcher when an ancestor gains a property
//                  and to drop cast caches when the base graph changes.
//   kBaseOrderField  {baseName, ...} in Bind::base declaration order.
// The function pointers of the cast path (resolve, upcasts, cast cache) are
// not in the metatable but in the class's private record (pushClassRecord).
constexpr const char* kBaseOrderField = "__luacpp_baseorder";
constexpr const char* kSubTables[] = {"__methods", "__getters", "__setters"};

int callGetter(lua_State* L) {
	// Stack: [self, key, ..., getter]
	lua_pushvalue(L, 1);
	lua_call(L, 1, 1);
	return 1;
}

// Upvalues: own __methods, own __getters.
int propertyIndexDispatcher(lua_State* L) {
	// Stack: [self, key]
	const int methods = lua_upvalueindex(1);
	const int getters = lua_upvalueindex(2);

	// All own members (methods, then properties) before anything inherited:
	// a derived class's own property must not be hidden by a base method of
	// the same name.
	lua_pushvalue(L, 2);
	if (lua_rawget(L, methods) != LUA_TNIL) return 1;
	lua_pop(L, 1);
	lua_pushvalue(L, 2);
	if (lua_rawget(L, getters) != LUA_TNIL) return callGetter(L);
	lua_pop(L, 1);

	// Own keys missed raw, so these lookups only see the inherited chain.
	lua_pushvalue(L, 2);
	if (lua_gettable(L, methods) != LUA_TNIL) return 1;
	lua_pop(L, 1);
	lua_pushvalue(L, 2);
	if (lua_gettable(L, getters) != LUA_TNIL) return callGetter(L);
	return 1; // nil
}

// Upvalue: own __setters (chained to the bases).
int propertyNewindexDispatcher(lua_State* L) {
	// Stack: [self, key, value]
	lua_pushvalue(L, 2);
	if (lua_gettable(L, lua_upvalueindex(1)) != LUA_TNIL) {
		lua_pushvalue(L, 1);
		lua_pushvalue(L, 3);
		lua_call(L, 2, 0);
		return 0;
	}
	return luaL_error(L, "attempt to set unknown property '%s'",
	                  luaL_optstring(L, 2, "?"));
}

// __setters entry of a read-only property. Upvalue: the property name.
// Called by propertyNewindexDispatcher, so level 2 is the Lua code that wrote
// the property: the message points at that line like any other Lua error.
int readOnlySetter(lua_State* L) {
	luaL_where(L, 2);
	lua_pushfstring(L, "property '%s' is read-only",
	                lua_tostring(L, lua_upvalueindex(1)));
	lua_concat(L, 2);
	return lua_error(L);
}

// __index of a sub-table with several bases. Upvalue: array of the bases'
// matching sub-tables, in declaration order. Each lookup follows that base's
// own chain, so this is a depth-first search per base.
int multiBaseIndex(lua_State* L) {
	// Stack: [subTable, key]
	const int bases = lua_upvalueindex(1);
	const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, bases));
	for (lua_Integer i = 1; i <= n; ++i) {
		lua_rawgeti(L, bases, i);
		lua_pushvalue(L, 2);
		if (lua_gettable(L, -2) != LUA_TNIL) return 1;
		lua_pop(L, 2);
	}
	lua_pushnil(L);
	return 1;
}

bool usesDispatcher(lua_State* L, int mt) {
	lua_getfield(L, mt, "__index");
	const bool result = lua_tocfunction(L, -1) == propertyIndexDispatcher;
	lua_pop(L, 1);
	return result;
}

// Switches the class at @p mt and, transitively, every class deriving from it
// to the property dispatcher. Classes already on the dispatcher are skipped:
// their descendants are on it too.
void switchToDispatcher(lua_State* L, int mt, int depth) {
	if (depth > kMaxInheritanceDepth || usesDispatcher(L, mt)) return;
	luaL_checkstack(L, 6, "luacpp: switchToDispatcher");

	lua_getfield(L, mt, "__methods");
	lua_getfield(L, mt, "__getters");
	lua_pushcclosure(L, propertyIndexDispatcher, 2);
	lua_setfield(L, mt, "__index");

	if (lua_getfield(L, mt, kDerivedField) == LUA_TTABLE) {
		const int derived = lua_gettop(L);
		lua_pushnil(L);
		while (lua_next(L, derived) != 0) {
			lua_pop(L, 1);
			if (luaL_getmetatable(L, lua_tostring(L, -1)) == LUA_TTABLE) {
				switchToDispatcher(L, lua_gettop(L), depth + 1);
			}
			lua_pop(L, 1);
		}
	}
	lua_pop(L, 1);
}

// Drops the cast cache of the class at @p mt and of every class deriving from
// it: a newly declared base can add a path (and with it an ambiguity).
void clearCastCaches(lua_State* L, int mt, int depth) {
	if (depth > kMaxInheritanceDepth) return;
	luaL_checkstack(L, 4, "luacpp: clearCastCaches");
	if (pushClassRecord(L, mt, false)) {
		lua_pushnil(L);
		lua_setfield(L, -2, kCastCacheField);
	}
	lua_pop(L, 1); // record (or nil)

	if (lua_getfield(L, mt, kDerivedField) == LUA_TTABLE) {
		const int derived = lua_gettop(L);
		lua_pushnil(L);
		while (lua_next(L, derived) != 0) {
			lua_pop(L, 1);
			if (luaL_getmetatable(L, lua_tostring(L, -1)) == LUA_TTABLE) {
				clearCastCaches(L, lua_gettop(L), depth + 1);
			}
			lua_pop(L, 1);
		}
	}
	lua_pop(L, 1);
}

// Installs the sub-tables and the __index/__newindex handlers on the metatable
// currently at top of stack. Idempotent. Leaves the metatable on the stack.
void ensureDispatchersInstalled(lua_State* L) {
	const int mt = lua_gettop(L);
	if (lua_getfield(L, mt, "__methods") == LUA_TTABLE) {
		lua_pop(L, 1);
		return;
	}
	lua_pop(L, 1);

	for (const char* sub : kSubTables) {
		lua_newtable(L);
		lua_setfield(L, mt, sub);
	}

	// No properties yet: method lookups go straight to the table.
	lua_getfield(L, mt, "__methods");
	lua_setfield(L, mt, "__index");

	lua_getfield(L, mt, "__setters");
	lua_pushcclosure(L, propertyNewindexDispatcher, 1);
	lua_setfield(L, mt, "__newindex");
}

// Points the inherited chain of each sub-table of the class at @p mt to the
// matching sub-tables of its bases (kBaseOrderField).
void rebuildChains(lua_State* L, int mt) {
	luaL_checkstack(L, 8, "luacpp: rebuildChains");
	lua_getfield(L, mt, kBaseOrderField);
	const int order = lua_gettop(L);
	const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, order));

	for (const char* sub : kSubTables) {
		lua_getfield(L, mt, sub);
		if (!lua_getmetatable(L, -1)) {
			lua_newtable(L);
			lua_pushvalue(L, -1);
			lua_setmetatable(L, -3);
		}
		// Stack: [..., order, subTable, chainMt]
		if (n == 1) {
			lua_rawgeti(L, order, 1);
			luaL_getmetatable(L, lua_tostring(L, -1));
			lua_getfield(L, -1, sub);
			lua_setfield(L, -4, "__index");
			lua_pop(L, 2); // base metatable + base name
		} else {
			lua_createtable(L, static_cast<int>(n), 0);
			for (lua_Integer i = 1; i <= n; ++i) {
				lua_rawgeti(L, order, i);
				luaL_getmetatable(L, lua_tostring(L, -1));
				lua_getfield(L, -1, sub);
				lua_rawseti(L, -4, i);
				lua_pop(L, 2);
			}
			lua_pushcclosure(L, multiBaseIndex, 1);
			lua_setfield(L, -2, "__index");
		}
		lua_pop(L, 2); // chainMt + subTable
	}
	lua_pop(L, 1); // order
}

// Returns the table field @p name of the table at @p idx, creating it if
// missing. Pushes the table.
void getOrCreateTable(lua_State* L, int idx, const char* name) {
	if (lua_getfield(L, idx, name) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_setfield(L, idx, name);
	}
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

	// A read-only property still gets a __setters entry: it raises a clear
	// error and shadows a writable property of the same name in a base.
	lua_getfield(L, -1, "__setters");
	if (setter != nullptr) {
		lua_pushcfunction(L, setter);
	} else {
		lua_pushstring(L, propertyName);
		lua_pushcclosure(L, readOnlySetter, 1);
	}
	lua_setfield(L, -2, propertyName);
	lua_pop(L, 1);

	// Getters need the dispatcher, here and in every derived class.
	switchToDispatcher(L, lua_gettop(L), 0);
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
	// Both ends need the sub-tables: the derived chain points into the base's.
	ensureDispatchersInstalled(L);
	const int baseMt = lua_gettop(L);

	if (luaL_getmetatable(L, derivedName) != LUA_TTABLE) {
		lua_pop(L, 2);
		throw std::runtime_error(
			std::string("Bind::base: metatable '") + derivedName +
			"' not found. Call Metatable<Derived>::registerMetatable(state) first.");
	}
	ensureDispatchersInstalled(L);
	const int derivedMt = lua_gettop(L);

	pushClassRecord(L, derivedMt, true);
	const int record = lua_gettop(L);
	lua_pushlightuserdata(L, reinterpret_cast<void*>(resolve));
	lua_setfield(L, record, kResolveField);

	getOrCreateTable(L, record, kBasesField);
	const bool alreadyDeclared = lua_getfield(L, -1, baseName) != LUA_TNIL;
	lua_pop(L, 1);
	lua_pushlightuserdata(L, reinterpret_cast<void*>(upcast));
	lua_setfield(L, -2, baseName);
	lua_pop(L, 2); // bases + record

	if (!alreadyDeclared) {
		getOrCreateTable(L, derivedMt, kBaseOrderField);
		lua_pushstring(L, baseName);
		lua_rawseti(L, -2, static_cast<lua_Integer>(lua_rawlen(L, -2)) + 1);
		lua_pop(L, 1);
		rebuildChains(L, derivedMt);
		clearCastCaches(L, derivedMt, 0);

		getOrCreateTable(L, baseMt, kDerivedField);
		lua_pushboolean(L, 1);
		lua_setfield(L, -2, derivedName);
		lua_pop(L, 1);
	}

	// A base (or one of its ancestors) with properties needs the dispatcher
	// in the derived class too.
	if (usesDispatcher(L, baseMt)) switchToDispatcher(L, derivedMt, 0);
	lua_pop(L, 2); // derived + base metatable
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
	// Raw: a binding from C++ may add to a table that refuses new keys from
	// Lua (a bound enum's __newindex).
	lua_insert(L, -2); // [..., table, value]
	lua_pushstring(L, fieldName);
	lua_insert(L, -2); // [..., table, key, value]
	lua_rawset(L, -3);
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
