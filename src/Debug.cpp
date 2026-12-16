#include <Debug.hpp>
#include <lua/lua.hpp>

#include "LuaCompat.hpp" // LUACPP_LUA_VERSION_NUM matches lua.h

#include <cstddef>

namespace Lua {

namespace {
// DebugInfo is a reinterpret_cast view of lua_Debug (src/Limits.cpp,
// masterHook): every public field must sit where lua.h puts it.
#define LUACPP_SAME_FIELD(field)                                                \
	static_assert(offsetof(DebugInfo, field) == offsetof(lua_Debug, field) &&   \
	              sizeof(DebugInfo::field) == sizeof(lua_Debug::field),         \
	              "DebugInfo::" #field " does not match lua_Debug")
LUACPP_SAME_FIELD(event);
LUACPP_SAME_FIELD(name);
LUACPP_SAME_FIELD(namewhat);
LUACPP_SAME_FIELD(what);
LUACPP_SAME_FIELD(source);
LUACPP_SAME_FIELD(srclen);
LUACPP_SAME_FIELD(currentline);
LUACPP_SAME_FIELD(linedefined);
LUACPP_SAME_FIELD(lastlinedefined);
LUACPP_SAME_FIELD(nups);
LUACPP_SAME_FIELD(nparams);
LUACPP_SAME_FIELD(isvararg);
#if LUA_VERSION_NUM >= 505
LUACPP_SAME_FIELD(extraargs);
#endif
LUACPP_SAME_FIELD(istailcall);
LUACPP_SAME_FIELD(ftransfer);
LUACPP_SAME_FIELD(ntransfer);
LUACPP_SAME_FIELD(short_src);
#undef LUACPP_SAME_FIELD
static_assert(srcSize == LUA_IDSIZE, "srcSize does not match LUA_IDSIZE");
static_assert(sizeof(DebugInfo) <= sizeof(lua_Debug), "DebugInfo is larger than lua_Debug");
} // namespace

std::vector<Generic> Debug::readStack(lua_State* state) {
    std::vector<Generic> stack;
    const int stackSize = lua_gettop(state);
    for (int i = 1; i <= stackSize; ++i) {
        stack.push_back(Generic::fromStack(i, state));
    }
    return stack;
}

} // namespace Lua
