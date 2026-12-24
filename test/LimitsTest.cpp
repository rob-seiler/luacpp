#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <lua/lua.hpp> // lua_gethook

#include "TestSupport.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>

// state.limits (instruction budget, memory limit, interrupt), StatePolicy
// and the custom-allocator constructor.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

// ---- instruction budget ---------------------------------------------------

TEST(LimitsTest, BudgetStopsAnEndlessLoop) {
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript("while true do end"), Status::BudgetExceeded);
	EXPECT_NE(lastMessage(log).find("instruction budget exceeded"), std::string::npos);
	EXPECT_EQ(log.entries().back().status, Status::BudgetExceeded);
}

TEST(LimitsTest, BudgetCannotBeEscapedWithPcall) {
	State lua(State::LibBase);
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		while true do pcall(function() while true do end end) end
	)"), Status::BudgetExceeded);
}

TEST(LimitsTest, StopCaughtByPcallInATailCallStillFails) {
	// The script's pcall catches the abort and the tail call returns without
	// another instruction: the call must still report the stop, and its
	// results must not stay on the stack.
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript("return pcall(function() while true do end end)"),
	          Status::BudgetExceeded);
	EXPECT_NE(lastMessage(log).find("instruction budget exceeded"), std::string::npos);
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok);
}

TEST(LimitsTest, StopCaughtByPcallWithFixedResultsKeepsTheHostStack) {
	// Same as above through executeFunction with a fixed result count (the
	// stack base is derived after the call there): values the host left on
	// the stack stay, with and without the traceback handler.
	for (const bool traceback : {false, true}) {
		State lua(State::LibBase);
		auto& log = lua.diagnostics.installLogger<MemoryLogger>();
		lua.diagnostics.setTracebackEnabled(traceback);
		ASSERT_EQ(lua.loadAndExecuteScript(
			"function f(a) return pcall(function() while true do end end) end"), Status::Ok);
		lua.limits.setInstructionBudget(10000);
		lua.pushToStack(42);
		lua.pushToStack("kept");
		EXPECT_EQ((lua.executeFunction<2>("f", 1)), Status::BudgetExceeded);
		EXPECT_NE(lastMessage(log).find("instruction budget exceeded"), std::string::npos);
		ASSERT_EQ(lua.getStackSize(), 2);
		EXPECT_EQ(lua.executeFunctionReturning<int>("f", 1), std::nullopt);
		ASSERT_EQ(lua.getStackSize(), 2);
		lua.popStack(2);
		lua.limits.setInstructionBudget(0);
		EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok);
	}
}

TEST(LimitsTest, ErrorObjectTostringRunsUnderTheBudget) {
	// The message is made after the call returned; an endless __tostring
	// must not hang the host.
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript(
		"error(setmetatable({}, {__tostring = function() while true do end end}))"),
		Status::RuntimeError);
	EXPECT_EQ(lastMessage(log), "(error object is a table value)");
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok);
}

TEST(LimitsTest, BudgetIsPerOutermostCall) {
	State lua(State::LibBase);
	lua.limits.setInstructionBudget(50000);
	// Each call alone fits; together they would not.
	for (int i = 0; i < 5; ++i) {
		EXPECT_EQ(lua.loadAndExecuteScript("for i = 1, 5000 do end"), Status::Ok);
	}
	lua.limits.setInstructionBudget(0);
	EXPECT_EQ(lua.loadAndExecuteScript("for i = 1, 200000 do end"), Status::Ok);
}

TEST(LimitsTest, BudgetCoversCoroutines) {
	State lua(State::LibBase | State::LibCoroutine);
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		local co = coroutine.wrap(function() while true do end end)
		co()
	)"), Status::BudgetExceeded);
}

TEST(LimitsTest, BudgetCoexistsWithTheDebugHook) {
	State lua(State::LibBase);
	int lines = 0;
	lua.diagnostics.registerDebugHook([&](State&, const DebugInfo&) { ++lines; }, MaskLine);
	lua.limits.setInstructionBudget(10000);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1\ny = 2\nz = 3"), Status::Ok);
	EXPECT_EQ(lines, 3);
	EXPECT_EQ(lua.loadAndExecuteScript("while true do end"), Status::BudgetExceeded);
}

TEST(LimitsTest, UserCountHookKeepsItsInterval) {
	State lua(State::LibBase);
	int counts = 0;
	lua.diagnostics.registerDebugHook([&](State&, const DebugInfo&) { ++counts; }, MaskCount, 100);
	lua.limits.setInstructionBudget(1'000'000); // step 1000, gcd with 100 = 100
	ASSERT_EQ(lua.loadAndExecuteScript("for i = 1, 10000 do end"), Status::Ok);
	const int withBudget = counts;
	lua.limits.setInstructionBudget(0);
	counts = 0;
	ASSERT_EQ(lua.loadAndExecuteScript("for i = 1, 10000 do end"), Status::Ok);
	EXPECT_GT(counts, 50);
	EXPECT_EQ(withBudget, counts);
}

TEST(LimitsTest, ThrowingDebugHookBecomesALuaError) {
	// Not status -1 (Lua's catch-all for foreign exceptions): a Lua error
	// carrying what(), with the stack left balanced.
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.diagnostics.registerDebugHook(
		[](State&, const DebugInfo&) { throw std::runtime_error("hook failed"); }, MaskLine);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("C++ exception: hook failed"), std::string::npos);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// ---- interrupt --------------------------------------------------------------

// Runs @p script, which calls started() once it is under way, while another
// thread interrupts it 10 ms later. An interrupt before the call would be
// discarded by design (and the script would never end).
Status runAndInterrupt(State& lua, const char* script) {
	static std::atomic<bool> running;
	running = false;
	lua.registerNativeFunction("started", [](lua_State*) -> int {
		running = true;
		return 0;
	});
	std::thread stopper([&lua] {
		while (!running) std::this_thread::yield();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		lua.limits.interrupt();
	});
	const Status rc = lua.loadAndExecuteScript(script);
	stopper.join();
	return rc;
}

TEST(LimitsTest, InterruptFromAnotherThread) {
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.limits.setInterruptible(true);
	EXPECT_EQ(runAndInterrupt(lua, "started() while true do end"), Status::Interrupted);
	EXPECT_NE(lastMessage(log).find("script interrupted"), std::string::npos);
	// The next call runs normally.
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok);
}

TEST(LimitsTest, InterruptStopsALoopInsidePcall) {
	State lua(State::LibBase);
	lua.limits.setInterruptible(true);
	EXPECT_EQ(runAndInterrupt(lua, R"(
		started()
		while true do pcall(function() while true do end end) end
	)"), Status::Interrupted);
}

TEST(LimitsTest, InterruptStopsALoopInACoroutine) {
	State lua(State::LibBase | State::LibCoroutine);
	lua.limits.setInterruptible(true); // before the coroutine is created
	EXPECT_EQ(runAndInterrupt(lua, R"(
		local co = coroutine.wrap(function() started() while true do end end)
		co()
	)"), Status::Interrupted);
}

TEST(LimitsTest, InstructionBudgetAlsoServesInterrupt) {
	State lua(State::LibBase);
	lua.limits.setInstructionBudget(std::uint64_t{1} << 62);
	EXPECT_EQ(runAndInterrupt(lua, "started() while true do end"), Status::Interrupted);
}

TEST(LimitsTest, InterruptOnlySetsTheFlag) {
	// interrupt() never touches the VM (another thread would race with it):
	// without a limit there is no hook to see the flag.
	State lua(State::LibBase);
	lua.limits.interrupt();
	EXPECT_EQ(lua_gethook(lua.getState()), nullptr);
	EXPECT_FALSE(lua.limits.interruptible());
}

TEST(LimitsTest, SetInterruptibleInstallsAndRemovesTheHook) {
	State lua(State::LibBase);
	lua.limits.setInterruptible(true);
	EXPECT_TRUE(lua.limits.interruptible());
	EXPECT_NE(lua_gethook(lua.getState()), nullptr);
	EXPECT_EQ(lua_gethookcount(lua.getState()), 1000);
	lua.limits.setInterruptible(false);
	EXPECT_EQ(lua_gethook(lua.getState()), nullptr);
}

TEST(LimitsTest, InterruptWithoutRunningCallDoesNotStopTheNextOne) {
	State lua(State::LibBase);
	lua.limits.setInterruptible(true);
	lua.limits.interrupt();
	EXPECT_EQ(lua.loadAndExecuteScript("for i = 1, 10000 do end x = 1"), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "x"), 1);
}

int interruptSelf(State& lua) {
	lua.limits.interrupt();
	return 0;
}

TEST(LimitsTest, InterruptFromABoundFunction) {
	State lua(State::LibBase);
	lua.limits.setInterruptible(true);
	lua.registerMethod("stop", [](State& s) { return interruptSelf(s); });
	EXPECT_EQ(lua.loadAndExecuteScript("stop() while true do end"), Status::Interrupted);
}

// ---- memory limit -----------------------------------------------------------

TEST(LimitsTest, MemoryLimitFailsTheScript) {
	State lua(State::LibBase | State::LibString);
	lua.limits.setMemoryLimit(lua.limits.memoryUsed() + 256 * 1024);
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		t = {}
		for i = 1, 1e7 do t[i] = string.rep("x", 100) .. i end
	)"), Status::MemoryError);
	// The state stays usable; dropping the data frees memory again.
	EXPECT_EQ(lua.loadAndExecuteScript("t = nil collectgarbage() x = 1"), Status::Ok);
	EXPECT_LE(lua.limits.memoryUsed(), lua.limits.memoryLimit());
}

TEST(LimitsTest, MemoryLimitNeverRefusesTheHost) {
	State lua(State::LibBase);
	lua.limits.setMemoryLimit(1); // below current usage
	const std::string big(100000, 'x');
	lua.variables.write("big", big); // unprotected: must not abort
	EXPECT_EQ(readVar<std::string>(lua, "big").size(), big.size());
	EXPECT_GT(lua.limits.memoryUsed(), 100000u);
	lua.limits.setMemoryLimit(0);
	EXPECT_EQ(lua.loadAndExecuteScript("x = #big"), Status::Ok);
}

TEST(LimitsTest, MemoryUsedTracksAllocations) {
	State lua(State::LibBase | State::LibString);
	const std::size_t before = lua.limits.memoryUsed();
	ASSERT_EQ(lua.loadAndExecuteScript("s = string.rep('x', 1000000)"), Status::Ok);
	EXPECT_GT(lua.limits.memoryUsed(), before + 1000000);
}

// ---- custom allocator -------------------------------------------------------

struct CountingAllocator {
	std::size_t calls = 0;
	std::size_t live = 0;
	static void* alloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
		auto* self = static_cast<CountingAllocator*>(ud);
		++self->calls;
		if (ptr != nullptr) self->live -= osize;
		if (nsize == 0) {
			std::free(ptr);
			return nullptr;
		}
		void* result = std::realloc(ptr, nsize);
		if (result != nullptr) self->live += nsize;
		else if (ptr != nullptr) self->live += osize;
		return result;
	}
};

TEST(LimitsTest, CustomAllocator) {
	CountingAllocator counter;
	{
		State lua(State::LibBase | State::LibString, &CountingAllocator::alloc, &counter);
		ASSERT_EQ(lua.loadAndExecuteScript("s = string.rep('x', 10000)"), Status::Ok);
		EXPECT_GT(counter.calls, 0u);
		EXPECT_EQ(counter.live, lua.limits.memoryUsed());

		// A memory limit wraps the custom allocator.
		lua.limits.setMemoryLimit(lua.limits.memoryUsed() + 64 * 1024);
		EXPECT_EQ(lua.loadAndExecuteScript("s2 = string.rep('x', 1000000)"), Status::MemoryError);
		EXPECT_EQ(counter.live, lua.limits.memoryUsed());
	}
	EXPECT_EQ(counter.live, 0u); // everything freed through it at close
}

// ---- StatePolicy ------------------------------------------------------------

// A binary chunk, produced by string.dump in a default state.
std::string binaryChunk() {
	State lua(State::LibBase | State::LibString);
	EXPECT_EQ(lua.loadAndExecuteScript("b = string.dump(function() x = 42 end)"), Status::Ok);
	return readVar<std::string>(lua, "b");
}

TEST(LimitsTest, BinaryChunksAllowedByDefault) {
	State lua(State::LibBase);
	lua.variables.write("b", binaryChunk());
	EXPECT_EQ(lua.loadAndExecuteScript("load(b)() y = x"), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "y"), 42);
}

TEST(LimitsTest, TextOnlyPolicy) {
	State::Policy policy;
	policy.binaryChunks = false;
	State lua(State::LibBase, policy);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	const std::string chunk = binaryChunk();
	lua.variables.write("b", chunk);

	// Base library: load (also with an explicit "b" mode) and loadfile.
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		f1, e1 = load(b)
		f2, e2 = load(b, "chunk", "b")
		f3 = load("return 7")
	)"), Status::Ok);
	EXPECT_NE(readVar<std::string>(lua, "e1").find("binary"), std::string::npos);
	EXPECT_NE(readVar<std::string>(lua, "e2").find("binary"), std::string::npos);
	EXPECT_EQ(lua.loadAndExecuteScript("seven = f3()"), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "seven"), 7);

	// load keeps an explicit env (and its absence).
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		env = {}
		load("v = 1", "c", "t", env)()
		load("w = 2")()
	)"), Status::Ok);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(env.v == 1 and v == nil and w == 2)"), Status::Ok);

	// luaembed's loaders.
	EXPECT_EQ(lua.loadAndExecuteScript(chunk.c_str()), Status::SyntaxError);
	EXPECT_NE(lastMessage(log).find("binary"), std::string::npos);
	EXPECT_EQ(lua.loadScript("key", chunk.c_str()), Status::SyntaxError);

	// loadfile/dofile stay, text only.
	EXPECT_EQ(lua.loadAndExecuteScript("assert(loadfile and dofile)"), Status::Ok);
}

TEST(LimitsTest, RestrictedBaseLibrary) {
	State::Policy policy;
	policy.restrictedBaseLibrary = true;
	State lua(State::LibBase, policy);
	lua.variables.write("b", binaryChunk());
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		assert(dofile == nil and loadfile == nil)
		assert(load(b) == nil)
		assert(load("return 1")() == 1)
		assert(print and pcall)
	)"), Status::Ok);
}

TEST(LimitsTest, RestrictivePolicyDoesNotPreloadTheBaseLibrary) {
	State::Policy policy;
	policy.restrictedBaseLibrary = true;
	State lua(State::LibPackage, policy);
	lua.preloadLibrary(State::LibBase | State::LibString);
	EXPECT_EQ(lua.loadAndExecuteScript("require('_G')"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("s = require('string').rep('x', 2)"), Status::Ok);
	EXPECT_EQ(lua.loadAndExecuteScript("noDofile = dofile == nil"), Status::Ok);
	EXPECT_TRUE(readVar<bool>(lua, "noDofile"));
}

TEST(LimitsTest, PolicyAppliesToLaterOpenedBaseLibrary) {
	State::Policy policy;
	policy.restrictedBaseLibrary = true;
	State lua(State::LibNone, policy);
	lua.openLibrary(State::LibBase);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(dofile == nil)"), Status::Ok);
}

TEST(LimitsTest, ExcludedFunctionsAreRemoved) {
	State::Policy policy;
	policy.excludedFunctions = {"math.random", "math.randomseed", "collectgarbage"};
	State lua(State::LibBase | State::LibMath, policy);
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		assert(math.random == nil and math.randomseed == nil and collectgarbage == nil)
		assert(math.floor and print)
	)"), Status::Ok);
}

TEST(LimitsTest, ExcludedFunctionsApplyToLaterOpenedLibraries) {
	State::Policy policy;
	policy.excludedFunctions = {"math.random"};
	State lua(State::LibBase, policy);
	lua.openLibrary(State::LibMath);
	EXPECT_NO_THROW(lua.openLibrary(State::LibMath)); // already removed: no error
	EXPECT_EQ(lua.loadAndExecuteScript("assert(math.random == nil and math.floor)"), Status::Ok);
}

TEST(LimitsTest, UnknownExcludedFunctionsThrow) {
	State::Policy prefix;
	prefix.excludedFunctions = {"maths.random"};
	EXPECT_THROW(State(State::LibBase, prefix), std::invalid_argument);

	State::Policy typo;
	typo.excludedFunctions = {"math.randon"};
	EXPECT_THROW(State(State::LibMath, typo), std::invalid_argument);
	State lua(State::LibBase, typo); // math not opened: nothing to check yet
	EXPECT_THROW(lua.openLibrary(State::LibMath), std::invalid_argument);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST(LimitsTest, UnknownExcludedFunctionLeavesNoOtherBehind) {
	State::Policy policy;
	policy.excludedFunctions = {"math.randon", "os.execute"};
	State lua(State::LibBase, policy);
	EXPECT_THROW(lua.openLibrary(State::LibMath | State::LibOS), std::invalid_argument);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(os.execute == nil)"), Status::Ok);
	EXPECT_THROW(lua.openLibrary(State::LibMath), std::invalid_argument); // still reported
}

TEST(LimitsTest, ExcludedFunctionsAlreadyGoneAreNoError) {
	State::Policy policy;
	policy.restrictedBaseLibrary = true;
	policy.excludedFunctions = {"dofile", "math.random", "math.random"};
	EXPECT_NO_THROW(State(State::LibBase | State::LibMath, policy));
}

TEST(LimitsTest, PreloadLeavesLibrariesWithExclusionsOut) {
	State::Policy policy;
	policy.excludedFunctions = {"math.random"};
	State lua(State::LibBase | State::LibPackage, policy);
	lua.preloadLibrary(State::LibMath | State::LibString);
	EXPECT_EQ(lua.loadAndExecuteScript("require('math')"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(require('string').rep('x', 2) == 'xx')"), Status::Ok);
}

// An abort hooks every instruction of the thread it hit. A coroutine driven
// by the host inside another call keeps running afterwards: it must get the
// regular hook back.
TEST(LimitsTest, CoroutineSurvivingAnAbortGetsTheRegularHookBack) {
	State lua(State::LibBase);
	lua.diagnostics.setLogger(nullptr);
	lua.limits.setInstructionBudget(100000);
	lua_State* co = lua_newthread(lua.getState());
	State view(co);
	lua.registerMethod("nested", [&view](State&) {
		EXPECT_EQ(view.loadAndExecuteScript("while true do end"), Status::BudgetExceeded);
		return 0;
	});
	EXPECT_EQ(lua.loadAndExecuteScript("nested()"), Status::BudgetExceeded);
	lua.limits.setInstructionBudget(0);
	EXPECT_EQ(view.loadAndExecuteScript("for i = 1, 100 do end"), Status::Ok);
	EXPECT_NE(lua_gethookcount(co), 1);
}

} // namespace
} // namespace Lua
