#include "Limits.hpp"

#include <State.hpp>
#include <detail/CallGuard.hpp> // raiseCppException
#include <lua/lua.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <numeric>
#include <string>

namespace Lua {
namespace detail {

namespace {

// Limit granularity: the count hook fires every kLimitStep instructions, so a
// budget is enforced, and an interrupt seen, within one step.
constexpr std::uint64_t kLimitStep = 1000;

int hookEventMask(int event) {
	return event == LUA_HOOKTAILCALL ? LUA_MASKCALL : (1 << event);
}

// Pushes the "t" variant of a loader: calls the original (upvalue 1) with
// argument N (upvalue 2) forced to "t". Arguments after N keep their
// none-vs-nil distinction (load's env).
int textOnlyLoader(lua_State* L) {
	const int modeArg = static_cast<int>(lua_tointeger(L, lua_upvalueindex(2)));
	if (lua_gettop(L) < modeArg) lua_settop(L, modeArg);
	lua_pushliteral(L, "t");
	lua_replace(L, modeArg);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

int dofileCont(lua_State* L, int, lua_KContext) {
	return lua_gettop(L) - 1;
}

// dofile, text chunks only (mirrors luaB_dofile).
int textOnlyDofile(lua_State* L) {
	const char* fname = luaL_optstring(L, 1, nullptr);
	lua_settop(L, 1);
	if (luaL_loadfilex(L, fname, "t") != LUA_OK) return lua_error(L);
	lua_callk(L, 0, LUA_MULTRET, 0, dofileCont);
	return dofileCont(L, 0, 0);
}

void wrapLoader(lua_State* L, const char* name, int modeArg) {
	if (Basics::pushGlobal(L, name) != Type::Function) {
		lua_pop(L, 1);
		return;
	}
	lua_pushinteger(L, modeArg);
	lua_pushcclosure(L, textOnlyLoader, 2);
	Basics::setGlobal(L, name);
}

// After an abort, hook every instruction: a script pcall catching the error
// would otherwise get up to a whole step, and with a loop around the pcall
// the next check would land inside the pcall again (and again). ProtectedCall
// restores the regular hook when the outermost call ends.
void abortEveryInstruction(StateContext* ctx, lua_State* L) {
	if (lua_gethookcount(L) == 1 && lua_gethookcount(ctx->state) == 1) return;
	ctx->hookDirty.store(true);
	lua_sethook(L, &masterHook, lua_gethookmask(L) | LUA_MASKCOUNT, 1);
	if (L != ctx->state) {
		lua_sethook(ctx->state, &masterHook, lua_gethookmask(ctx->state) | LUA_MASKCOUNT, 1);
	}
}

// Runs the user's debug hook; false (with @p what) if it threw. A C++
// exception must not cross Lua: its catch (...) would make it status -1 and
// leak the error object. Lua's own errors (a lua_longjmp*, caught as void*)
// pass through untouched.
bool callDebugHook(const DebugHook& hook, State& state, const lua_Debug* ar, std::string& what) {
	try {
		hook(state, reinterpret_cast<const DebugInfo&>(*ar));
		return true;
	} catch (void*) { // NOLINT(misc-throw-by-value-catch-by-reference,cert-err09-cpp,cert-err61-cpp): Lua's lua_longjmp*
		throw;
	} catch (const std::exception& e) {
		try {
			what = e.what();
		} catch (...) {
			what.clear();
		}
	} catch (...) {
		what = "unknown exception";
	}
	return false;
}

} // namespace

void masterHook(lua_State* L, lua_Debug* ar) {
	StateContext* ctx = StateRegistry::find(L);
	if (ctx == nullptr) return;

	// Raise only inside a luaembed protected call: an error from Lua code the
	// host runs unprotected (e.g. a metamethod) would go to the panic handler.
	const bool protectedCall = ctx->protectedDepth > 0;
	bool callUser = false;
	if (protectedCall && ctx->interruptRequested.load(std::memory_order_relaxed)) {
		ctx->abortReason = AbortInterrupted;
		abortEveryInstruction(ctx, L);
		luaL_error(L, "script interrupted");
	}

	if (ar->event == LUA_HOOKCOUNT) {
		// The thread's own count: an abort may have switched it to 1, and
		// coroutines keep the count they were created with.
		const int step = std::max(lua_gethookcount(L), 1);
		// A coroutine an earlier abort switched to every instruction and that
		// was not the outermost call's thread (ProtectedCall restores that
		// one and the main thread): back to the regular hook.
		if (step == 1 && L != ctx->state && ctx->abortReason == AbortNone &&
		    lua_gethookcount(ctx->state) != 1) {
			applyHook(ctx, L);
		}
		if (ctx->instructionBudget != 0 && protectedCall) {
			if (ctx->budgetLeft <= static_cast<std::uint64_t>(step)) {
				ctx->budgetLeft = 0; // stays exhausted
				ctx->abortReason = AbortBudget;
				abortEveryInstruction(ctx, L);
				luaL_error(L, "instruction budget exceeded");
			}
			ctx->budgetLeft -= static_cast<std::uint64_t>(step);
		}
		if (ctx->debugHook && (ctx->debugMask & LUA_MASKCOUNT) && ctx->debugCount > 0) {
			ctx->debugCountLeft -= step;
			if (ctx->debugCountLeft <= 0) {
				ctx->debugCountLeft += ctx->debugCount;
				if (ctx->debugCountLeft <= 0) ctx->debugCountLeft = ctx->debugCount;
				callUser = true;
			}
		}
	} else {
		callUser = ctx->debugHook && (ctx->debugMask & hookEventMask(ar->event));
	}
	if (callUser) {
		std::string what;
		// Lua sets only the event, and the line for a line event: without
		// this, name, source, ... would be uninitialized pointers.
		lua_getinfo(L, "nSltur", ar);
		{
			State state(ctx, L); // borrowed view (friend access)
			if (callDebugHook(ctx->debugHook, state, ar, what)) return;
		}
		// A thrown exception becomes a Lua error, raised outside the catch
		// (it is itself a C++ exception), or is dropped outside a protected
		// call, where raising would end in the panic handler.
		if (protectedCall) raiseCppException(L, what.c_str());
	}
}

void applyHook(StateContext* ctx, lua_State* thread) noexcept {
	int mask = 0;
	int count = 0;
	if (ctx->debugHook) {
		mask = ctx->debugMask & ~LUA_MASKCOUNT;
		if ((ctx->debugMask & LUA_MASKCOUNT) && ctx->debugCount > 0) count = ctx->debugCount;
	}
	// The budget needs a count hook to count, interrupt() one to be seen.
	std::uint64_t limitStep = 0;
	if (ctx->instructionBudget != 0) limitStep = std::min(ctx->instructionBudget, kLimitStep);
	else if (ctx->interruptible)     limitStep = kLimitStep;
	if (limitStep != 0) {
		const int step = static_cast<int>(limitStep);
		count = count != 0 ? std::gcd(count, step) : step;
	}
	if (count != 0) mask |= LUA_MASKCOUNT;

	auto install = [&](lua_State* L) {
		if (mask != 0) lua_sethook(L, &masterHook, mask, count);
		else           lua_sethook(L, nullptr, 0, 0);
	};
	install(ctx->state);
	if (thread != nullptr && thread != ctx->state) install(thread);
}

void* defaultAlloc(void*, void* ptr, std::size_t, std::size_t nsize) noexcept {
	if (nsize == 0) {
		std::free(ptr); // NOLINT(cppcoreguidelines-no-malloc): the allocator itself
		return nullptr;
	}
	return std::realloc(ptr, nsize); // NOLINT(cppcoreguidelines-no-malloc)
}

void* limitedAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
	auto* mem = static_cast<MemoryTracker*>(ud);
	const std::size_t old = ptr != nullptr ? osize : 0; // osize is a type tag for new blocks
	// Only growth inside a protected call may fail: Lua requires shrinking to
	// succeed, and an unprotected allocation failure aborts the process.
	if (nsize > old && mem->limit != 0 && mem->ctx != nullptr && mem->ctx->protectedDepth > 0 &&
	    mem->used + (nsize - old) > mem->limit) {
		return nullptr;
	}
	void* result = mem->baseAlloc == &defaultAlloc ? defaultAlloc(nullptr, ptr, osize, nsize)
	                                               : mem->baseAlloc(mem->baseAllocData, ptr, osize, nsize);
	if (nsize == 0 || result != nullptr) {
		if (mem->used >= old) {
			mem->used -= old;
		} else {
			mem->used = 0;
			mem->exact = false;
		}
		mem->used += nsize;
		// Detached: an exact count reaches 0 only with the VM's last block,
		// which lua_close frees after every object, the strings holding this
		// ud included. Nothing refers to the tracker any more.
		if (mem->ctx == nullptr && mem->exact && mem->used == 0 && nsize == 0) delete mem;
	}
	return result;
}

void trackMemory(StateContext* ctx) {
	if (ctx->memory != nullptr) return;
	lua_State* L = ctx->state;
	void* ud = nullptr;
	const lua_Alloc current = lua_getallocf(L, &ud);
	if (current == &limitedAlloc && static_cast<MemoryTracker*>(ud)->ctx == nullptr) {
		// A tracker an earlier context of this VM detached: adopt it (its
		// count is exact) instead of stacking a second wrapper on it.
		ctx->memory = static_cast<MemoryTracker*>(ud);
		ctx->memory->ctx = ctx;
		return;
	}
	auto* mem = new MemoryTracker;
	mem->baseAlloc = current;
	mem->baseAllocData = ud;
	mem->used = static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNT)) * 1024 +
	            static_cast<std::size_t>(lua_gc(L, LUA_GCCOUNTB));
	mem->ctx = ctx;
	ctx->memory = mem;
	lua_setallocf(L, &limitedAlloc, mem);
}

// setmetatable refusing finalizers: upvalue 1 the original. Lua marks an
// object for finalization only if __gc is present when the metatable is
// set, so checking here is enough.
int setmetatableWithoutGc(lua_State* L) {
	if (lua_istable(L, 2)) {
		lua_pushliteral(L, "__gc");
		const bool hasGc = lua_rawget(L, 2) != LUA_TNIL;
		lua_pop(L, 1);
		if (hasGc) return luaL_error(L, "setmetatable: finalizers (__gc) are not allowed here");
	}
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
	return lua_gettop(L);
}

void applyBasePolicy(lua_State* L, const StateContext* ctx) {
	if (ctx->restrictedBaseLibrary) {
		lua_pushnil(L);
		Basics::setGlobal(L, "dofile");
		lua_pushnil(L);
		Basics::setGlobal(L, "loadfile");
	}
	if (ctx->restrictedBaseLibrary || !ctx->binaryChunks) {
		wrapLoader(L, "load", 3);     // load(chunk, chunkname, mode, env)
	}
	if (!ctx->restrictedBaseLibrary && !ctx->binaryChunks) {
		wrapLoader(L, "loadfile", 2); // loadfile(filename, mode, env)
		lua_pushcfunction(L, textOnlyDofile);
		Basics::setGlobal(L, "dofile");
	}
	if (ctx->refuseFinalizers) {
		if (Basics::pushGlobal(L, "setmetatable") == Type::Function) {
			lua_pushcclosure(L, setmetatableWithoutGc, 1);
			Basics::setGlobal(L, "setmetatable");
		} else {
			lua_pop(L, 1);
		}
	}
}

namespace {

struct LibraryName {
	const char* name;
	std::uint32_t bit;
};
// Bits as State::Library (lualib.h's LUA_*K order).
constexpr LibraryName kLibraryNames[] = {
	{"package", 1u << 1}, {"coroutine", 1u << 2}, {"debug", 1u << 3}, {"io", 1u << 4},
	{"math", 1u << 5},    {"os", 1u << 6},        {"string", 1u << 7}, {"table", 1u << 8},
	{"utf8", 1u << 9},
};
constexpr std::uint32_t kBaseBit = 1u;

// Library bit and the name of the global table ("" for the base library)
// of an excludedFunctions entry; the function's name goes to @p function.
std::uint32_t splitExclusion(const std::string& entry, std::string& library, std::string& function) {
	const std::size_t dot = entry.find('.');
	if (dot == std::string::npos) {
		library.clear();
		function = entry;
		if (!function.empty()) return kBaseBit;
	} else {
		library = entry.substr(0, dot);
		function = entry.substr(dot + 1);
		for (const LibraryName& lib : kLibraryNames) {
			if (library == lib.name && !function.empty() &&
			    function.find('.') == std::string::npos) {
				return lib.bit;
			}
		}
	}
	throw std::invalid_argument("luaembed: excludedFunctions: '" + entry +
	                            "' is not a standard library function");
}

} // namespace

std::uint32_t librariesWithExclusions(const StateContext* ctx) {
	std::uint32_t bits = 0;
	std::string library;
	std::string function;
	for (const std::string& entry : ctx->excludedFunctions) {
		bits |= splitExclusion(entry, library, function);
	}
	return bits;
}

void applyExclusions(lua_State* L, StateContext* ctx, std::uint32_t opened) {
	std::string library;
	std::string function;
	std::string missing;          // the first name not found
	std::uint32_t failed = 0;     // its library stays unchecked: reopening reports it again
	const auto& list = ctx->excludedFunctions;
	for (auto it = list.begin(); it != list.end(); ++it) {
		const std::string& entry = *it;
		const std::uint32_t bit = splitExclusion(entry, library, function);
		if ((bit & opened) == 0) continue;
		lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
		if (!library.empty()) {
			lua_pushstring(L, library.c_str());
			lua_rawget(L, -2);
			lua_remove(L, -2);
		}
		bool found = false;
		if (lua_istable(L, -1)) {
			lua_pushstring(L, function.c_str());
			found = lua_rawget(L, -2) != LUA_TNIL;
			lua_pop(L, 1);
		}
		if (found) {
			lua_pushstring(L, function.c_str());
			lua_pushnil(L);
			lua_rawset(L, -3);
		}
		lua_pop(L, 1);
		// Not an error: removed by an earlier open of the library, by an
		// earlier entry of the list, or by restrictedBaseLibrary.
		const bool known = (ctx->exclusionsApplied & bit) != 0 ||
		                   std::find(list.begin(), it, entry) != it ||
		                   (library.empty() && ctx->restrictedBaseLibrary &&
		                    (function == "dofile" || function == "loadfile"));
		if (!found && !known) {
			failed |= bit;
			if (missing.empty()) missing = entry;
		}
	}
	// Every function found is gone before reporting: a host that catches
	// the error keeps no excluded function the list did name correctly.
	ctx->exclusionsApplied |= opened & ~failed;
	if (!missing.empty()) {
		throw std::invalid_argument("luaembed: excludedFunctions: '" + missing +
		                            "' does not exist in the opened library");
	}
}

const char* chunkMode(lua_State* L, const char* requested) noexcept {
	const StateContext* ctx = StateRegistry::find(L);
	if (ctx == nullptr || ctx->binaryChunks) return requested;
	if (requested == nullptr || std::strchr(requested, 't') != nullptr) return "t";
	return "";
}

} // namespace detail
} // namespace Lua
