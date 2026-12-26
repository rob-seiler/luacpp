#ifndef LUAEMBED_LUAREF_HPP
#define LUAEMBED_LUAREF_HPP

#include "Basics.hpp"
#include "FieldProxy.hpp"
#include "Stack.hpp"
#include "StackGuard.hpp"
#include "Table.hpp"
#include "Type.hpp"
#include "TypeMismatchException.hpp"
#include "detail/TypeTraits.hpp"

#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

namespace detail {
class CallbackCall; // Function.hpp
}

/**
 * @brief Strong reference to a Lua value (any type), held from C++.
 *
 * The value stays alive as long as the LuaRef (or a copy) exists. Made by
 * State::makeRef, Variables::ref, State::load, field() or as a parameter of a
 * bound function (Stack<LuaRef>); pushed back wherever a value is pushed
 * (executeFunction arguments, Table::setElement, return values).
 *
 * - Copying makes a new reference to the same value; moving takes it over.
 * - A ref belongs to one VM. Using it with a State or lua_State of another VM
 *   throws std::logic_error; coroutines of the same VM are fine.
 * - A ref may outlive its VM: every access then throws std::logic_error,
 *   destroying or resetting it does nothing.
 * - A ref to a global holds the value the global had when the ref was made;
 *   reassigning the global later does not change the ref.
 * - Every access is raw (no metamethods), as with Table.
 * - Not thread-safe; the same rules as for State apply.
 *
 * A default-constructed LuaRef is empty: it reads as nil and belongs to no VM.
 */
class LuaRef {
public:
	LuaRef() noexcept = default;
	LuaRef(const LuaRef& other);
	LuaRef(LuaRef&& other) noexcept;
	LuaRef& operator=(const LuaRef& other);
	LuaRef& operator=(LuaRef&& other) noexcept;
	~LuaRef();

	/// Reference the value at @p index of @p state (stack unchanged). The VM
	/// must be wrapped by a Lua::State (std::logic_error otherwise).
	static LuaRef fromStack(lua_State* state, int index);

	/// Release the reference; the LuaRef is empty afterwards.
	void reset() noexcept;

	[[nodiscard]] Type type() const;
	[[nodiscard]] bool isNil() const { return type() == Type::Nil; }

	/// Read the value as T; throws TypeMismatchException if it is not a T
	/// (same conversion rules as Stack<T>::tryGet).
	template <typename T>
	[[nodiscard]] T get() const {
		assertOwnedRead<T>();
		if (m_main == nullptr) throw TypeMismatchException(Basics::getTypeFor<T>(), Type::Nil, "LuaRef");
		lua_State* state = pushValue();
		const StackGuard guard(state); // pops the value, also if the read throws
		std::optional<T> value = Stack<T>::tryGet(state, -1);
		const Type actual = Basics::getType(state, -1);
		if (!value) throw TypeMismatchException(Basics::getTypeFor<T>(), actual, "LuaRef");
		return std::move(*value);
	}

	/// Read the value as T; nullopt if it is not a T.
	template <typename T>
	[[nodiscard]] std::optional<T> tryGet() const {
		assertOwnedRead<T>();
		if (m_main == nullptr) return std::nullopt; // empty: no VM to read nil with
		lua_State* state = pushValue();
		const StackGuard guard(state); // pops the value, also if the read throws
		return Stack<T>::tryGet(state, -1);
	}

	/// Field @p key of the referenced table, raw. `field<T>(key)` reads it as
	/// T (std::optional, nullopt if missing or not a T); `field(key)` returns
	/// a LuaRef to it (nil if missing). Throws TypeMismatchException if the
	/// referenced value is not a table.
	template <typename T = void, typename Key>
	[[nodiscard]] auto field(Key key) const {
		lua_State* state = pushField(std::move(key));
		StackGuard guard(state); // pops the field on every exit
		if constexpr (std::is_void_v<T>) {
			return refTop();
		} else {
			assertOwnedRead<T>();
			return Stack<T>::tryGet(state, -1);
		}
	}

	/// Set field @p key of the referenced table (raw, the same key checks as
	/// Table::setElement). Throws TypeMismatchException if the value is not a table.
	template <typename Key, typename Value>
	void setField(Key key, Value value) const {
		lua_State* state = pushTable();
		StackGuard guard(state);
		Table(state, -1).setElement(std::move(key), std::move(value));
	}

	/**
	 * @brief setField that returns the ref, to build a table in one
	 *        expression:
	 *
	 *     Lua::LuaRef result = lua.newTable()
	 *         .set("ok", true)
	 *         .set("reason", std::optional<std::string>{})   // empty: no field
	 *         .set("measurements", lua.newTable().set("Fmax", 12.5));
	 *
	 * An empty std::optional writes nil, so the field is left out. A LuaRef
	 * value stores the referenced value itself: the same table under two keys
	 * is one table.
	 */
	template <typename Key, typename Value>
	LuaRef& set(Key key, Value value) & {
		setField(std::move(key), std::move(value));
		return *this;
	}
	template <typename Key, typename Value>
	LuaRef&& set(Key key, Value value) && {
		setField(std::move(key), std::move(value));
		return std::move(*this);
	}

	/// Give the referenced table the metatable registered under @p name
	/// (luaL_newmetatable, a bound class); false, and nothing changed, if
	/// there is none. Throws TypeMismatchException if the value is not a
	/// table: a bound userdata keeps the metatable its type checks rely on.
	bool setMetatable(const char* name) const;

	/**
	 * @brief Run the referenced main chunk (State::load) with @p env as its
	 *        globals (_ENV) from now on; nil for none.
	 *
	 * Sets the chunk's _ENV upvalue. This does not keep runs apart:
	 * functions the chunk defined in earlier runs share that upvalue and see
	 * @p env too, and tables put into @p env (libraries) are the real ones.
	 * Use IsolatedRun to run a chunk repeatedly with runs kept apart. Throws
	 * std::logic_error if the value is not a Lua function whose first upvalue
	 * is _ENV (a C function, a function not using globals, a function other
	 * than a main chunk stripped of names) or @p env belongs to another VM.
	 */
	void setEnvironment(const LuaRef& env) const;

	/// Raw equality of the referenced values; refs of different VMs are unequal.
	friend bool operator==(const LuaRef& a, const LuaRef& b);
	friend bool operator!=(const LuaRef& a, const LuaRef& b) { return !(a == b); }

	/// Push the value onto @p state (nil for an empty ref). Throws
	/// std::logic_error if the VM is gone or @p state belongs to another VM.
	void push(lua_State* state) const;

	/// Whether @p state belongs to this ref's VM (false for an empty ref).
	[[nodiscard]] bool belongsTo(lua_State* state) const noexcept;

	/**
	 * @brief A path into the referenced table: `cfg["window"]["width"].get<int>()`.
	 *        Resolved only by get / tryGet / set / ref; see FieldProxy.
	 *
	 * Started from a temporary LuaRef, the proxy takes the ref over.
	 */
	template <typename Key>
	[[nodiscard]] FieldProxy<detail::RefRoot, Key> operator[](Key key) const&;
	template <typename Key>
	[[nodiscard]] FieldProxy<detail::OwnedRefRoot, Key> operator[](Key key) &&;

private:
	friend class detail::CallbackCall;
	friend struct detail::LuaRefAccess;

	// The VM's main thread; throws std::logic_error for an empty ref or a
	// VM that is gone.
	lua_State* mainThread() const;

	template <typename T>
	static constexpr void assertOwnedRead() {
		static_assert(!detail::is_borrowed_string_v<T>,
		              "luaembed: read strings from a LuaRef as std::string; the value is "
		              "popped before the read returns.");
	}

	// Pushes the value onto m_main and returns m_main (not for an empty ref).
	lua_State* pushValue() const;
	// Pushes the referenced table onto m_main; throws TypeMismatchException
	// (stack unchanged) if the value is not a table.
	lua_State* pushTable() const;

	template <typename Key>
	lua_State* pushField(Key key) const {
		if constexpr (std::is_same_v<Key, const char*> || std::is_same_v<Key, char*>) {
			return pushStringField(key);
		} else {
			lua_State* state = pushTable();
			StackGuard guard(state); // drops the table if the key push throws
			Stack<Key>::push(state, std::move(key));
			rawGetAndRemoveTable(state);
			guard.release();
			return state;
		}
	}
	// pushField for a string key, in one lookup where possible.
	lua_State* pushStringField(const char* key) const;
	// table, key on top -> value on top (table removed).
	static void rawGetAndRemoveTable(lua_State* state);
	// A ref to the value on top of m_main (stack unchanged), of this ref's VM:
	// fromStack without looking the VM up again.
	LuaRef refTop() const;

	void release() noexcept;

	lua_State*          m_main = nullptr;     // main thread; nullptr = empty
	const void*         m_registry = nullptr; // VM identity: the registry table
	int                 m_ref = -1;           // LUA_REFNIL: nil (see LuaRef.cpp)
	std::weak_ptr<void> m_alive;              // the VM context's liveness token
};

/// A LuaRef parameter of a bound function takes any value (nil included).
template <>
struct Stack<LuaRef> {
	static void push(lua_State* state, const LuaRef& value) { value.push(state); }
	static LuaRef get(lua_State* state, int index) { return LuaRef::fromStack(state, index); }
	static std::optional<LuaRef> tryGet(lua_State* state, int index) {
		return LuaRef::fromStack(state, index);
	}
};

// FieldProxy members that need the complete LuaRef.

namespace detail {
struct OwnedRefRoot {
	LuaRef ref;
	lua_State* state() const { return LuaRefAccess::stateOf(ref); }
	void push(lua_State* state) const { ref.push(state); }
	bool pushField(lua_State* state, const char* key, Type& type) const {
		return refFieldStep(state, ref, key, type);
	}
	static constexpr const char* name() noexcept { return "(ref)"; }
};
} // namespace detail

template <typename Root, typename... Keys>
LuaRef FieldProxy<Root, Keys...>::ref() && {
	lua_State* state = m_root.state();
	if (state == nullptr) throw TypeMismatchException(Type::Table, Type::Nil, describe(0).c_str());
	const StackGuard guard(state, 0);
	std::size_t broken = 0;
	const Type type = walk<sizeof...(Keys)>(state, broken);
	if (broken != kWhole) throw TypeMismatchException(Type::Table, type, describe(broken).c_str());
	return LuaRef::fromStack(state, -1);
}

template <typename Key>
FieldProxy<detail::RefRoot, Key> LuaRef::operator[](Key key) const& {
	return FieldProxy<detail::RefRoot, Key>(detail::RefRoot{this}, std::tuple<Key>(std::move(key)));
}

template <typename Key>
FieldProxy<detail::OwnedRefRoot, Key> LuaRef::operator[](Key key) && {
	return FieldProxy<detail::OwnedRefRoot, Key>(detail::OwnedRefRoot{std::move(*this)},
	                                             std::tuple<Key>(std::move(key)));
}

} // namespace Lua

#endif // LUAEMBED_LUAREF_HPP
