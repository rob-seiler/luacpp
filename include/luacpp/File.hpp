#ifndef LUACPP_FILE_HPP
#define LUACPP_FILE_HPP

// Lua::File, the semantic tag for file-source overloads of the script-loading
// methods (State::loadAndExecuteScript(File), State::loadScript(key, File),
// Registry::loadScriptFromFile).
//
// Normally an alias of std::filesystem::path, so path values pass through
// without an extra construction step. Toolchains whose standard library ships
// <filesystem> without an implementation (QNX 7.1, GCC 8) build with
// LUACPP_NO_FILESYSTEM, set by CMake when std::filesystem does not link; File
// is then a plain narrow-string path with the same spelling at the call site:
// Lua::File("script.lua"), File(dir) / "name.lua", path.string().

#ifdef LUACPP_NO_FILESYSTEM
#include <string>
#include <utility>
#else
#include <filesystem>
#endif

namespace Lua {

#ifdef LUACPP_NO_FILESYSTEM

class File {
public:
	File() = default;
	// Explicit: a std::string argument to loadAndExecuteScript is source code,
	// never silently a file name.
	explicit File(std::string path) : m_path(std::move(path)) {}
	explicit File(const char* path) : m_path(path) {}

	const std::string& string() const noexcept { return m_path; }
	const char* c_str() const noexcept { return m_path.c_str(); }

	/// Appends @p name with a '/' separator (accepted on every target).
	File& operator/=(const std::string& name) {
		if (!m_path.empty() && m_path.back() != '/') m_path += '/';
		m_path += name;
		return *this;
	}
	friend File operator/(File lhs, const std::string& name) { return lhs /= name; }

private:
	std::string m_path;
};

#else

using File = std::filesystem::path;

#endif

} // namespace Lua

#endif // LUACPP_FILE_HPP
