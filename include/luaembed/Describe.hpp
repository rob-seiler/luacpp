#ifndef LUAEMBED_DESCRIBE_HPP
#define LUAEMBED_DESCRIBE_HPP

// Declares what describes a class or enum to Lua: Lua::Describe<T>, Bases,
// Metatable<T>. Light enough for the header of a described class; the .cpp
// that defines Describe<T>::members, and the code that calls binding.add,
// include <luaembed/Bind.hpp>.

#include <string>
#include <utility> // std::pair, the values of a described enum

namespace Lua {

class State;
class Binding;

/// Value checking of a bound enum (Binding::enumeration).
enum class EnumCheck {
	Values, ///< parameters/properties accept only the bound values
	None,   ///< any integer passes (bit flags)
};

/**
 * @brief One constructor signature among several, for overloaded
 *        constructors: `mt.constructor<Lua::Args<>, Lua::Args<double, double>>()`.
 */
template <typename... A>
struct Args {};

/// The base classes of a described class: `using Bases = Lua::Bases<Entity>;`.
template <typename... B>
struct Bases {};

/**
 * @brief Picks one function of a C++ overload set by its signature, for
 *        binding overloads (`&Vec::scale` alone is ambiguous in C++):
 *
 * @code
 * mt.method<Lua::resolve<Vec(double) const>(&Vec::scale),
 *           Lua::resolve<Vec(double, double) const>(&Vec::scale)>("scale");
 * lua.binding.function<Lua::resolve<int(const char*)>(&parse),
 *                      Lua::resolve<int(const char*, int)>(&parse)>("Util", "parse");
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
 * @brief What scripts see of a class or enum: specialize it once per type,
 *        `lua.binding.add<T>()` registers the type by it.
 *
 * A class:
 *
 * @code
 * template <>
 * struct Lua::Describe<Enemy> {
 *     static constexpr const char* name = "Enemy"; // in Lua
 *     using Bases = Lua::Bases<Entity>;            // optional; added first
 *
 *     static void members(Lua::Metatable<Enemy>& mt) {
 *         mt.constructor<std::string, int>();
 *         mt.property<&Enemy::strength>("strength");
 *         mt.method<&Enemy::hit>("hit");
 *     }
 * };
 * @endcode
 *
 * An enum (`check` is optional, see EnumCheck):
 *
 * @code
 * template <>
 * struct Lua::Describe<Mood> {
 *     static constexpr const char* name = "Mood";
 *     static constexpr std::pair<const char*, Mood> values[] = {
 *         {"Idle", Mood::Idle}, {"Chasing", Mood::Chasing}};
 * };
 * @endcode
 *
 * `members` can be declared here and defined in a .cpp file, which alone then
 * includes <luaembed/Bind.hpp> and compiles the binding.
 *
 * Only the code calling add() has to see the specialization, without it add()
 * does not compile; everything else finds the type through the VM.
 */
template <typename T>
struct Describe;

/**
 * @brief The Lua metatable of the bound class T: adds the members scripts can
 *        use.
 *
 * Passed to Describe<T>::members, or returned by lua.binding.type<T>("Name").
 * A short-lived handle: it refers to the State and must not outlive it. The
 * metatable itself stays in the VM and serves every object of the class.
 *
 * Constructors and static members go into a global table with the class's Lua
 * name, created when the first of them is added.
 */
template <typename T>
class Metatable {
public:
	/**
	 * @brief Make the class callable: `Name(args)` constructs a T owned by Lua.
	 *
	 * @code
	 * mt.constructor<float, float>(); // Lua: v = Vec(3, 4)
	 * @endcode
	 *
	 * Several constructors, each as Lua::Args<...>, pick the best match for
	 * the arguments (see method):
	 *
	 * @code
	 * mt.constructor<Lua::Args<>, Lua::Args<float, float>>();
	 * @endcode
	 */
	template <typename... Args>
	void constructor();

	/**
	 * @brief Like constructor, but `Name(args)` creates T with
	 *        std::make_shared: the object is shared-owned, can be passed to
	 *        C++ as std::shared_ptr<T> / std::weak_ptr<T>, and
	 *        enable_shared_from_this works.
	 *
	 * @code
	 * mt.sharedConstructor<std::string>();
	 * // Lua: e = Enemy("orc"); track(e)   -- void track(std::shared_ptr<Enemy>)
	 * @endcode
	 */
	template <typename... Args>
	void sharedConstructor();

	/**
	 * @brief Bind a member function as a Lua method, `obj:name(...)`.
	 *
	 * Return value handling:
	 *   - Primitives are pushed as Lua values.
	 *   - Bound classes returned by value become a new userdata (copy/move).
	 *   - U& / const U& / U* become a reference that writes through to the
	 *     C++ object and keeps `self` alive. Pointer nullptr becomes Lua nil.
	 *   - std::optional<U> is nil or a copy; std::tuple / std::pair become
	 *     multiple return values. See docs/class-binding.md.
	 *
	 * Several methods under one name are overloads: a call picks the one
	 * whose parameters fit the Lua arguments best, by C++'s rule (exact
	 * types beat conversions in every argument, or the call is ambiguous).
	 * One method keeps the direct call.
	 *
	 * @code
	 * mt.method<&Vec::length>("length");
	 * mt.method<&Vec::scaleBy, &Vec::scaleXY>("scale");
	 * @endcode
	 */
	template <auto... Methods>
	void method(const char* name);

	/**
	 * @brief Bind a Lua property, either a data member or a computed one:
	 *
	 *   - `property<&T::field>`: `v.name` reads the field, `v.name = x`
	 *     writes it. A `const` field is bound read-only automatically.
	 *   - `property<&T::getX, &T::setX>`: reads call `getX()` (no
	 *     parameters), writes call `setX(value)` (one parameter).
	 *   - `property<&T::getX>`: computed and read-only.
	 *
	 * Writing a read-only property raises "property 'name' is read-only";
	 * writing an unknown key raises "attempt to set unknown property".
	 */
	template <auto Getter, auto Setter = nullptr>
	void property(const char* name);

	/// Bind a read-only Lua property: a data member or a getter. C++ can
	/// still change the field.
	template <auto Getter>
	void readOnlyProperty(const char* name);

	/**
	 * @brief Declare Base, already registered, as a base class of T.
	 *        Describe<T>::Bases does the same and registers Base as well.
	 *
	 * A T is then accepted wherever Base is expected (`Base&`, `const Base&`,
	 * `Base*`, a copy of `Base`), and the members bound on Base are reachable
	 * on T, also those bound later. Transitive; declare each direct base.
	 * Multiple inheritance is supported.
	 *
	 * @throws std::logic_error if Base is not registered.
	 */
	template <typename Base>
	void base();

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
	 * mt.indexer<&Modules::byId>();       // modules["press-1"]
	 * mt.indexer<&Modules::byAddress>();  // modules[0x12]
	 * @endcode
	 */
	template <auto Lookup>
	void indexer();

	/**
	 * @brief Assignments to keys that are not properties:
	 *        `obj[key] = value` calls `(obj.*Assign)(key, value)`.
	 *
	 * Key kinds as for indexer. A key no assigner takes still raises
	 * "attempt to set unknown property"; a value that does not convert raises
	 * like a method argument.
	 */
	template <auto Assign>
	void newIndexer();

	/**
	 * @brief `pairs(obj)`: iterates the keys `(obj.*KeyList)()` returns (a
	 *        container of keys), each with `obj[key]`; keys whose value is
	 *        nil by then are skipped. The keys are taken when the loop starts.
	 */
	template <auto KeyList>
	void keys();

	/// `#obj` returns `(obj.*Size)()`.
	template <auto Size>
	void length();

	/**
	 * @brief Add a method @p name returning a lock guard for T's mutex
	 *        (Lua::Synchronize<T>), for multi-step access from Lua:
	 *
	 * @code
	 * mt.lockGuard("locked");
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
	void lockGuard(const char* name);

	/// A value in the class's global table: `Name.field`.
	template <typename V>
	void staticField(const char* name, V value);

	/// A free or static member function in the class's global table:
	/// `Name.function(...)`. Several are overloads, as for method.
	template <auto... Fns>
	void staticFunction(const char* name);

private:
	friend class Binding;
	Metatable(State& state, const char* name);

	State&      m_state;
	std::string m_name; // in Lua
};

} // namespace Lua

#endif // LUAEMBED_DESCRIBE_HPP
