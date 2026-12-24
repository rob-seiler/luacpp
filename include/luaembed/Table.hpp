#ifndef LUAEMBED_LUATABLE_HPP
#define LUAEMBED_LUATABLE_HPP

#include "TypeMismatchException.hpp"
#include "Basics.hpp"
#include "Generic.hpp"
#include "Stack.hpp"
#include "StackGuard.hpp"
#include "detail/CString.hpp"

#include <string_view>
#include <functional>
#include <map>

struct lua_State;

namespace Lua {

/**
 * @brief View of a Lua table on the stack.
 *
 * Every access is raw: the host never runs a metamethod the script attached
 * to the table (it would run outside any pcall, where a Lua error aborts the
 * process).
 */
class Table {
public:
	/// Throws std::runtime_error if the value at @p index is not a table.
	Table(lua_State* state, int index = -1);

	/// Throws std::invalid_argument for a nil or NaN key (Lua cannot store
	/// one), and on the Registry for an integer key (see Registry); the
	/// stack and the table are then unchanged.
	template <typename Key, typename Value>
	void setElement(Key key, Value value) {
		StackGuard guard(m_state, 0); // drops the key if a push or the check throws
		Stack<Key>::push(m_state, key);
		checkKey(m_state, -1, m_integerKeysReserved);
		Stack<Value>::push(m_state, value);
		setTableRaw(m_state, m_tableIndex);
		guard.release();
	}

	template <typename T>
	Type getElement(T key) {
		Stack<T>::push(m_state, key);
		return getTableRaw(m_state, m_tableIndex);
	}

	// True if the value at @p index converts to T without raising: exactly
	// what Stack<T>::tryGet accepts, so the Stack<T>::get that follows never
	// raises (on the host side there is no pcall to land in).
	template <typename T>
	bool matches(int index) {
		return Stack<T>::tryGet(m_state, index).has_value();
	}

	template <typename T>
	bool readValue(const detail::CString& key, T& value) {
		assertOwnedRead<T>();
		getField(m_state, m_tableIndex, key.get());
		const bool retVal = matches<T>(-1);
		if (retVal) {
			value = Stack<T>::get(m_state, -1);
		}
		Basics::popStack(m_state, 1);
		return retVal;
	}

	/// Copy of the table (nested tables included). Entries with a function,
	/// userdata or thread key are skipped; such values read as nil.
	std::map<Generic, Generic> readGeneric();

	template <typename Key, typename Value>
	std::map<Key, Value> read() {
		assertOwnedRead<Key>();
		assertOwnedRead<Value>();
		std::map<Key, Value> result;

		Basics::pushNil(m_state);  // Push a nil key to start the iteration
		while (getNext() != 0) {
			try {
				if (!matches<Key>(-2)) {
					throw TypeMismatchException(Basics::getTypeFor<Key>(), Basics::getType(m_state, -2), "Key");
				}
				if (!matches<Value>(-1)) {
					throw TypeMismatchException(Basics::getTypeFor<Value>(), Basics::getType(m_state, -1), "Value");
				}

				Key k = Stack<Key>::get(m_state, -2);
				Value v = Stack<Value>::get(m_state, -1);
				result[k] = v;
			} catch (...) {
				Basics::popStack(m_state, 2);  // Pop the key and value from the stack
            	throw;  // Rethrow the exception
			}

			Basics::popStack(m_state, 1);  // Pop the value, keep the key for the next iteration
		}

		// No need to pop the table; it remains at the top of the stack
		return result;
	}

	template <typename Key, typename Value>
	std::map<Key, Value> readIfMatching() {
		assertOwnedRead<Key>();
		assertOwnedRead<Value>();
		std::map<Key, Value> result;

		Basics::pushNil(m_state);  // Push a nil key to start the iteration
		while (getNext() != 0) {
			try {
				if (matches<Key>(-2) && matches<Value>(-1)) {
					Key k = Stack<Key>::get(m_state, -2);
					Value v = Stack<Value>::get(m_state, -1);
					result[k] = v;
				}
			} catch (...) {
				Basics::popStack(m_state, 2);  // Pop the key and value from the stack
				throw;
			}

			Basics::popStack(m_state, 1);  // Pop the value, keep the key for the next iteration
		}

		// No need to pop the table; it remains at the top of the stack
		return result;
	}

    template <typename Key, typename Value>
    void write(const std::map<Key, Value>& map) {
        for (const auto& [key, value] : map) {
			setElement(key, value);
        }
    }

	/// Throws std::invalid_argument for a nil or NaN key, as setElement.
	/// Entries written before the throw stay in the table.
	void writeGeneric(const std::map<Generic, Generic>& map);

	/**
	 * \brief work on the nested table with the given name
	 * Pushes the field @p tableName of this table and, if it is a table,
	 * calls @p workOnTable with it. The stack is restored afterwards, also
	 * when @p workOnTable throws.
	*/
	void withTableDo(const detail::CString& tableName, std::function<void(Table&)> workOnTable);

	/**
	 * \brief assign a metatable to the table on top of the stack
	 * This method assumes the table to work on is on top of the stack.
	 * @param name The name of the metatable
	 * @return true if the metatable was found and assigned, false otherwise
	*/
	bool assignMetaTable(const char* name);
	
protected:
	// Reads pop the value (and key) before returning: a borrowed string would
	// point into a Lua string nothing keeps alive any more.
	template <typename T>
	static constexpr void assertOwnedRead() {
		static_assert(!detail::is_borrowed_string_v<T>,
		              "luaembed: std::string_view / const char* cannot be read from a "
		              "table — the Lua string may be freed once the table changes. "
		              "Use std::string.");
	}

	/// Pushes t[key] (raw) of the table at @p idx.
	static Type getField(lua_State* state, int idx, const char* key);

	static Type getTableRaw(lua_State* state, int idx);
	static void setTableRaw(lua_State* state, int idx);

	/// Throws std::invalid_argument if the value at @p idx is nil or NaN, or
	/// (with @p integerKeysReserved) a number with an integer value.
	static void checkKey(lua_State* state, int idx, bool integerKeysReserved);

	static int getNext(lua_State* state, int idx);

	int getNext() { return getNext(m_state, m_tableIndex); }

	lua_State* m_state;
	int m_tableIndex;
	// Set by Registry: its integer keys belong to luaL_ref and LUA_RIDX_*.
	bool m_integerKeysReserved = false;
};

} // namespace Lua

#endif //LUAEMBED_LUATABLE_HPP