#ifndef LUAEMBED_DETAIL_CALLGUARD_HPP
#define LUAEMBED_DETAIL_CALLGUARD_HPP

// Internal header — C++ exceptions out of bound functions.
//
// Lua (compiled as C++) runs every C function inside a try whose catch(...)
// turns any foreign exception into status -1 (255 as lu_byte): no error
// message, no message handler, and inside a coroutine corrupted CallInfo
// flags. Every luaembed trampoline therefore runs the bound code through
// callCatching, which turns a std::exception into an ordinary Lua error
// carrying its what(), and any other C++ exception into "C++ exception:
// unknown". Lua's own errors pass through unchanged, and so does a
// LuaException (a Lua error that went through C++, e.g. from a callback):
// raised again with its own message and status.

#include "../ErrorHandling.hpp"
#include "../ScriptError.hpp"

#include <exception>
#include <optional>
#include <string>

struct lua_State;

namespace Lua {
namespace detail {

/// Raises a Lua error "<where>C++ exception: <what>". Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseCppException(lua_State* state, const char* what);
/// Raises a Lua error "<where><what>" (a ScriptError). Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseScriptError(lua_State* state, const char* what);
/// Raises the Lua error a LuaException carries: its message as is (it has
/// its position already), a memory error for MemoryError. Budget and
/// interrupt keep their status through the limits. Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseLuaError(lua_State* state, const std::string& message, LuaError::Status status);

template <typename Body>
int callCatching(lua_State* state, Body&& body) {
	std::string what;
	bool forScript = false;
	std::optional<LuaError::Status> luaStatus;
	try {
		return body();
	} catch (void*) { // NOLINT(misc-throw-by-value-catch-by-reference,cert-err09-cpp,cert-err61-cpp)
		// A Lua error: ldo.c throws its lua_longjmp* (an object pointer, so it
		// converts to void*; the type itself is private to ldo.c). Lua's own
		// catch must see it untouched.
		throw;
	} catch (const LuaException& e) {
		try {
			what = e.error().message.raw(); // no traceback: the outer call takes its own
		} catch (...) {
			what.clear();
		}
		luaStatus = e.error().status;
	} catch (const ScriptError& e) {
		// Meant for the script author: the message as is, no prefix.
		forScript = true;
		try {
			what = e.what();
		} catch (...) {
			what.clear();
		}
	} catch (const std::exception& e) {
		// Copy and leave the handler before raising: the Lua error is itself
		// a C++ exception and must not be thrown from inside this catch.
		try {
			what = e.what();
		} catch (...) {
			what.clear();
		}
	} catch (...) {
		// Not a std::exception (throw 42): no message to carry.
		what = "unknown";
	}
	if (luaStatus) raiseLuaError(state, what, *luaStatus);
	if (forScript) raiseScriptError(state, what.c_str());
	raiseCppException(state, what.c_str());
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_CALLGUARD_HPP
