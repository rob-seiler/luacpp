#ifndef LUAEMBED_DETAIL_STATEBINDING_HPP
#define LUAEMBED_DETAIL_STATEBINDING_HPP

#include "Bind.hpp" // Bind must be a complete type to name Bind::method etc.

#include <utility> // std::forward

namespace Lua {

class State;

/**
 * @brief Class-binding facade: register C++ types, methods and properties.
 *
 * Reached as the @c binding member of a State:
 *   state.binding.constructor<Vec, float, float>("Vec");
 *   state.binding.method<Vec, &Vec::length>("length");
 *
 * Thin forwarder over @ref Bind — holds a reference to its owning State and
 * carries no state of its own. Neither copyable nor movable.
 *
 * The forwarders are defined inline here even though State is only
 * forward-declared: each body merely *passes* the State& on to a Bind::
 * member template. `Bind::constructor<T,...>` is a dependent template-id, so
 * its instantiation (which needs State complete) is deferred to the caller's
 * site — where <luaembed/State.hpp> has already pulled in Bind's definitions.
 */
class Binding {
public:
	explicit Binding(State& owner) : m_state(owner) {}

	Binding(const Binding&) = delete;
	Binding& operator=(const Binding&) = delete;
	Binding(Binding&&) = delete;
	Binding& operator=(Binding&&) = delete;

	/// Register binding classes (see DefaultMetatable), in the given order: a
	/// base class before the classes derived from it.
	template <typename... Bindings>
	void add() {
		(Bindings::registerMetatable(m_state), ...);
	}

	/// Bind a C++ constructor for T as a callable Lua function named @p name;
	/// several, each as Lua::Args<...>, are overloads.
	template <typename T, typename... Args>
	void constructor(const char* name) {
		Bind::constructor<T, Args...>(m_state, name);
	}

	/// Like constructor, but objects are created with std::make_shared and
	/// can be passed to C++ as std::shared_ptr<T> / std::weak_ptr<T>.
	template <typename T, typename... Args>
	void sharedConstructor(const char* name) {
		Bind::sharedConstructor<T, Args...>(m_state, name);
	}

	/// Add a method @p name returning a lock guard for T's mutex
	/// (Lua::Synchronize<T>); use it with `local g <close> = obj:name()`.
	template <typename T>
	void lockGuard(const char* name) {
		Bind::lockGuard<T>(m_state, name);
	}

	/// Bind an enum as the global table @p name (one integer per value);
	/// E parameters/properties then accept only these values unless
	/// @p check is EnumCheck::None (bit flags).
	template <typename E>
	void enumeration(const char* name, std::initializer_list<std::pair<const char*, E>> values,
	                 EnumCheck check = EnumCheck::Values) {
		Bind::enumeration<E>(m_state, name, values, check);
	}

	/// Bind a C++ member function as a Lua method on T's metatable; several
	/// are overloads (see Bind::method).
	/// Prerequisite: Metatable<T>::registerMetatable(state) must have run.
	template <typename T, auto... Methods>
	void method(const char* name) {
		Bind::method<T, Methods...>(m_state, name);
	}

	/// Bind a Lua property on T's metatable: a data member (`const` members
	/// are read-only), or a getter and optional setter member function.
	/// Prerequisite: Metatable<T>::registerMetatable(state) must have run.
	template <typename T, auto Getter, auto Setter = nullptr>
	void property(const char* name) {
		Bind::property<T, Getter, Setter>(m_state, name);
	}

	/// Bind a read-only Lua property: a data member or a getter.
	template <typename T, auto Getter>
	void readOnlyProperty(const char* name) {
		Bind::readOnlyProperty<T, Getter>(m_state, name);
	}

	/// Declare Base as a base class of Derived (methods, properties and
	/// argument conversion are inherited).
	/// Prerequisite: both metatables must be registered.
	template <typename Derived, typename Base>
	void base() {
		Bind::base<Derived, Base>(m_state);
	}

	/// Resolve other keys of T through a member function (`obj[key]`); see
	/// Bind::indexer.
	template <typename T, auto Lookup>
	void indexer() {
		Bind::indexer<T, Lookup>(m_state);
	}

	/// Assignments to other keys of T (`obj[key] = value`); see Bind::newIndexer.
	template <typename T, auto Assign>
	void newIndexer() {
		Bind::newIndexer<T, Assign>(m_state);
	}

	/// `pairs(obj)` over the keys a member function returns; see Bind::keys.
	template <typename T, auto KeyList>
	void keys() {
		Bind::keys<T, KeyList>(m_state);
	}

	/// `#obj` through a member function; see Bind::length.
	template <typename T, auto Size>
	void length() {
		Bind::length<T, Size>(m_state);
	}

	/// Attach a value as a static field on an existing constructor table.
	template <typename V>
	void staticField(const char* tableName, const char* fieldName, V value) {
		Bind::staticField(m_state, tableName, fieldName, std::forward<V>(value));
	}

	/// Attach a free function as a static method on an existing constructor
	/// table; several are overloads (see Bind::method).
	template <auto... Fns>
	void staticFunction(const char* tableName, const char* funcName) {
		Bind::staticFunction<Fns...>(m_state, tableName, funcName);
	}

private:
	State& m_state;
};

} // namespace Lua

#endif // LUAEMBED_DETAIL_STATEBINDING_HPP
