#include <Table.hpp>
#include <Basics.hpp>
#include <Stack.hpp>
#include <StackGuard.hpp>

#include <lua/lua.hpp>
#include <cmath>
#include <stdexcept>

namespace Lua {

Table::Table(lua_State* state, int index)
: m_state(state), m_tableIndex(lua_absindex(state, index))
{
	if (!Basics::isOfType(state, Type::Table, index)) {
		throw std::runtime_error("Lua::Table: the value is not a table");
	}
}

std::map<Generic, Generic> Table::readGeneric() {
	return detail::readGenericTable(m_state, m_tableIndex);
}

void Table::writeGeneric(const std::map<Generic, Generic>& map) {
	for (const auto& [key, value] : map) {
		StackGuard guard(m_state, 0); // drops a pushed key if the next step throws
		if (Generic::toStack(key, m_state) != Generic::ErrorCode::NoError) {
			throw std::invalid_argument("Lua::Table: unsupported key type");
		}
		checkKey(m_state, -1, m_integerKeysReserved);
		if (Generic::toStack(value, m_state) != Generic::ErrorCode::NoError) {
			throw std::invalid_argument("Lua::Table: unsupported value type");
		}
		lua_rawset(m_state, m_tableIndex);
		guard.release();
	}
}

void Table::withTableDo(const detail::CString& tableName, std::function<void(Table&)> workOnTable) {
	StackGuard guard(m_state, 0); // also when workOnTable throws
	if (getField(m_state, m_tableIndex, tableName.get()) == Type::Table) {
		Table table(m_state, -1); //the table is on top of the stack
		workOnTable(table);
	}
}

bool Table::assignMetaTable(const char* name) {
	if (luaL_getmetatable(m_state, name) == LUA_TTABLE) {
		//stack assumption:
		//-1: metatable
		//-2: table to assign the metatable to
		lua_setmetatable(m_state, -2);
		return true;
	}
	lua_pop(m_state, 1); // the nil
	return false;
}

Type Table::getField(lua_State* state, int idx, const char* key) {
	idx = lua_absindex(state, idx);
	lua_pushstring(state, key);
	return static_cast<Type>(lua_rawget(state, idx));
}

Type Table::getTableRaw(lua_State* state, int idx) {
	return static_cast<Type>(lua_rawget(state, idx));
}

void Table::setTableRaw(lua_State* state, int idx) {
	lua_rawset(state, idx);
}

void Table::checkKey(lua_State* state, int idx, bool integerKeysReserved) {
	const int type = lua_type(state, idx);
	const bool nan = type == LUA_TNUMBER && !lua_isinteger(state, idx) &&
	                 std::isnan(lua_tonumber(state, idx));
	if (type == LUA_TNIL || nan) {
		throw std::invalid_argument("Lua::Table: a table key cannot be nil or NaN");
	}
	if (integerKeysReserved && type == LUA_TNUMBER) {
		// Lua stores a float with an integer value (2.0) under the integer key.
		int isInteger = 0;
		(void)lua_tointegerx(state, idx, &isInteger); // true for 2.0, false for 2.5
		if (isInteger) {
			throw std::invalid_argument(
				"Lua::Registry: integer keys belong to luaL_ref and Lua's own entries "
				"(LUA_RIDX_GLOBALS, LUA_RIDX_MAINTHREAD); use a string key");
		}
	}
}

int Table::getNext(lua_State* state, int idx) {
	return lua_next(state, idx);
}

} // namespace Lua
