#ifndef LUAEMBED_FIELDPROXY_HPP
#define LUAEMBED_FIELDPROXY_HPP

// Included by LuaRef.hpp, which defines the members that need the complete
// LuaRef (ref(), LuaRef::operator[], the root owning a ref).

#include "Basics.hpp"
#include "Stack.hpp"
#include "StackGuard.hpp"
#include "Table.hpp"
#include "Type.hpp"
#include "TypeMismatchException.hpp"
#include "detail/TypeTraits.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

class LuaRef;
class Variables;

namespace detail {

// Defined in src/FieldProxy.cpp.
// Room for a path walk on @p state (root, key, value); throws std::runtime_error.
void reservePathStack(lua_State* state);
// Pushes the globals table.
void pushGlobalsTable(lua_State* state);
// [..., table, key] -> [..., value], raw; returns the value's type.
Type rawGetStep(lua_State* state);
// [..., table] -> [..., table[key]], raw, for a string (non-null) or an
// integer key in one call; return the value's type.
Type rawFieldStep(lua_State* state, const char* key);
Type rawIndexStep(lua_State* state, long long key);
// The root and its field @p key in one call: pushes the field and stores its
// type in @p type; returns false (nothing pushed) where that cannot be done
// (a ref that holds no table), the caller then takes the step by step path.
bool globalFieldStep(lua_State* state, const char* key, Type& type);
bool refFieldStep(lua_State* state, const LuaRef& ref, const char* key, Type& type);
// [..., table, key, value] -> [..., table], raw (lua_rawset).
void rawSetStep(lua_State* state);
// [..., table, value] -> [..., table], raw, for an integer key (lua_rawseti).
void rawSetIndexStep(lua_State* state, long long key);

// A string key as a C string for the one-call steps, or null: other key types
// and std::string keys holding a NUL byte take the general path.
template <typename K>
const char* plainStringKey(const K& key) {
	if constexpr (std::is_same_v<K, const char*> || std::is_same_v<K, char*>) {
		return key;
	} else if constexpr (std::is_same_v<K, std::string>) {
		return key.find('\0') == std::string::npos ? key.c_str() : nullptr;
	} else {
		return nullptr;
	}
}

// An integer key for lua_rawgeti / lua_rawseti (fits a Lua integer).
template <typename K>
constexpr bool isIndexKey() {
	return std::is_integral_v<K> && !std::is_same_v<K, bool> &&
	       (sizeof(K) < sizeof(long long) || std::is_signed_v<K>);
}

// Appends @p key to a path text for error messages ("a.b[3]").
void appendPathKey(std::string& path, const char* key);
void appendPathKey(std::string& path, long long key);

template <typename K>
void appendPathKeyOf(std::string& path, const K& key) {
	if constexpr (std::is_convertible_v<const K&, const char*>) {
		appendPathKey(path, static_cast<const char*>(key));
	} else if constexpr (std::is_same_v<K, std::string>) {
		appendPathKey(path, key.c_str());
	} else if constexpr (std::is_integral_v<K> && !std::is_same_v<K, bool>) {
		appendPathKey(path, static_cast<long long>(key));
	} else {
		path += "[?]";
	}
}

// The start of a path: the globals table, a LuaRef the proxy points to, or a
// LuaRef it owns (built from a temporary). state() is null for an empty ref,
// which reads as nil.
struct GlobalsRoot {
	lua_State* L;
	lua_State* state() const noexcept { return L; }
	void push(lua_State* state) const { pushGlobalsTable(state); }
	bool pushField(lua_State* state, const char* key, Type& type) const {
		return globalFieldStep(state, key, type);
	}
	static constexpr const char* name() noexcept { return ""; }
};

struct LuaRefAccess {
	// The ref's main thread, null for an empty ref; throws std::logic_error
	// if its VM is gone. Defined in src/LuaRef.cpp.
	static lua_State* stateOf(const LuaRef& ref);
	// The registry reference the ref holds (LUA_REFNIL for nil or empty).
	static int registryIndex(const LuaRef& ref) noexcept;
};

struct RefRoot {
	const LuaRef* ref;
	lua_State* state() const { return LuaRefAccess::stateOf(*ref); }
	void push(lua_State* state) const; // src/FieldProxy.cpp
	bool pushField(lua_State* state, const char* key, Type& type) const {
		return refFieldStep(state, *ref, key, type);
	}
	static constexpr const char* name() noexcept { return "(ref)"; }
};

struct OwnedRefRoot; // LuaRef.hpp

} // namespace detail

/**
 * @brief A path into nested tables, resolved only when it is read, written
 *        or referenced: `lua.variables["config"]["window"]["width"]`.
 *
 * Made by `Variables::operator[]` (from the globals) and `LuaRef::operator[]`;
 * every further `[key]` adds a key. Building the path touches no Lua value and
 * never throws (beyond copying a std::string key); only the resolving calls do:
 *
 * - `get<T>()` throws TypeMismatchException if a step on the way is not a
 *   table or the value is not a T; `tryGet<T>()` returns nullopt instead.
 * - `set(value)` / `= value` writes the last key; throws TypeMismatchException
 *   if the table to write into is missing (nothing is created on the way) and
 *   std::invalid_argument for a nil or NaN key, as Table::setElement.
 * - `ref()` keeps the value as a LuaRef (nil if the last key is missing);
 *   throws like get if a step on the way is not a table.
 *
 * Every access is raw, as everywhere on the host side. No registry reference
 * is made on the way: the walk runs on the Lua stack, which is restored.
 *
 * A proxy lives for one expression: its keys may point at temporaries (a
 * `const char*` of a std::string), and a proxy started from a LuaRef points
 * at that ref. All members are therefore for rvalues only; keep the value
 * with ref() instead of the proxy.
 */
template <typename Root, typename... Keys>
class FieldProxy {
public:
	FieldProxy(const FieldProxy&) = delete;
	FieldProxy& operator=(const FieldProxy&) = delete;
	FieldProxy(FieldProxy&&) = default;
	FieldProxy& operator=(FieldProxy&&) = delete;
	~FieldProxy() = default;

	/// The path one key further.
	template <typename Key>
	[[nodiscard]] FieldProxy<Root, Keys..., Key> operator[](Key key) && {
		return FieldProxy<Root, Keys..., Key>(
		    std::move(m_root), std::tuple_cat(std::move(m_keys), std::tuple<Key>(std::move(key))));
	}

	/// The value as a T; throws TypeMismatchException if the path is broken
	/// or the value is no T.
	template <typename T>
	[[nodiscard]] T get() && {
		assertOwnedRead<T>();
		lua_State* state = m_root.state();
		if (state == nullptr) throw TypeMismatchException(Type::Table, Type::Nil, describe(0).c_str());
		const StackGuard guard(state, 0);
		std::size_t broken = 0;
		const Type type = walk<sizeof...(Keys)>(state, broken);
		if (broken != kWhole) throw TypeMismatchException(Type::Table, type, describe(broken).c_str());
		std::optional<T> value = Stack<T>::tryGet(state, -1);
		if (!value) throw TypeMismatchException(Basics::getTypeFor<T>(), type, describe(kWhole).c_str());
		return std::move(*value);
	}

	/// The value as a T, or nullopt if the path is broken or the value is no T.
	template <typename T>
	[[nodiscard]] std::optional<T> tryGet() && {
		assertOwnedRead<T>();
		lua_State* state = m_root.state();
		if (state == nullptr) return std::nullopt;
		const StackGuard guard(state, 0);
		std::size_t broken = 0;
		walk<sizeof...(Keys)>(state, broken);
		if (broken != kWhole) return std::nullopt;
		return Stack<T>::tryGet(state, -1);
	}

	/// Write @p value under the last key (raw).
	template <typename Value>
	void set(Value value) && {
		lua_State* state = m_root.state();
		if (state == nullptr) throw TypeMismatchException(Type::Table, Type::Nil, describe(0).c_str());
		const StackGuard guard(state, 0);
		std::size_t broken = 0;
		const Type type = walk<sizeof...(Keys) - 1>(state, broken);
		if (broken != kWhole || type != Type::Table) {
			throw TypeMismatchException(Type::Table, type,
			                            describe(broken != kWhole ? broken : sizeof...(Keys) - 1).c_str());
		}
		using Key = std::tuple_element_t<sizeof...(Keys) - 1, std::tuple<Keys...>>;
		const Key& key = std::get<sizeof...(Keys) - 1>(m_keys);
		if (const char* name = detail::plainStringKey(key)) {
			Basics::pushString(state, name);
			Stack<Value>::push(state, std::move(value));
			detail::rawSetStep(state);
		} else if constexpr (detail::isIndexKey<Key>()) {
			Stack<Value>::push(state, std::move(value));
			detail::rawSetIndexStep(state, static_cast<long long>(key));
		} else {
			Table(state, -1).setElement(key, std::move(value));
		}
	}

	/// set(value).
	// Returns nothing: the proxy is spent once written through.
	template <typename Value,
	          typename = std::enable_if_t<!std::is_base_of_v<FieldProxy, std::decay_t<Value>>>>
	void operator=(Value value) && { // NOLINT(cppcoreguidelines-c-copy-assignment-signature,misc-unconventional-assign-operator)
		std::move(*this).set(std::move(value));
	}

	/// The value as a LuaRef (nil if the last key is missing); throws
	/// TypeMismatchException if a step on the way is not a table.
	[[nodiscard]] LuaRef ref() &&;

private:
	template <typename, typename...>
	friend class FieldProxy;
	friend class Variables;
	friend class LuaRef;

	static constexpr std::size_t kWhole = static_cast<std::size_t>(-1);

	FieldProxy(Root root, std::tuple<Keys...> keys)
	    : m_root(std::move(root)), m_keys(std::move(keys)) {}

	template <typename T>
	static constexpr void assertOwnedRead() {
		static_assert(!detail::is_borrowed_string_v<T>,
		              "luaembed: read strings through a path as std::string; the value is "
		              "popped before the read returns.");
	}

	// Pushes the root, then follows the first Count keys. @p broken is the
	// number of keys followed before a value on the way was no table (its
	// type is returned), or kWhole when all were followed (the type of the
	// value reached is returned).
	template <std::size_t Count>
	Type walk(lua_State* state, std::size_t& broken) const {
		detail::reservePathStack(state);
		broken = kWhole;
		Type type = Type::Nil;
		if constexpr (Count > 0) {
			// Root and first key in one call where it can.
			if (const char* first = detail::plainStringKey(std::get<0>(m_keys))) {
				if (m_root.pushField(state, first, type)) {
					walkKeys<1>(state, type, broken, std::make_index_sequence<Count - 1>{});
					return type;
				}
			}
		}
		m_root.push(state);
		type = Basics::getType(state, -1);
		walkKeys<0>(state, type, broken, std::make_index_sequence<Count>{});
		return type;
	}

	template <std::size_t Offset, std::size_t... I>
	void walkKeys(lua_State* state, Type& type, std::size_t& broken, std::index_sequence<I...>) const {
		(void)((step<Offset + I>(state, type, broken)) && ...);
	}

	template <std::size_t I>
	bool step(lua_State* state, Type& type, std::size_t& broken) const {
		if (type != Type::Table) {
			broken = I;
			return false;
		}
		using Key = std::tuple_element_t<I, std::tuple<Keys...>>;
		const Key& key = std::get<I>(m_keys);
		if constexpr (std::is_same_v<Key, const char*> || std::is_same_v<Key, char*>) {
			if (key != nullptr) {
				type = detail::rawFieldStep(state, key);
				return true;
			}
		} else if constexpr (std::is_same_v<Key, std::string>) {
			// Keys with a NUL byte take the general path.
			if (key.find('\0') == std::string::npos) {
				type = detail::rawFieldStep(state, key.c_str());
				return true;
			}
		} else if constexpr (std::is_integral_v<Key> && !std::is_same_v<Key, bool>) {
			if constexpr (sizeof(Key) < sizeof(long long) || std::is_signed_v<Key>) {
				type = detail::rawIndexStep(state, static_cast<long long>(key));
				return true;
			}
		}
		Stack<Key>::push(state, key);
		type = detail::rawGetStep(state);
		return true;
	}

	// The path up to @p count keys (all for kWhole), for an error message.
	std::string describe(std::size_t count) const {
		std::string path = Root::name();
		describeKeys(path, count, std::index_sequence_for<Keys...>{});
		return path;
	}

	template <std::size_t... I>
	void describeKeys(std::string& path, std::size_t count, std::index_sequence<I...>) const {
		(void)((I < count ? (detail::appendPathKeyOf(path, std::get<I>(m_keys)), true) : false) && ...);
	}

	Root m_root;
	std::tuple<Keys...> m_keys;
};

} // namespace Lua

#endif // LUAEMBED_FIELDPROXY_HPP
