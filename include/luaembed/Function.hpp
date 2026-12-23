#ifndef LUAEMBED_FUNCTION_HPP
#define LUAEMBED_FUNCTION_HPP

#include "ErrorHandling.hpp"
#include "LuaRef.hpp"
#include "Stack.hpp"
#include "State.hpp"
#include "detail/TypeTraits.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {
namespace detail {

/**
 * One call of a Lua function from C++, for a std::function parameter (see
 * Stack<std::function<R(Args...)>>). Runs on the main thread of the
 * function's VM, protected and under the State's limits, with the traceback
 * if enabled. A failure is thrown as LuaException, not reported to the
 * logger or handler. The destructor restores the stack. Defined in
 * src/Function.cpp.
 */
class CallbackCall {
public:
	/// Pushes @p fn with room for @p numArgs arguments and @p numResults
	/// results. Throws std::logic_error if the VM is gone, LuaException
	/// (StackOverflow) if the stack cannot grow.
	CallbackCall(const LuaRef& fn, int numArgs, int numResults);
	~CallbackCall();
	CallbackCall(const CallbackCall&) = delete;
	CallbackCall& operator=(const CallbackCall&) = delete;

	[[nodiscard]] lua_State* state() const noexcept;

	/// Calls the function with the arguments pushed above it; the results
	/// are on top afterwards. Throws LuaException.
	void call();

	/// Throws LuaException (ResultTypeMismatch) for result @p position of
	/// @p count, with the reason @p describer gives.
	[[noreturn]] void throwResultMismatch(int position, int count, Basics::NativeFunction describer);

private:
	lua_State* m_main;
	State m_view; // borrowed: callFunction, limits, traceback
	int m_top;
	int m_numArgs;
	int m_numResults;
};

// Raises "function expected" for the value at @p index (src/Function.cpp).
[[noreturn]] void raiseNotAFunction(lua_State* state, int index);

template <typename T>
int describeCallbackResult(lua_State* state) {
	(void)Stack<T>::get(state, -1); // raises the message wanted
	return 0;
}

/// The callable a std::function parameter holds: a reference to the Lua
/// function, called through CallbackCall.
template <typename R, typename... Args>
class LuaFunction {
public:
	static_assert(!is_borrowed_string_v<R>,
	              "luaembed: a callback cannot return std::string_view / const char*: the "
	              "result is popped before the caller reads it. Use std::string.");

	explicit LuaFunction(LuaRef fn) : m_fn(std::move(fn)) {}

	R operator()(Args... args) const {
		constexpr int numResults = resultCount<R>();
		CallbackCall call(m_fn, static_cast<int>(sizeof...(Args)), numResults);
		lua_State* state = call.state();
		(Stack<std::decay_t<Args>>::push(state, args), ...); // a throwing push: ~CallbackCall cleans up
		call.call();
		if constexpr (std::is_void_v<R>) {
			return;
		} else if constexpr (is_tuple_like_v<R>) {
			return readTuple(call, std::make_index_sequence<static_cast<std::size_t>(numResults)>{});
		} else {
			std::optional<R> value = Stack<R>::tryGet(state, -1);
			if (!value) call.throwResultMismatch(1, 1, &describeCallbackResult<R>);
			return std::move(*value);
		}
	}

	[[nodiscard]] const LuaRef& function() const noexcept { return m_fn; }

private:
	template <std::size_t... I>
	static R readTuple(CallbackCall& call, std::index_sequence<I...>) {
		constexpr int count = static_cast<int>(sizeof...(I));
		lua_State* state = call.state();
		// Element I sits at stack index -(count - I).
		std::tuple<std::optional<std::tuple_element_t<I, R>>...> parts{
			Stack<std::tuple_element_t<I, R>>::tryGet(state, static_cast<int>(I) - count)...};
		const bool ok[] = {std::get<I>(parts).has_value()...};
		constexpr Basics::NativeFunction describers[] = {&describeCallbackResult<std::tuple_element_t<I, R>>...};
		for (int i = 0; i < count; ++i) {
			if (!ok[i]) call.throwResultMismatch(i + 1, count, describers[i]);
		}
		return R(std::move(*std::get<I>(parts))...);
	}

	LuaRef m_fn;
};

} // namespace detail

/**
 * @brief A Lua function as a std::function parameter of a bound function,
 *        a callback (docs/embedding-functions.md):
 *
 *     void every(int ms, std::function<void()> tick);
 *     double integrate(std::function<double(double)> f, double a, double b);
 *
 * The argument must be a function (std::optional<std::function<...>> also
 * takes nil). The std::function keeps the Lua function alive until it is
 * destroyed. Calling it:
 *
 * - runs the Lua function on the main thread of its VM, protected, under
 *   the State's limits (budget, interrupt, memory) and with the traceback if
 *   enabled; it can be called during the bound call or stored and called
 *   later, but cannot yield;
 * - pushes the arguments with Stack<Args>, reads the result as
 *   executeFunctionReturning does (void ignores results, std::optional and
 *   std::tuple work);
 * - throws LuaException for a Lua error, a stopped call or a result of the
 *   wrong type (ResultTypeMismatch); it is not reported to the logger or
 *   handler. Left uncaught in a bound function, it becomes the same Lua
 *   error again;
 * - throws std::logic_error once the State is gone.
 */
template <typename R, typename... Args>
struct Stack<std::function<R(Args...)>> {
	using Function = std::function<R(Args...)>;

	static Function get(lua_State* state, int index) {
		if (Basics::getType(state, index) != Type::Function) detail::raiseNotAFunction(state, index);
		return Function(detail::LuaFunction<R, Args...>(LuaRef::fromStack(state, index)));
	}
	static std::optional<Function> tryGet(lua_State* state, int index) {
		if (Basics::getType(state, index) != Type::Function) return std::nullopt;
		return Function(detail::LuaFunction<R, Args...>(LuaRef::fromStack(state, index)));
	}
	template <typename U = Function>
	static void push(lua_State*, const U&) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: a std::function cannot be pushed to Lua; register a C++ "
		              "function with registerMethod or Bind instead");
	}
};

} // namespace Lua

#endif // LUAEMBED_FUNCTION_HPP
