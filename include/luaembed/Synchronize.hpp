#ifndef LUAEMBED_SYNCHRONIZE_HPP
#define LUAEMBED_SYNCHRONIZE_HPP

#include <mutex>
#include <type_traits>
#include <utility>

namespace Lua {

/**
 * @brief Opt-in locking for a bound class.
 *
 * Specialize with a static `mutex(T&)` returning a lockable (lock()/unlock())
 * that guards the object. Every bound method, property (field or computed),
 * operator and toString of T then runs with that mutex locked, and
 * `binding.lockGuard<T>("locked")` gives Lua a guard for multi-step access:
 *
 * @code
 * struct Enemy { std::recursive_mutex m; int hp; ... };
 * template <> struct Lua::Synchronize<Enemy> {
 *     static std::recursive_mutex& mutex(Enemy& e) { return e.m; }
 * };
 * @endcode
 *
 * The mutex must be **recursive**: a method that calls back into Lua, or Lua
 * code holding a guard while calling methods, locks it again on the same
 * thread. The specialization must be visible wherever T's members are bound.
 * Members are locked by the class they are bound on: a method bound on Base
 * uses Synchronize<Base>.
 */
template <typename T>
struct Synchronize {};

namespace detail {

template <typename T, typename = void>
struct is_synchronized : std::false_type {};

template <typename T>
struct is_synchronized<T, std::void_t<decltype(Synchronize<T>::mutex(std::declval<T&>()))>>
	: std::true_type {};

template <typename T>
inline constexpr bool is_synchronized_v = is_synchronized<std::remove_cv_t<T>>::value;

/// What lockObject returns for a class without Synchronize<T>: locks nothing.
template <typename T>
class SyncLock {
public:
	explicit SyncLock(T&) noexcept {}
};

template <typename T>
using sync_mutex_t = std::remove_reference_t<decltype(
	Synchronize<std::remove_cv_t<T>>::mutex(std::declval<std::remove_cv_t<T>&>()))>;

template <typename T>
auto lockObject(T& object) {
	if constexpr (is_synchronized_v<T>) {
		using Plain = std::remove_cv_t<T>;
		return std::unique_lock<sync_mutex_t<T>>(
			Synchronize<Plain>::mutex(const_cast<Plain&>(object)));
	} else {
		return SyncLock<T>(object);
	}
}

/// Locks two operands (binary operators). std::scoped_lock avoids lock-order
/// deadlocks; the same object twice is fine with a recursive mutex.
template <typename A, typename B>
auto lockObjects(A& a, B& b) {
	if constexpr (is_synchronized_v<A> && is_synchronized_v<B>) {
		using PA = std::remove_cv_t<A>;
		using PB = std::remove_cv_t<B>;
		return std::scoped_lock(Synchronize<PA>::mutex(const_cast<PA&>(a)),
		                        Synchronize<PB>::mutex(const_cast<PB&>(b)));
	} else if constexpr (is_synchronized_v<A>) {
		return lockObject(a);
	} else {
		return lockObject(b);
	}
}

/// Type-erased lock/unlock of a Synchronize<T> object (lock guards).
using LockFn = void (*)(void*);

template <typename T>
void lockErased(void* object) {
	Synchronize<T>::mutex(*static_cast<T*>(object)).lock();
}

template <typename T>
void unlockErased(void* object) {
	Synchronize<T>::mutex(*static_cast<T*>(object)).unlock();
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_SYNCHRONIZE_HPP
