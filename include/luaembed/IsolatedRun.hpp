#ifndef LUAEMBED_ISOLATEDRUN_HPP
#define LUAEMBED_ISOLATEDRUN_HPP

#include "LuaRef.hpp"
#include "State.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Lua {

/// What an IsolatedRun's environment leaves out or refuses.
struct IsolationOptions {
	/// Globals the run does not see. package and debug reach the real
	/// globals (package.loaded._G); require and dofile run code outside the
	/// run's environment.
	std::vector<std::string> hiddenGlobals{"package", "debug", "require", "dofile"};

	/// The global setmetatable refuses a metatable with __gc. Lua runs
	/// finalizers with hooks disabled, so no instruction budget or interrupt
	/// stops one that loops. On by default; turn it off for trusted scripts
	/// that need finalizers. Covers that name only, not the original reached
	/// otherwise (a host table holding it, debug); StatePolicy::
	/// refuseFinalizers covers the whole State.
	bool refuseFinalizers = true;
};

/**
 * @brief One run of compiled chunks in globals of its own, on a kept State.
 *
 * The environment is built anew for every run:
 * - functions and other non-table globals are copied (a function has no
 *   fields to change);
 * - every global table (the libraries, the tables of bound classes) is a
 *   read-only stand-in: reads and calls go through, writes raise, rawset
 *   writes only into the stand-in, getmetatable returns false. Stand-ins
 *   are shallow: a nested table is the real one;
 * - _G is the environment, load and loadfile default to it;
 * - IsolationOptions::hiddenGlobals are left out.
 * The metatables of strings and io file handles are hidden from
 * getmetatable, for good (once per VM).
 *
 * The destructor gives the chunks their previous _ENV back, drops the
 * environment and runs a full garbage collection, outside any instruction
 * budget: the finalizers of this run run there, before the next run starts.
 * The collector is left running or stopped as before the run. A closure
 * made in a run keeps that run's environment, also after it.
 *
 * Stand-ins look empty to next, rawget and host-side (raw) reads: a table
 * meant for C++ functions goes into environment(), not a global.
 *
 *   LuaRef chunk = *lua.load(code, "=evaluate");   // compiled once
 *   {
 *       Lua::IsolatedRun run(lua);
 *       run.environment().setField("station", std::ref(station));
 *       auto result = run.executeReturning<double>(chunk);
 *   }
 *
 * A chunk is a function from State::load (its first upvalue is _ENV); one
 * run at a time may use it. Values the host keeps from a run (LuaRefs)
 * keep what they reach alive.
 */
class IsolatedRun {
public:
	explicit IsolatedRun(State& state, const IsolationOptions& options = {});
	~IsolatedRun();

	IsolatedRun(const IsolatedRun&) = delete;
	IsolatedRun& operator=(const IsolatedRun&) = delete;
	IsolatedRun(IsolatedRun&&) = delete;
	IsolatedRun& operator=(IsolatedRun&&) = delete;

	/// The run's globals: add the values the run needs (setField / set).
	[[nodiscard]] LuaRef& environment() noexcept { return m_environment; }

	/// State::executeFunction on @p chunk, with _ENV set to environment().
	template <int NumRet = 0, typename... Args>
	LuaError::Status execute(const LuaRef& chunk, const Args&... args) {
		adopt(chunk);
		return m_state.executeFunction<NumRet>(chunk, args...);
	}

	/// State::executeFunctionReturning on @p chunk, in environment().
	template <typename T, typename... Args>
	[[nodiscard]] std::optional<T> executeReturning(const LuaRef& chunk, const Args&... args) {
		adopt(chunk);
		return m_state.executeFunctionReturning<T>(chunk, args...);
	}

private:
	// Gives the chunk a new _ENV upvalue holding the environment; the old
	// upvalue is kept by a holder function and restored by the destructor.
	void adopt(const LuaRef& chunk);

	State& m_state;
	LuaRef m_environment;
	std::vector<std::pair<LuaRef, LuaRef>> m_chunks; // chunk, holder of its own _ENV upvalue
	bool m_collectorWasRunning = true;
};

} // namespace Lua

#endif // LUAEMBED_ISOLATEDRUN_HPP
