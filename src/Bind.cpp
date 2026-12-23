#include <detail/Bind.hpp>
#include <detail/UserDataRef.hpp>
#include <Basics.hpp>
#include "InheritanceFields.hpp"

#include <lua/lua.hpp>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

namespace Lua {
namespace detail {

namespace {

// Metatable layout of a bound class (all created by ensureDispatchersInstalled):
//   __methods / __getters / __setters  own members, raw.
//   __indexers / __newindexers  {string|integer|any = trampoline}: the
//       Bind::indexer / newIndexer functions by key kind, chained like the
//       other sub-tables.
//       Each sub-table has a metatable whose __index chains to the same
//       sub-table of the declared bases (a table for one base, a closure over
//       the ordered base list for several). Inherited lookups follow these
//       live chains, so nothing is copied and nothing can go stale.
//   __index    __methods itself while neither the class nor any ancestor has a
//              property (method calls never enter C), otherwise
//              propertyIndexDispatcher (also for indexers).
//   __newindex propertyNewindexDispatcher.
//   __len / __pairs  Bind::length / Bind::keys, on the class's own metatable.
// The class's private record (pushClassRecord) holds what the host reads back
// later: the upcasts (resolve and the cast cache: CastBlock), the reverse edges
// (kDerivedField) and the base order (kBaseOrderField). Scripts reach the
// metatable through getmetatable(obj) and may change anything in it, give it
// a metatable, or give its sub-tables one: the host therefore reads and
// writes it raw only and checks every value it reads.
//   kDerivedField  {derivedName = true}: reverse edges, used to switch derived
//                  classes to the dispatcher when an ancestor gains a property
//                  and to drop cast caches when the base graph changes.
//   kBaseOrderField  {baseName, ...} in Bind::base declaration order.
constexpr const char* kBaseOrderField = "baseorder";
constexpr const char* kSubTables[] = {"__methods", "__getters", "__setters",
                                      "__indexers", "__newindexers"};

// Raw t[name] of the table at @p idx, pushed; returns its type.
int rawGetField(lua_State* L, int idx, const char* name) {
	idx = lua_absindex(L, idx);
	lua_pushstring(L, name);
	return lua_rawget(L, idx);
}

// Raw t[name] = top of the table at @p idx; pops the value.
void rawSetField(lua_State* L, int idx, const char* name) {
	idx = lua_absindex(L, idx);
	lua_pushstring(L, name);
	lua_insert(L, -2);
	lua_rawset(L, idx);
}

// Returns the table field @p name of the table at @p idx, creating it if
// missing (or replaced by a non-table). Pushes the table.
void getOrCreateTable(lua_State* L, int idx, const char* name) {
	idx = lua_absindex(L, idx);
	if (rawGetField(L, idx, name) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushvalue(L, -1);
		rawSetField(L, idx, name);
	}
}

// Pushes the reverse edges of the class at @p mt, or returns false (nothing
// pushed) if it has none.
bool pushDerived(lua_State* L, int mt) {
	if (!pushClassRecord(L, mt, false)) {
		lua_pop(L, 1);
		return false;
	}
	const bool found = rawGetField(L, -1, kDerivedField) == LUA_TTABLE;
	lua_remove(L, -2); // record
	if (!found) lua_pop(L, 1);
	return found;
}

int callGetter(lua_State* L) {
	// Stack: [self, key, ..., getter]
	lua_pushvalue(L, 1);
	lua_call(L, 1, 1);
	return 1;
}

// Pushes the indexer (or assigner) of the table at @p indexers for the key
// at index 2: the one for its kind (string, integer value), else the Generic
// one. Returns false, nothing pushed, if there is none.
bool pushIndexerFor(lua_State* L, int indexers) {
	const char* kind = nullptr;
	const int type = lua_type(L, 2);
	if (type == LUA_TSTRING) {
		kind = "string";
	} else if (type == LUA_TNUMBER) {
		int isInteger = 0;
		(void)lua_tointegerx(L, 2, &isInteger); // 3.0 is an integer key, 3.5 is not
		if (isInteger) kind = "integer";
	}
	if (kind != nullptr) {
		lua_pushstring(L, kind);
		if (lua_gettable(L, indexers) == LUA_TFUNCTION) return true;
		lua_pop(L, 1);
	}
	lua_pushstring(L, "any");
	if (lua_gettable(L, indexers) == LUA_TFUNCTION) return true;
	lua_pop(L, 1);
	return false;
}

// Upvalues: own __methods, own __getters, own __indexers.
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
	lua_pop(L, 1);

	// Not a member: the indexer for the key, if any.
	if (pushIndexerFor(L, lua_upvalueindex(3))) {
		lua_pushvalue(L, 1);
		lua_pushvalue(L, 2);
		lua_call(L, 2, 1);
		return 1;
	}
	lua_pushnil(L);
	return 1;
}

// Upvalues: own __setters and own __newindexers (chained to the bases).
int propertyNewindexDispatcher(lua_State* L) {
	// Stack: [self, key, value]
	lua_pushvalue(L, 2);
	if (lua_gettable(L, lua_upvalueindex(1)) != LUA_TNIL) {
		lua_pushvalue(L, 1);
		lua_pushvalue(L, 3);
		lua_call(L, 2, 0);
		return 0;
	}
	lua_pop(L, 1);
	if (pushIndexerFor(L, lua_upvalueindex(2))) {
		lua_pushvalue(L, 1);
		lua_pushvalue(L, 2);
		lua_pushvalue(L, 3);
		lua_call(L, 3, 0);
		return 0;
	}
	// The key as is: luaL_optstring would raise "string expected" for a
	// non-string key and convert a number key in place.
	return luaL_error(L, "attempt to set unknown property '%s'",
	                  lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : luaL_typename(L, 2));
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
	rawGetField(L, mt, "__index");
	const bool result = lua_tocfunction(L, -1) == propertyIndexDispatcher;
	lua_pop(L, 1);
	return result;
}

// Switches the class at @p mt and, transitively, every class deriving from it
// to the property dispatcher. Classes already on the dispatcher are skipped:
// their descendants are on it too.
void switchToDispatcher(lua_State* L, int mt, int depth) {
	if (depth > kMaxInheritanceDepth || usesDispatcher(L, mt)) return;
	luaL_checkstack(L, 6, "luaembed: switchToDispatcher");

	getOrCreateTable(L, mt, "__methods");
	getOrCreateTable(L, mt, "__getters");
	getOrCreateTable(L, mt, "__indexers");
	lua_pushcclosure(L, propertyIndexDispatcher, 3);
	rawSetField(L, mt, "__index");

	if (pushDerived(L, mt)) {
		const int derived = lua_gettop(L);
		lua_pushnil(L);
		while (lua_next(L, derived) != 0) {
			lua_pop(L, 1);
			if (luaL_getmetatable(L, lua_tostring(L, -1)) == LUA_TTABLE) {
				switchToDispatcher(L, lua_gettop(L), depth + 1);
			}
			lua_pop(L, 1);
		}
		lua_pop(L, 1);
	}
}

// Drops the cast cache of the class at @p mt and of every class deriving from
// it: a newly declared base can add a path (and with it an ambiguity).
void clearCastCaches(lua_State* L, int mt, int depth) {
	if (depth > kMaxInheritanceDepth) return;
	luaL_checkstack(L, 4, "luaembed: clearCastCaches");
	if (CastBlock* casts = castBlock(L, mt, false)) casts->clear();

	if (pushDerived(L, mt)) {
		const int derived = lua_gettop(L);
		lua_pushnil(L);
		while (lua_next(L, derived) != 0) {
			lua_pop(L, 1);
			if (luaL_getmetatable(L, lua_tostring(L, -1)) == LUA_TTABLE) {
				clearCastCaches(L, lua_gettop(L), depth + 1);
			}
			lua_pop(L, 1);
		}
		lua_pop(L, 1);
	}
}

// Installs the sub-tables and the __index/__newindex handlers on the metatable
// currently at top of stack. Idempotent. Leaves the metatable on the stack.
void ensureDispatchersInstalled(lua_State* L) {
	const int mt = lua_gettop(L);
	if (rawGetField(L, mt, "__methods") == LUA_TTABLE) {
		lua_pop(L, 1);
		return;
	}
	lua_pop(L, 1);

	for (const char* sub : kSubTables) {
		lua_newtable(L);
		rawSetField(L, mt, sub);
	}

	// No properties yet: method lookups go straight to the table.
	rawGetField(L, mt, "__methods");
	rawSetField(L, mt, "__index");

	rawGetField(L, mt, "__setters");
	rawGetField(L, mt, "__newindexers");
	lua_pushcclosure(L, propertyNewindexDispatcher, 2);
	rawSetField(L, mt, "__newindex");
}

// Points the inherited chain of each sub-table of the class at @p mt to the
// matching sub-tables of its bases (kBaseOrderField).
// Pushes the sub-table @p sub of the base class named at order[i] (@p order:
// the base order table of a class record, written by the host only).
void pushBaseSubTable(lua_State* L, int order, lua_Integer i, const char* sub) {
	lua_rawgeti(L, order, i);
	luaL_getmetatable(L, lua_tostring(L, -1)); // registered by Bind::base
	getOrCreateTable(L, -1, sub);
	lua_replace(L, -3);
	lua_pop(L, 1);
}

void rebuildChains(lua_State* L, int mt, int record) {
	luaL_checkstack(L, 8, "luaembed: rebuildChains");
	getOrCreateTable(L, record, kBaseOrderField);
	const int order = lua_gettop(L);
	const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, order));

	for (const char* sub : kSubTables) {
		getOrCreateTable(L, mt, sub);
		if (!lua_getmetatable(L, -1)) {
			lua_newtable(L);
			lua_pushvalue(L, -1);
			lua_setmetatable(L, -3);
		}
		// Stack: [..., order, subTable, chainMt]
		if (n == 1) {
			pushBaseSubTable(L, order, 1, sub);
			rawSetField(L, -2, "__index");
		} else {
			lua_createtable(L, static_cast<int>(n), 0);
			for (lua_Integer i = 1; i <= n; ++i) {
				pushBaseSubTable(L, order, i, sub);
				lua_rawseti(L, -2, i);
			}
			lua_pushcclosure(L, multiBaseIndex, 1);
			rawSetField(L, -2, "__index");
		}
		lua_pop(L, 2); // chainMt + subTable
	}
	lua_pop(L, 1); // order
}

// pairs over a Bind::keys class. Upvalues: the key list, the position
// reached. Returns the next key whose value (obj[key]) is not nil.
int pairsIterator(lua_State* L) {
	// Stack: [self, previousKey]
	const int keys = lua_upvalueindex(1);
	lua_Integer position = lua_tointeger(L, lua_upvalueindex(2));
	for (;;) {
		++position;
		if (lua_rawgeti(L, keys, position) == LUA_TNIL) break; // end: returns the nil
		lua_pushvalue(L, -1);
		if (lua_gettable(L, 1) != LUA_TNIL) {
			lua_pushinteger(L, position);
			lua_replace(L, lua_upvalueindex(2));
			return 2;
		}
		lua_pop(L, 2); // gone since the loop started
	}
	lua_pushinteger(L, position);
	lua_replace(L, lua_upvalueindex(2));
	return 1;
}

[[noreturn]] void throwNotRegistered(const char* what, const char* metatableName) {
	throw std::runtime_error(std::string(what) + ": metatable '" + metatableName +
	                         "' not found. Call Metatable<T>::registerMetatable(state) first.");
}

} // anonymous namespace

bool isLuaEmbedDispatcher(int (*f)(lua_State*)) noexcept {
	return f == propertyIndexDispatcher || f == propertyNewindexDispatcher || f == pairsIterator;
}

void addIndexerToMetatable(lua_State* L,
                           const char* metatableName,
                           const char* table,
                           const char* kind,
                           Basics::NativeFunction func) {
	const bool reading = std::strcmp(table, "__indexers") == 0;
	if (luaL_getmetatable(L, metatableName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throwNotRegistered(reading ? "Bind::indexer" : "Bind::newIndexer", metatableName);
	}
	ensureDispatchersInstalled(L);
	getOrCreateTable(L, -1, table);
	lua_pushcfunction(L, func);
	rawSetField(L, -2, kind);
	lua_pop(L, 1);
	// Reads need the dispatcher, here and in every derived class; writes go
	// through it already.
	if (reading) switchToDispatcher(L, lua_gettop(L), 0);
	lua_pop(L, 1); // metatable
}

void addMetamethodToMetatable(lua_State* L,
                              const char* metatableName,
                              const char* event,
                              Basics::NativeFunction func) {
	if (luaL_getmetatable(L, metatableName) != LUA_TTABLE) {
		lua_pop(L, 1);
		throwNotRegistered(std::strcmp(event, "__len") == 0 ? "Bind::length" : "Bind::keys",
		                   metatableName);
	}
	lua_pushcfunction(L, func);
	rawSetField(L, -2, event);
	lua_pop(L, 1);
}

void pushKeyList(lua_State* L) {
	lua_newtable(L);
}

void appendKey(lua_State* L, std::int64_t position) {
	lua_rawseti(L, -2, static_cast<lua_Integer>(position));
}

int pushPairsIterator(lua_State* L) {
	// Stack: [self, ..., keyList]
	lua_pushinteger(L, 0);
	lua_pushcclosure(L, pairsIterator, 2);
	lua_pushvalue(L, 1);
	lua_pushnil(L);
	return 3;
}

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

	getOrCreateTable(L, -1, "__methods");
	lua_pushcfunction(L, func);
	rawSetField(L, -2, methodName);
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

	getOrCreateTable(L, -1, "__getters");
	lua_pushcfunction(L, getter);
	rawSetField(L, -2, propertyName);
	lua_pop(L, 1);

	// A read-only property still gets a __setters entry: it raises a clear
	// error and shadows a writable property of the same name in a base.
	getOrCreateTable(L, -1, "__setters");
	if (setter != nullptr) {
		lua_pushcfunction(L, setter);
	} else {
		lua_pushstring(L, propertyName);
		lua_pushcclosure(L, readOnlySetter, 1);
	}
	rawSetField(L, -2, propertyName);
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

	castBlock(L, derivedMt, true)->resolve = resolve;
	pushClassRecord(L, derivedMt, true);
	const int record = lua_gettop(L);

	getOrCreateTable(L, record, kBasesField);
	const bool alreadyDeclared = rawGetField(L, -1, baseName) != LUA_TNIL;
	lua_pop(L, 1);
	lua_pushlightuserdata(L, reinterpret_cast<void*>(upcast));
	rawSetField(L, -2, baseName);
	lua_pop(L, 1); // bases

	if (!alreadyDeclared) {
		getOrCreateTable(L, record, kBaseOrderField);
		lua_pushstring(L, baseName);
		lua_rawseti(L, -2, static_cast<lua_Integer>(lua_rawlen(L, -2)) + 1);
		lua_pop(L, 1);
		rebuildChains(L, derivedMt, record);
		clearCastCaches(L, derivedMt, 0);

		pushClassRecord(L, baseMt, true);
		getOrCreateTable(L, -1, kDerivedField);
		lua_pushboolean(L, 1);
		rawSetField(L, -2, derivedName);
		lua_pop(L, 2); // derived edges + base record
	}
	lua_pop(L, 1); // record

	// A base (or one of its ancestors) with properties needs the dispatcher
	// in the derived class too.
	if (usesDispatcher(L, baseMt)) switchToDispatcher(L, derivedMt, 0);
	lua_pop(L, 2); // derived + base metatable
}

void assignTopToTableField(lua_State* L,
                           const char* tableName,
                           const char* fieldName) {
	// Stack on entry: [..., value]
	if (Basics::pushGlobal(L, tableName) != Type::Table) {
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
	if (Basics::pushGlobal(L, tableName) != Type::Table) {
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
