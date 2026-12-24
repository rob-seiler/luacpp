#ifndef LUAEMBED_DEBUG_HPP
#define LUAEMBED_DEBUG_HPP

#include "Generic.hpp"
#include "detail/Config.hpp" // LUAEMBED_LUA_VERSION_NUM

#include <cstddef>
#include <vector>

struct lua_State;

namespace Lua {

constexpr static const int srcSize = 60; // LUA_IDSIZE

// Layout-compatible view of Lua's `lua_Debug` — field types must match
// Lua's exactly (unsigned char, unsigned short) because we reinterpret_cast
// a lua_Debug& into a DebugInfo& inside the debug-hook trampoline. Do NOT
// switch to uint8_t/uint16_t even where they're identical on this platform.
// The layout differs between Lua 5.4 and 5.5; src/Debug.cpp checks every
// field against lua.h.
//
// A debug hook gets every field filled (lua_getinfo "nSltur"); the pointers
// are valid during the hook only. name is null where Lua knows none;
// ftransfer / ntransfer are the arguments or results of a call / return event.
struct DebugInfo {
	int event;
	const char* name;
	const char* namewhat;
	const char* what;
	const char* source;
	size_t srclen;
	int currentline;
	int linedefined;
	int lastlinedefined;
	unsigned char nups;
	unsigned char nparams;
	char isvararg;
#if LUAEMBED_LUA_VERSION_NUM >= 505
	unsigned char extraargs; // Lua 5.5
	char istailcall;
	int ftransfer;
	int ntransfer;
#else
	char istailcall;
	unsigned short ftransfer;
	unsigned short ntransfer;
#endif
	char short_src[srcSize];
	// Ignore the private part
};

/*
** Event codes
*/
enum class EventCodes : int {
	Call = 0,
	Return = 1,
	Line = 2,
	Count = 3,
	TailCall = 4
};

// Event masks — external linkage so the module surface can re-export them.
inline constexpr int MaskCall   = 1 << static_cast<int>(EventCodes::Call);
inline constexpr int MaskReturn = 1 << static_cast<int>(EventCodes::Return);
inline constexpr int MaskLine   = 1 << static_cast<int>(EventCodes::Line);
inline constexpr int MaskCount  = 1 << static_cast<int>(EventCodes::Count);

class Debug {
public:
	static std::vector<Generic> readStack(lua_State* state);
};

} // namespace Lua

#endif // LUAEMBED_DEBUG_HPP