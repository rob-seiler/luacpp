#ifndef LUAEMBED_SCRIPTERROR_HPP
#define LUAEMBED_SCRIPTERROR_HPP

#include <stdexcept>

namespace Lua {

/**
 * @brief An error meant for the script author, thrown from a registered or
 *        bound function.
 *
 * Becomes a Lua error with the calling script's position and the message as
 * is ("motion:2: velocity must be positive"), like luaL_error. Any other
 * std::exception is raised as "C++ exception: <what>".
 *
 *     throw Lua::ScriptError("moveTo: velocity must be positive, got " + std::to_string(v));
 */
class ScriptError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

} // namespace Lua

#endif // LUAEMBED_SCRIPTERROR_HPP
