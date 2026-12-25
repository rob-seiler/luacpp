// Running scripts you did not write: few libraries, a restrictive policy,
// and limits on time and memory. The scripts below each try to misbehave;
// every one is stopped and the state stays usable for the next.
// See docs/untrusted-scripts.md for what this does and does not cover.

#include <luaembed/State.hpp>

#include <chrono>
#include <cstddef>
#include <iostream>
#include <thread>

namespace {

using Status = Lua::LuaError::Status;

// Runs one script and compares how it ended.
bool expect(Lua::State& lua, const char* title, const char* script, Status expected) {
	std::cout << "\n" << title << '\n';
	const Status status = lua.loadAndExecuteScript(script);
	std::cout << "  -> " << Lua::describe(status) << '\n';
	return status == expected;
}

} // namespace

int main() {
	Lua::State::Policy policy;
	policy.binaryChunks = false;         // text only: Lua does not verify bytecode
	policy.restrictedBaseLibrary = true; // no dofile, no loadfile
	policy.refuseFinalizers = true;      // no limit stops a looping __gc

	// Only what scripts need. Not io, os, package or debug; not coroutine
	// either, because of the memory limit.
	Lua::State lua(Lua::State::LibBase | Lua::State::LibString | Lua::State::LibTable |
	                   Lua::State::LibMath,
	               policy);

	// Show errors on stdout, in line with the rest of the output.
	lua.diagnostics.setLogger(nullptr);
	lua.diagnostics.installErrorHandler<Lua::CallbackHandler>(
	    [](const Lua::LuaError& error) { std::cout << "  " << error.message.raw() << '\n'; });

	lua.limits.setMemoryLimit(std::size_t{4} << 20); // 4 MiB for the whole state
	lua.limits.setInstructionBudget(5'000'000);      // per call

	bool ok = true;
	ok &= expect(lua, "A well-behaved script",
	             "local sum = 0; for i = 1, 1000 do sum = sum + i end; print('  sum', sum)", Status::Ok);
	ok &= expect(lua, "An endless loop, with pcall to survive the abort",
	             "while true do pcall(function() while true do end end) end", Status::BudgetExceeded);
	ok &= expect(lua, "Eating memory",
	             "local t = {}; for i = 1, 1e6 do t[i] = ('x'):rep(1000) .. i end", Status::MemoryError);
	ok &= expect(lua, "Reading a file", "local f = io.open('secret.txt')", Status::RuntimeError);
	ok &= expect(lua, "A finalizer that never ends",
	             "setmetatable({}, { __gc = function() while true do end end })", Status::RuntimeError);

	// A stop button or watchdog: interrupt() may be called from any thread.
	// Without a budget, setInterruptible makes calls stoppable.
	lua.limits.setInstructionBudget(0);
	lua.limits.setInterruptible(true);
	std::thread watchdog([&lua] {
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		lua.limits.interrupt();
	});
	ok &= expect(lua, "An endless loop, stopped by another thread", "while true do end",
	             Status::Interrupted);
	watchdog.join();

	ok &= expect(lua, "The state still works", "print('  hello again')", Status::Ok);
	return ok ? 0 : 1;
}
