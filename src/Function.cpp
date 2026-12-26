#include <Function.hpp>
#include <detail/UserDataRef.hpp>
#include <lua/lua.hpp>

#include <cstdlib>
#include <string>

namespace Lua {
namespace detail {

CallbackCall::CallbackCall(const LuaRef& fn, int numArgs, int numResults)
	: m_main(fn.mainThread()), // throws before the view touches a VM that is gone
	  m_view(m_main),
	  m_top(lua_gettop(m_main)),
	  m_numArgs(numArgs),
	  m_numResults(numResults) {
	if (!m_view.hasCallStackRoom(static_cast<std::size_t>(numArgs), numResults)) {
		throw LuaException(LuaError{LuaError::Category::Runtime, LuaError::Status::StackOverflow,
		                            "callback: stack overflow (" + std::to_string(numArgs) +
		                                " arguments, " + std::to_string(numResults) + " results)"});
	}
	fn.push(m_main);
}

CallbackCall::~CallbackCall() {
	lua_settop(m_main, m_top);
}

lua_State* CallbackCall::state() const noexcept {
	return m_main;
}

void CallbackCall::call() {
	const int status = m_view.callFunction(m_numArgs, m_numResults);
	if (status != LUA_OK) {
		// One error object on top, also for a stopped call.
		throw LuaException(m_view.popErrorFromStack(LuaError::Category::Runtime,
		                                             static_cast<LuaError::Status>(status)));
	}
}

void CallbackCall::throwResultMismatch(int position, int count, Basics::NativeFunction describer) {
	const std::string reason = m_view.readFailureReason(position - count - 1, describer);
	throw LuaException(LuaError{LuaError::Category::Runtime, LuaError::Status::ResultTypeMismatch,
	                            "callback: result " + std::to_string(position) + ": " + reason});
}

void raiseNotAFunction(lua_State* L, int index) {
	if (index > 0) raiseArgumentType(L, index, "function");
	luaL_error(L, "function expected, got %s", luaL_typename(L, index));
	std::abort(); // not reached: both raise
}

} // namespace detail
} // namespace Lua
