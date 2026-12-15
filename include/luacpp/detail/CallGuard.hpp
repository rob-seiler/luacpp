#ifndef LUACPP_DETAIL_CALLGUARD_HPP
#define LUACPP_DETAIL_CALLGUARD_HPP

// Internal header — C++ exceptions out of bound functions.
//
// Lua (compiled as C++) runs every C function inside a try whose catch(...)
// turns any foreign exception into status -1 (255 as lu_byte): no error
// message, no message handler, and inside a coroutine corrupted CallInfo
// flags. Every luacpp trampoline therefore runs the bound code through
// callCatching, which turns a std::exception into an ordinary Lua error
// carrying its what(). Lua's own errors are not std::exceptions and pass
// through unchanged.

#include <exception>
#include <string>

struct lua_State;

namespace Lua {
namespace detail {

/// Raises a Lua error "<where>C++ exception: <what>". Defined in src/UserDataRef.cpp.
[[noreturn]] void raiseCppException(lua_State* state, const char* what);

template <typename Body>
int callCatching(lua_State* state, Body&& body) {
	std::string what;
	try {
		return body();
	} catch (const std::exception& e) {
		// Copy and leave the handler before raising: the Lua error is itself
		// a C++ exception and must not be thrown from inside this catch.
		try {
			what = e.what();
		} catch (...) {
			what.clear();
		}
	}
	raiseCppException(state, what.c_str());
}

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_CALLGUARD_HPP
