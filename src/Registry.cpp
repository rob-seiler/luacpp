#include <Registry.hpp>
#include <lua/lua.hpp>

#include "Limits.hpp" // detail::chunkMode

#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <type_traits>

namespace Lua {

namespace {
// Registry key of the scripts table: only its address matters.
char kScriptsKey = 0;

void pushScripts(lua_State* L) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kScriptsKey) == LUA_TTABLE) return;
	lua_pop(L, 1);
	lua_newtable(L);
	lua_pushvalue(L, -1);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &kScriptsKey);
}

// std::filesystem::path::u8string() returns std::string in C++17 but
// std::u8string in C++20+. char and char8_t are byte-compatible by design,
// so we reinterpret in the C++20 branch rather than maintain two impls.
// if constexpr keeps both branches in a single function across standards.
//
// This indirection becomes load-bearing once the library migrates its
// minimum standard to C++20 (planned alongside the module-wrapper work)
// — until then it is a forward-compatibility insurance policy and is
// equivalent to a plain copy on every C++17 toolchain we target.
std::string pathToUtf8(const File& p) {
	auto u8 = p.u8string();
	if constexpr (std::is_same_v<decltype(u8), std::string>) {
		return u8;
	} else {
		// C++20+: std::u8string. Byte-equivalent to std::string under
		// the UTF-8 contract path::u8string() guarantees.
		return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
	}
}
} // namespace

// Status / LUA_* pinning lives in ErrorHandling.cpp now (the canonical home
// of LuaError::Status). No duplicate static_asserts here.

Registry::Registry(lua_State* L) : Table(L, LUA_REGISTRYINDEX) {
	m_integerKeysReserved = true;
}

LuaError::Status Registry::loadScript(Generic key, const char* src, const char* chunkName) {
	switch (key.getType()) {
		case Type::Boolean: return loadScript(key.get<bool>(), src, chunkName);
		case Type::Number:
			if (key.isInteger()) {
				return loadScript(key.get<int64_t>(), src, chunkName);
			}
			return loadScript(key.get<double>(), src, chunkName);
		case Type::String: return loadScript(key.get<std::string>().c_str(), src, chunkName);
		default: return LuaError::Status::InvalidKey;
	}
}

LuaError::Status Registry::loadScriptFromFile(Generic key, const File& path) {
	switch (key.getType()) {
		case Type::Boolean: return loadScriptFromFile(key.get<bool>(), path);
		case Type::Number:
			if (key.isInteger()) {
				return loadScriptFromFile(key.get<int64_t>(), path);
			}
			return loadScriptFromFile(key.get<double>(), path);
		case Type::String: return loadScriptFromFile(key.get<std::string>().c_str(), path);
		default: return LuaError::Status::InvalidKey;
	}
}

LuaError::Status Registry::getScript(Generic key) {
	switch (key.getType()) {
		case Type::Boolean: return getScript(key.get<bool>());
		case Type::Number:
			if (key.isInteger()) {
				return getScript(key.get<int64_t>());
			}
			return getScript(key.get<double>());
		case Type::String: return getScript(key.get<std::string>().c_str());
		default: return LuaError::Status::InvalidKey;
	}
}

bool Registry::copyContent(Registry& other) {
	// Two wrappers on one VM share the registry: nothing to copy (and
	// writing into the table lua_next walks would be pointless).
	if (lua_topointer(m_state, LUA_REGISTRYINDEX) == lua_topointer(other.m_state, LUA_REGISTRYINDEX)) {
		return true;
	}
	lua_pushnil(other.m_state);
	while (lua_next(other.m_state, LUA_REGISTRYINDEX) != 0) {
		if (isUserDefinedEntry(other)) {
			copyEntry(other.m_state, m_state);
		}
		lua_pop(other.m_state, 1);
	}
	return true;
}

LuaError::Status Registry::loadString(lua_State* state, const char* src, const char* chunkName,
                                      const char* mode) {
	// luaL_loadstring plus a chunk name and the VM's StatePolicy load mode.
	return static_cast<LuaError::Status>(luaL_loadbufferx(
		state, src, std::strlen(src), chunkName != nullptr ? chunkName : src,
		detail::chunkMode(state, mode)));
}

LuaError::Status Registry::loadFile(lua_State* state, const File& path) {
	// We bypass luaL_loadfile and read the file ourselves so non-ASCII paths
	// work on Windows:
	//   - luaL_loadfile uses fopen, which on Windows accepts only the active
	//     code page — std::filesystem::path::string() likewise narrows to the
	//     ACP, so any path containing characters outside the ACP fails to open
	//     even if the file exists.
	//   - std::ifstream taking a std::filesystem::path (C++17) is required to
	//     route through the platform's native API. The MSVC STL implements
	//     this via _wfopen, which accepts any UTF-16 path the OS can name.
	// We then hand the loaded bytes to luaL_loadbufferx with the path's UTF-8
	// form as the chunk name (prefixed with '@', the Lua convention that marks
	// the source as a file path), so tracebacks reference the path correctly
	// regardless of the system's narrow encoding.
	std::ifstream stream(path, std::ios::binary);
	const std::string u8path = pathToUtf8(path);
	const std::string chunkname = "@" + u8path;

	if (!stream) {
		// Match Lua's own ERRFILE message shape: "cannot open <path>: <reason>".
		// errno is set by the underlying fopen/_wfopen on every STL we target;
		// if it happens to be stale, the path piece — the part our tests pin —
		// is still correct. std::error_code sidesteps the strerror deprecation
		// warning MSVC emits at /W4.
		const std::error_code ec(errno, std::generic_category());
		const std::string reason = ec.message();
		lua_pushfstring(state, "cannot open %s: %s", u8path.c_str(), reason.c_str());
		return LuaError::Status::FileError;
	}

	// A directory opens on POSIX and then fails to read (or, with some
	// standard libraries, reads as empty): report it like luaL_loadfile
	// ("cannot read") instead of loading an empty chunk. An injected File
	// type (File.hpp) has no std::filesystem query: only the stream state.
	std::error_code readError;
#ifndef LUAEMBED_FILE_TYPE
	std::error_code statusError;
	if (std::filesystem::is_directory(path, statusError)) {
		readError = std::make_error_code(std::errc::is_a_directory);
	}
#endif
	std::string contents;
	if (!readError) {
		errno = 0;
		char chunk[4096];
		while (stream.read(chunk, sizeof chunk) || stream.gcount() > 0) {
			contents.append(chunk, static_cast<std::size_t>(stream.gcount()));
		}
		if (stream.bad()) {
			readError = std::error_code(errno != 0 ? errno : EIO, std::generic_category());
		}
	}
	if (readError) {
		const std::string reason = readError.message();
		lua_pushfstring(state, "cannot read %s: %s", u8path.c_str(), reason.c_str());
		return LuaError::Status::FileError;
	}

	// What luaL_loadfile skips before the chunk (lauxlib.c, skipcomment):
	// a UTF-8 BOM (Notepad writes one by default; the tokenizer would choke
	// on 0xEF), then a first line starting with '#' (a Unix "#!" line). The
	// comment's newline stays so line numbers keep matching the file, except
	// before a binary chunk, which must start with its signature.
	static constexpr char utf8Bom[3] = {'\xEF', '\xBB', '\xBF'};
	if (contents.size() >= 3 && std::memcmp(contents.data(), utf8Bom, 3) == 0) {
		contents.erase(0, 3);
	}
	if (!contents.empty() && contents.front() == '#') {
		std::size_t end = contents.find('\n');
		if (end == std::string::npos) {
			contents = "\n";
		} else {
			if (end + 1 < contents.size() && contents[end + 1] == LUA_SIGNATURE[0]) ++end;
			contents.erase(0, end);
		}
	}

	return static_cast<LuaError::Status>(
		luaL_loadbufferx(state, contents.data(), contents.size(), chunkname.c_str(),
		                 detail::chunkMode(state)));
}

bool Registry::storeScript(lua_State* L) {
	if (lua_isnil(L, -1) ||
	    (lua_type(L, -1) == LUA_TNUMBER && !lua_isinteger(L, -1) && std::isnan(lua_tonumber(L, -1)))) {
		lua_pop(L, 2);
		return false;
	}
	pushScripts(L);     // [chunk, key, scripts]
	lua_insert(L, -3);  // [scripts, chunk, key]
	lua_insert(L, -2);  // [scripts, key, chunk]
	lua_rawset(L, -3);
	lua_pop(L, 1);
	return true;
}

Type Registry::fetchScript(lua_State* L) {
	pushScripts(L);     // [key, scripts]
	lua_insert(L, -2);  // [scripts, key]
	const auto type = static_cast<Type>(lua_rawget(L, -2));
	lua_remove(L, -2);  // [value]
	return type;
}

bool Registry::isUserDefinedEntry(const Registry& registry) {
	int type = lua_type(registry.m_state, -2);
	switch (type) {
		case LUA_TSTRING:
			if (lua_tostring(registry.m_state, -2)[0] == '_') {
				return false;
			}
			break;
		case LUA_TNUMBER:
			// Integer keys are Lua's (luaL_ref slots and its free list,
			// LUA_RIDX_*): copying them would corrupt the other VM's references.
			if (lua_isinteger(registry.m_state, -2)) return false;
			break;
		default:
			return false;
	}

	type = lua_type(registry.m_state, -1);
	return type == LUA_TSTRING || type == LUA_TNUMBER || type == LUA_TBOOLEAN;
}

void Registry::copyEntry(lua_State* src, lua_State* dst) {
	//stack now contains: -1 => value; -2 => key

	// Copies a string or number keeping embedded zeros and the subtype.
	auto copyValue = [src, dst](int index) {
		if (lua_type(src, index) == LUA_TSTRING) {
			size_t len = 0;
			const char* s = lua_tolstring(src, index, &len);
			lua_pushlstring(dst, s, len);
		} else if (lua_isinteger(src, index)) {
			lua_pushinteger(dst, lua_tointeger(src, index));
		} else {
			lua_pushnumber(dst, lua_tonumber(src, index));
		}
	};

	if (lua_type(src, -2) != LUA_TSTRING && lua_type(src, -2) != LUA_TNUMBER) return;
	copyValue(-2);

	switch (lua_type(src, -1)) {
		case LUA_TSTRING:
		case LUA_TNUMBER:
			copyValue(-1);
			break;
		case LUA_TBOOLEAN:
			lua_pushboolean(dst, lua_toboolean(src, -1));
			break;
		default:
			lua_pop(dst, 1);
			return;
	}
	lua_rawset(dst, LUA_REGISTRYINDEX);
}

} // namespace Lua
