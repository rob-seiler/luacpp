#ifndef LUACPP_ISOLATEDRUN_HPP
#define LUACPP_ISOLATEDRUN_HPP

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

	/// setmetatable refuses a metatable with __gc. Finalizers run without
	/// instruction budget and interrupt: refuse them for scripts that must
	/// not be able to hang the host.
	bool refuseFinalizers = false;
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
 * The string metatable is hidden from getmetatable, for good (once per VM).
 *
 * The destructor gives the chunks their previous _ENV back, drops the
 * environment and runs a full garbage collection, outside any instruction
 * budget: the finalizers of this run run there, before the next run starts.
 * If the script stopped the collector, it is restarted.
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
	// Sets the chunk's _ENV to the environment, remembering the old value.
	void adopt(const LuaRef& chunk);

	State& m_state;
	LuaRef m_environment;
	std::vector<std::pair<LuaRef, LuaRef>> m_chunks; // chunk, previous _ENV
	bool m_collectorWasRunning = true;
};

} // namespace Lua

#endif // LUACPP_ISOLATEDRUN_HPP
