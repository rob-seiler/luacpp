#ifndef LUACPP_FILE_HPP
#define LUACPP_FILE_HPP

// Lua::File, the semantic tag for file-source overloads of the script-loading
// methods (State::loadAndExecuteScript(File), State::loadScript(key, File),
// Registry::loadScriptFromFile). This header is its single definition point.
//
// By default an alias of std::filesystem::path, so path values pass through
// without an extra construction step.
//
// Customization point for toolchains whose standard library has no working
// std::filesystem (luacpp requires a complete C++17 standard library; such
// toolchains are the consumer's business): define both
//   LUACPP_FILE_HEADER  the header to include, e.g. <ghc/filesystem.hpp>
//   LUACPP_FILE_TYPE    the path type, e.g. ghc::filesystem::path
// for the luacpp target and everything using it (a PUBLIC compile definition).
// The type must provide:
//   - construction from const char*       Lua::File("scripts/main.lua")
//   - operator/ with a const char*        Lua::File(dir) / "main.lua"
//   - string() and u8string()             the narrow and the UTF-8 path
//   - std::ifstream construction from it  (directly or by conversion)

#if defined(LUACPP_FILE_HEADER) != defined(LUACPP_FILE_TYPE)
#error "Define both LUACPP_FILE_HEADER and LUACPP_FILE_TYPE, or neither"
#endif

#ifdef LUACPP_FILE_HEADER
#include LUACPP_FILE_HEADER
#else
#include <filesystem>
#endif

namespace Lua {

#ifdef LUACPP_FILE_TYPE
using File = LUACPP_FILE_TYPE;
#else
using File = std::filesystem::path;
#endif

} // namespace Lua

#endif // LUACPP_FILE_HPP
