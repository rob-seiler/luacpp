#ifndef LUAEMBED_DETAIL_BIND_HPP
#define LUAEMBED_DETAIL_BIND_HPP

#include <initializer_list>
#include <utility>

struct lua_State;

namespace Lua {

class State;

/// Value checking of a bound enum (Bind::enumeration).
enum class EnumCheck {
	Values, ///< parameters/properties accept only the bound values
	None,   ///< any integer passes (bit flags)
};

/**
 * @brief One constructor signature among several, for overloaded
 *        constructors: `Bind::constructor<Vec, Lua::Args<>, Lua::Args<double, double>>`.
 */
template <typename... A>
struct Args {};

/**
 * @brief Picks one function of a C++ overload set by its signature, for
 *        binding overloads (`&Vec::scale` alone is ambiguous in C++):
 *
 * @code
 * Bind::method<Vec, Lua::resolve<Vec(double) const>(&Vec::scale),
 *                   Lua::resolve<Vec(double, double) const>(&Vec::scale)>(lua, "scale");
 * Bind::staticFunction<Lua::resolve<int(const char*)>(&parse),
 *                      Lua::resolve<int(const char*, int)>(&parse)>(lua, "Util", "parse");
 * @endcode
 */
template <typename Sig, typename C>
constexpr auto resolve(Sig C::* member) noexcept {
	return member;
}
template <typename Sig>
constexpr Sig* resolve(Sig* function) noexcept {
	return function;
}

/**
 * @brief Helper class for binding C++ types to Lua via metatables
 *
 * Reads naturally as a verb-noun pair:
 *   Bind::constructor<Vec, float, float>(lua, "Vec");
 *   Bind::method<Vec, &Vec::length>(lua, "length");
 */
class Bind {
public:
	/**
	 * @brief Register a C++ constructor as a callable Lua function
	 *
	 * Creates a global callable table that constructs instances of T directly
	 * into Lua userdata. Uses __call metamethod, so `Name(args)` from Lua
	 * invokes T's constructor.
	 *
	 * @code
	 * Bind::constructor<Vector2D, float, float>(lua, "Vector");
	 * // Lua: v = Vector(3, 4)
	 * @endcode
	 *
	 * Several constructors, each as Lua::Args<...>, pick the best match for
	 * the arguments (see method):
	 *
	 * @code
	 * Bind::constructor<Vector2D, Lua::Args<>, Lua::Args<float, float>>(lua, "Vector");
	 * @endcode
	 */
	template <typename T, typename... Args>
	static void constructor(State& state, const char* name);

	/**
	 * @brief Like constructor, but `Name(args)` creates T with
	 *        std::make_shared: the object is shared-owned, can be passed to
	 *        C++ as std::shared_ptr<T> / std::weak_ptr<T>, and
	 *        enable_shared_from_this works.
	 *
	 * @code
	 * Bind::sharedConstructor<Enemy, std::string>(lua, "Enemy");
	 * // Lua: e = Enemy("orc"); track(e)   -- void track(std::shared_ptr<Enemy>)
	 * @endcode
	 *
	 * Overloads as for constructor: `sharedConstructor<Enemy, Lua::Args<>, Lua::Args<std::string>>`.
	 */
	template <typename T, typename... Args>
	static void sharedConstructor(State& state, const char* name);

	/**
	 * @brief Add a method @p name returning a lock guard for T's mutex
	 *        (Lua::Synchronize<T>), for multi-step access from Lua:
	 *
	 * @code
	 * Bind::lockGuard<Enemy>(lua, "locked");
	 * // Lua:
	 * // do
	 * //   local g <close> = e:locked()
	 * //   if e.hp > 0 then e.hp = e.hp - dmg end
	 * // end                          -- unlocked here, also on error
	 * @endcode
	 *
	 * The guard unlocks on __close (use `<close>`), on guard:unlock(), or as a
	 * last resort when collected. guard:isLocked() reports its state.
	 */
	template <typename T>
	static void lockGuard(State& state, const char* name);

	/**
	 * @brief Bind an enum: creates the global table @p name with one integer
	 *        field per value, and (with EnumCheck::Values, the default) makes
	 *        E parameters/properties accept only these values.
	 *
	 * Enums travel as Lua integers. Reading a name that does not exist
	 * (`Color.Rde`) raises, as does adding one. Calling the table maps a value
	 * back to its name (`Color(4)` -> "Blue", nil if unknown). Use
	 * EnumCheck::None for bit flags, whose combinations are not listed.
	 *
	 * @code
	 * Bind::enumeration<Color>(lua, "Color", {{"Red", Color::Red}, {"Green", Color::Green}});
	 * // Lua: paint(Color.Red)
	 * @endcode
	 */
	template <typename E>
	static void enumeration(State& state, const char* name,
	                        std::initializer_list<std::pair<const char*, E>> values,
	                        EnumCheck check = EnumCheck::Values);

	/**
	 * @brief Bind a C++ member function as a Lua method on T's metatable
	 *
	 * Method goes into the metatable's __index table, dispatched via Lua's
	 * colon syntax. Prerequisite: Metatable<T>::registerMetatable(state).
	 *
	 * Return value handling:
	 *   - Primitives are pushed as Lua values.
	 *   - Bound classes returned by value become a new userdata (copy/move).
	 *   - U& / const U& / U* become a reference that writes through to the
	 *     C++ object and keeps `self` alive. Pointer nullptr becomes Lua nil.
	 *   - std::optional<U> is nil or a copy; std::tuple / std::pair become
	 *     multiple return values. See docs/class-binding.md.
	 *
	 * @throws std::runtime_error if T's metatable has not been registered.
	 *
	 * @code
	 * Bind::method<Vector2D, &Vector2D::length>(lua, "length");
	 * // Lua: v:length()
	 * @endcode
	 *
	 * Several methods under one name are overloads: a call picks the one
	 * whose parameters fit the Lua arguments best, by C++'s rule (exact
	 * types beat conversions in every argument, or the call is ambiguous).
	 * See docs/class-binding.md. One method keeps the direct call.
	 *
	 * @code
	 * Bind::method<Vec, &Vec::scaleBy, &Vec::scaleXY>(lua, "scale");
	 * @endcode
	 */
	template <typename T, auto... Methods>
	static void method(State& state, const char* name);

	/**
	 * @brief Bind a Lua property on T's metatable
	 *
	 * Either a data member or a computed property:
	 *   - `property<T, &T::field>`: `v.name` reads the field, `v.name = x`
	 *     writes it. A `const` field is bound read-only automatically.
	 *   - `property<T, &T::getX, &T::setX>`: reads call `getX()` (no
	 *     parameters), writes call `setX(value)` (one parameter).
	 *   - `property<T, &T::getX>`: computed and read-only.
	 *
	 * Writing a read-only property raises "property 'name' is read-only";
	 * writing an unknown key raises "attempt to set unknown property". See
	 * readOnlyProperty to expose a writable field read-only.
	 *
	 * @throws std::runtime_error if T's metatable has not been registered.
	 *
	 * @code
	 * Bind::property<Vec, &Vec::x>(lua, "x");
	 * Bind::property<Vec, &Vec::length, &Vec::setLength>(lua, "len");
	 * // Lua: print(v.x); v.x = 10; v.len = 1
	 * @endcode
	 */
	template <typename T, auto Getter, auto Setter = nullptr>
	static void property(State& state, const char* name);

	/**
	 * @brief Bind a read-only Lua property: a data member or a getter
	 *        (member function without parameters). Writing it from Lua raises
	 *        "property 'name' is read-only"; C++ can still change the field.
	 *
	 * @code
	 * Bind::readOnlyProperty<Vec, &Vec::id>(lua, "id");
	 * @endcode
	 */
	template <typename T, auto Getter>
	static void readOnlyProperty(State& state, const char* name);

	/**
	 * @brief Declare Base as a base class of Derived.
	 *
	 * Afterwards a Derived object is accepted wherever Base is expected
	 * (`Base&`, `const Base&`, `Base*`, a copy of `Base`), and the methods and
	 * properties bound on Base are reachable on Derived objects — also those
	 * bound later. Transitive: declaring C : B and B : A makes A's members
	 * reachable on C. Declare each direct base; multiple inheritance is
	 * supported.
	 *
	 * @throws std::runtime_error if either metatable has not been registered.
	 *
	 * @code
	 * Bind::base<Circle, Shape>(lua);
	 * // Lua: c = Circle(2); print(c:area())   -- area bound on Shape
	 * @endcode
	 */
	template <typename Derived, typename Base>
	static void base(State& state);

	/**
	 * @brief Resolve keys that are neither methods nor properties through a
	 *        member function: `obj[key]` calls `(obj.*Lookup)(key)`.
	 *
	 * The parameter type of Lookup selects the keys it serves: a string type
	 * (std::string, std::string_view) for string keys, an integer type for
	 * number keys with an integer value, Lua::Generic for every other key.
	 * One indexer per kind; a later one replaces an earlier. The key's Lua
	 * type picks the specific indexer first, the Generic one otherwise; a
	 * key no indexer takes, or one that does not convert, reads as nil.
	 * The result is pushed like a method's (std::optional / nullptr: nil).
	 *
	 * Own and inherited methods and properties come first: a method `count`
	 * hides the key "count". Indexers are inherited like methods.
	 *
	 * @code
	 * Bind::indexer<Modules, &Modules::byId>(lua);       // modules["press-1"]
	 * Bind::indexer<Modules, &Modules::byAddress>(lua);  // modules[0x12]
	 * @endcode
	 */
	template <typename T, auto Lookup>
	static void indexer(State& state);

	/**
	 * @brief Assignments to keys that are not properties:
	 *        `obj[key] = value` calls `(obj.*Assign)(key, value)`.
	 *
	 * Key kinds as for indexer. A key no assigner takes still raises
	 * "attempt to set unknown property"; a value that does not convert raises
	 * like a method argument.
	 */
	template <typename T, auto Assign>
	static void newIndexer(State& state);

	/**
	 * @brief `pairs(obj)`: iterates the keys `(obj.*KeyList)()` returns (a
	 *        container of keys), each with `obj[key]`; keys whose value is
	 *        nil by then are skipped. The keys are taken when the loop starts.
	 */
	template <typename T, auto KeyList>
	static void keys(State& state);

	/// `#obj` returns `(obj.*Size)()`.
	template <typename T, auto Size>
	static void length(State& state);

	/**
	 * @brief Attach a value as a static field on a constructor table.
	 *
	 * The table @p tableName must already exist (typically created by
	 * Bind::constructor). The value is pushed and assigned as a field on it.
	 *
	 * @throws std::runtime_error if @p tableName is not a global table.
	 *
	 * @code
	 * Bind::constructor<Vec, float, float>(lua, "Vec");
	 * Bind::staticField(lua, "Vec", "EPSILON", 0.001f);
	 * // Lua: print(Vec.EPSILON)
	 * @endcode
	 */
	template <typename V>
	static void staticField(State& state, const char* tableName, const char* fieldName, V value);

	/**
	 * @brief Attach a free (or static member) function as a static method on a constructor table.
	 *
	 * The function is called without a self argument; Lua arguments start at index 1.
	 * Return values are pushed via Metatable<R>::create when R is a user type,
	 * or as a Lua primitive when R is known to Stack.
	 *
	 * @throws std::runtime_error if @p tableName is not a global table.
	 *
	 * @code
	 * Bind::constructor<Vec, float, float>(lua, "Vec");
	 * Bind::staticFunction<&Vec::fromAngle>(lua, "Vec", "fromAngle");
	 * // Lua: v = Vec.fromAngle(3.14)
	 * @endcode
	 *
	 * Several functions are overloads, as for method.
	 */
	template <auto... Fns>
	static void staticFunction(State& state, const char* tableName, const char* funcName);
};

} // namespace Lua

// This header only declares Bind. The template implementations live in the
// public <luaembed/Bind.hpp>, which includes a complete State first and then
// defines these members. Translation units that register classes include
// <luaembed/Bind.hpp>; State.hpp alone is enough to *hold* the binding facade
// (its forwarders are dependent and need only this declaration).

#endif // LUAEMBED_DETAIL_BIND_HPP
