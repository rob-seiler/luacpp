#ifndef LUACPP_LUATABLE_HPP
#define LUACPP_LUATABLE_HPP

#include "TypeMismatchException.hpp"
#include "Basics.hpp"
#include "Generic.hpp"
#include "Stack.hpp"
#include "detail/CString.hpp"

#include <string_view>
#include <functional>
#include <map>

struct lua_State;

namespace Lua {

class Table {
public:
	Table(lua_State* state, int index = -1, bool triggerMetaMethods = false);

	template <typename Key, typename Value>
	void setElement(Key key, Value value) {
		Stack<Key>::push(m_state, key);
		Stack<Value>::push(m_state, value);
		if (m_triggerMetaMethods) {
			setTable(m_state, m_tableIndex);
		} else {
			setTableRaw(m_state, m_tableIndex);
		}
	}

	template <typename T>
	Type getElement(T key) {
		Stack<T>::push(m_state, key);
		return m_triggerMetaMethods ? getTable(m_state, m_tableIndex) : getTableRaw(m_state, m_tableIndex);
	}

	// True if the value at @p index converts to T without raising. Numbers and
	// enums also need a value T can hold (an integer in range, a bound enum
	// value): a raising Stack<T>::get on the host side has no pcall to land in.
	template <typename T>
	bool matches(int index) {
		if constexpr (std::is_enum_v<T> ||
		              (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>)) {
			return Stack<T>::tryGet(m_state, index).has_value();
		} else {
			return Basics::isOfType(m_state, Basics::getTypeFor<T>(), index);
		}
	}

	template <typename T>
	bool readValue(const detail::CString& key, T& value) {
		getField(m_state, m_tableIndex, key.get());
		const bool retVal = matches<T>(-1);
		if (retVal) {
			value = Stack<T>::get(m_state, -1);
		}
		Basics::popStack(m_state, 1);
		return retVal;
	}

	std::map<Generic, Generic> readGeneric();

	template <typename Key, typename Value>
	std::map<Key, Value> read() {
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
	std::map<Key, Value> readIfMatching() noexcept {
		std::map<Key, Value> result;

		Basics::pushNil(m_state);  // Push a nil key to start the iteration
		while (getNext() != 0) {
			if (!matches<Key>(-2) || !matches<Value>(-1)) {
				Basics::popStack(m_state, 1);  // Pop the value, keep the key for the next iteration
				continue;
			}

			Key k = Stack<Key>::get(m_state, -2);
			Value v = Stack<Value>::get(m_state, -1);
			result[k] = v;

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

	void writeGeneric(const std::map<Generic, Generic>& map);

	/**
	 * \brief work on the nested table with the given name
	 * This method pushes the table with the given name from the table which is currently on the stack onto the stack and calls the given function.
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
	/**
	 * @brief applies the given key to the value on top of the stack
	 * 
	 * This method assumes the value to work on is on top of the stack. The second element on the stack is the table to work on.
	 * The value is popped and will be stored together with the given key in the table.
	*/
	static void applyKeyForValue(lua_State* state, const char* key, bool rawset = false);

	static Type getField(lua_State* state, int idx, const char* key);

	static Type getTable(lua_State* state, int idx);
	static Type getTableRaw(lua_State* state, int idx);

	static void setTable(lua_State* state, int idx);
	static void setTableRaw(lua_State* state, int idx);

	static int getNext(lua_State* state, int idx);

	int getNext() { return getNext(m_state, m_tableIndex); }

	lua_State* m_state;
	int m_tableIndex;
	bool m_triggerMetaMethods;
};

} // namespace Lua

#endif //LUACPP_LUATABLE_HPP