#ifndef LUAEMBED_VALIDITY_HPP
#define LUAEMBED_VALIDITY_HPP

#include <type_traits>
#include <utility>

namespace Lua {

/**
 * @brief Opt-in check that a bound object may still be used from Lua.
 *
 * Specialize it for a proxy class that can become invalid while scripts
 * still hold it (a program that was unloaded, a module that was removed).
 * `check` runs before every member access from Lua: methods, properties,
 * indexers, `#` and `pairs`. It throws to refuse the access; a
 * Lua::ScriptError carries the host's message to the script with the
 * script's position:
 *
 *     template <> struct Lua::Validity<ProgramProxy> {
 *         static void check(const ProgramProxy& p) {
 *             if (!p.isLoaded()) throw Lua::ScriptError("program '" + p.name() + "' is no longer loaded");
 *         }
 *     };
 *
 * Classes without a specialization pay nothing. The check belongs to the
 * class whose member is called: a method bound on a base checks
 * Validity<Base>. Operators (`__add`, `__eq`, `__tostring`, ...) and the
 * finalizer do not check.
 */
template <typename T>
struct Validity {};

namespace detail {

template <typename T, typename = void>
struct has_validity : std::false_type {};

template <typename T>
struct has_validity<T, std::void_t<decltype(Validity<T>::check(std::declval<const T&>()))>>
	: std::true_type {};

/// Runs Validity<T>::check when T has one; nothing otherwise.
template <typename T>
void checkValid(const T& object) {
	using Plain = std::remove_cv_t<T>;
	if constexpr (has_validity<Plain>::value) {
		Validity<Plain>::check(object);
	} else {
		(void)object;
	}
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_VALIDITY_HPP
