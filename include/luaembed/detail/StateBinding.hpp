#ifndef LUAEMBED_DETAIL_STATEBINDING_HPP
#define LUAEMBED_DETAIL_STATEBINDING_HPP

#include "../Describe.hpp"

#include <initializer_list>
#include <utility>

namespace Lua {

class State;

/**
 * @brief Class-binding facade, the @c binding member of a State: registers
 *        C++ classes, enums and functions.
 *
 *   state.binding.add<Vec, Mood>();                // by Lua::Describe<T>
 *   state.binding.type<Vec>("Vec").method<&Vec::length>("length");
 *   state.binding.function<&clamp>("Util", "clamp");
 *
 * Holds a reference to its owning State and carries no state of its own.
 * Neither copyable nor movable. Defined in <luaembed/Bind.hpp>, which code
 * that registers types includes.
 */
class Binding {
public:
	explicit Binding(State& owner) : m_state(owner) {}

	Binding(const Binding&) = delete;
	Binding& operator=(const Binding&) = delete;
	Binding(Binding&&) = delete;
	Binding& operator=(Binding&&) = delete;

	/**
	 * @brief Register classes and enums by their Lua::Describe<T>.
	 *
	 * A class brings its base classes along; other types it uses (properties,
	 * parameters) are added explicitly, in any order. A type already added is
	 * skipped. If Describe<T>::members throws, the type counts as not added.
	 */
	template <typename... T>
	void add() {
		(addOne<T>(), ...);
	}

	/**
	 * @brief Register the class T under @p name and return its metatable, to
	 *        add members to: the direct way, without a Lua::Describe<T>.
	 *
	 * The class starts with the operators T has, toString() and the
	 * destructor. Calling it again for T is fine and keeps the members.
	 */
	template <typename T>
	Metatable<T> type(const char* name);

	/**
	 * @brief Bind an enum: creates the global table @p name with one integer
	 *        field per value, and (with EnumCheck::Values, the default) makes
	 *        E parameters/properties accept only these values. Without a
	 *        Lua::Describe<E>; otherwise use add.
	 *
	 * Enums travel as Lua integers. Reading a name that does not exist
	 * (`Color.Rde`) raises, as does adding one. Calling the table maps a value
	 * back to its name (`Color(4)` -> "Blue", nil if unknown). Use
	 * EnumCheck::None for bit flags, whose combinations are not listed.
	 *
	 * @code
	 * lua.binding.enumeration<Color>("Color", {{"Red", Color::Red}, {"Green", Color::Green}});
	 * // Lua: paint(Color.Red)
	 * @endcode
	 */
	template <typename E>
	void enumeration(const char* name, std::initializer_list<std::pair<const char*, E>> values,
	                 EnumCheck check = EnumCheck::Values);

	/**
	 * @brief Bind a free function as `table.name`, for functions that belong
	 *        to no class; the global table @p table is created if missing.
	 *        Several functions are overloads (see Metatable::method).
	 *
	 * @throws std::runtime_error if the global @p table is not a table.
	 */
	template <auto... Fns>
	void function(const char* table, const char* name);

private:
	template <typename T>
	void addOne();
	template <typename T, typename... B>
	void addBases(Metatable<T>& metatable, Bases<B...>);

	State& m_state;
};

} // namespace Lua

#endif // LUAEMBED_DETAIL_STATEBINDING_HPP
