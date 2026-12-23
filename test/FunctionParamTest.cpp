#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

// std::function parameters: Lua functions passed to C++ as callbacks (#80),
// called during the bound call or stored and called later.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

// Calls its callbacks right away (case 1) or keeps them (case 2).
struct Scheduler {
	std::vector<std::function<void()>> ticks;
	std::function<double(double)> stored;

	double integrate(std::function<double(double)> f, double a, double b) {
		const int steps = 100;
		const double h = (b - a) / steps;
		double sum = 0;
		for (int i = 0; i < steps; ++i) sum += f(a + (i + 0.5) * h) * h;
		return sum;
	}
	int forEach(int n, std::function<void(int, const std::string&)> visit) {
		for (int i = 1; i <= n; ++i) visit(i, "item" + std::to_string(i));
		return n;
	}
	void every(std::function<void()> tick) { ticks.push_back(std::move(tick)); }
	void keep(std::function<double(double)> f) { stored = std::move(f); }
	// Calls f, catches its error in C++ and returns a fallback.
	double tryCall(std::function<double()> f) {
		try {
			return f();
		} catch (const LuaException& e) {
			caught = e.error();
			return -1;
		}
	}
	void runTicks() {
		for (auto& tick : ticks) tick();
	}
	bool hasHandler(std::optional<std::function<void()>> handler) { return handler.has_value(); }

	std::optional<LuaError> caught;
};

struct FunctionParamTest : ::testing::Test {
	State lua{State::LibBase | State::LibCoroutine | State::LibString | State::LibTable};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
	Scheduler sched;

	FunctionParamTest() {
		Metatable<Scheduler>::registerMetatable(lua);
		lua.binding.method<Scheduler, &Scheduler::integrate>("integrate");
		lua.binding.method<Scheduler, &Scheduler::forEach>("forEach");
		lua.binding.method<Scheduler, &Scheduler::every>("every");
		lua.binding.method<Scheduler, &Scheduler::keep>("keep");
		lua.binding.method<Scheduler, &Scheduler::tryCall>("tryCall");
		lua.binding.method<Scheduler, &Scheduler::runTicks>("runTicks");
		lua.binding.method<Scheduler, &Scheduler::hasHandler>("hasHandler");
		lua.variables.write("sched", std::ref(sched));
	}

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }
};

// Case 1: called during the bound call.

TEST_F(FunctionParamTest, CalledDuringTheCall) {
	run("area = sched:integrate(function(x) return x * x end, 0, 1)");
	EXPECT_NEAR(readVar<double>(lua, "area"), 1.0 / 3.0, 1e-4);
	run(R"(
		seen = {}
		n = sched:forEach(3, function(i, name) seen[i] = name end)
		assert(n == 3 and seen[1] == "item1" and seen[3] == "item3")
	)");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(FunctionParamTest, ArgumentMustBeAFunction) {
	EXPECT_EQ(lua.loadAndExecuteScript("sched:integrate(5, 0, 1)"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("bad argument #1 to 'integrate' (function expected, got number)"),
	          std::string::npos)
		<< lastMessage(log);
	EXPECT_EQ(lua.loadAndExecuteScript("sched:integrate(nil, 0, 1)"), Status::RuntimeError);
	run("assert(sched:hasHandler(function() end) == true and sched:hasHandler(nil) == false)");
	run("assert(sched:hasHandler() == false)");
}

TEST_F(FunctionParamTest, ErrorCaughtInCpp) {
	run("r = sched:tryCall(function() error('boom') end)");
	EXPECT_EQ(readVar<double>(lua, "r"), -1);
	ASSERT_TRUE(sched.caught.has_value());
	EXPECT_EQ(sched.caught->status, Status::RuntimeError);
	EXPECT_NE(sched.caught->message.raw().find(":1: boom"), std::string::npos) << sched.caught->message.raw();
	EXPECT_TRUE(log.entries().empty()); // C++ handled it: nothing reported
}

TEST_F(FunctionParamTest, ErrorLeftUncaughtIsTheSameLuaError) {
	EXPECT_EQ(lua.loadAndExecuteScript("sched:integrate(function(x) error('bad x') end, 0, 1)"),
	          Status::RuntimeError);
	ASSERT_EQ(log.entries().size(), 1u); // reported once, by the outer call
	const std::string message = lastMessage(log);
	EXPECT_NE(message.find(":1: bad x"), std::string::npos) << message;
	EXPECT_EQ(message.find("C++ exception"), std::string::npos) << message;
	// A script catches it like any error, with the original message.
	run(R"(
		local ok, err = pcall(sched.integrate, sched, function() error('inner') end, 0, 1)
		assert(not ok and err:find(':%d+: inner$'), err)
	)");
}

TEST_F(FunctionParamTest, WrongResultType) {
	run("r = sched:tryCall(function() return 'x' end)");
	ASSERT_TRUE(sched.caught.has_value());
	EXPECT_EQ(sched.caught->status, Status::ResultTypeMismatch);
	EXPECT_EQ(sched.caught->message.raw(), "callback: result 1: number expected, got string");
	run("r = sched:tryCall(function() end)");
	EXPECT_EQ(sched.caught->message.raw(), "callback: result 1: number expected, got nil");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(FunctionParamTest, TupleAndOptionalResults) {
	lua.registerMethod("pair", [](State& s) -> int {
		const auto f = s.getArgument<std::function<std::tuple<int, std::optional<std::string>>()>>(1);
		const auto [n, label] = f();
		s.variables.write("n", n);
		s.variables.write("label", label.value_or("none"));
		return 0;
	});
	run("pair(function() return 7, 'seven' end)");
	EXPECT_EQ(readVar<int>(lua, "n"), 7);
	EXPECT_EQ(readVar<std::string>(lua, "label"), "seven");
	run("pair(function() return 8 end)");
	EXPECT_EQ(readVar<std::string>(lua, "label"), "none");
	EXPECT_EQ(lua.loadAndExecuteScript("pair(function() return 'x', 'y' end)"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("callback: result 1: number expected, got string"), std::string::npos)
		<< lastMessage(log);
}

// Case 2: stored and called later.

TEST_F(FunctionParamTest, StoredAndCalledLater) {
	run("count = 0 sched:every(function() count = count + 1 end)");
	run("collectgarbage()"); // the std::function keeps the Lua function alive
	sched.runTicks();
	sched.ticks.front()();
	EXPECT_EQ(readVar<int>(lua, "count"), 2);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(FunctionParamTest, StoredErrorThrowsAndIsNotReported) {
	run("sched:every(function() error('late') end)");
	try {
		sched.runTicks();
		FAIL() << "no exception";
	} catch (const LuaException& e) {
		EXPECT_EQ(e.error().status, Status::RuntimeError);
		EXPECT_NE(e.error().message.raw().find(":1: late"), std::string::npos);
	}
	EXPECT_TRUE(log.entries().empty());
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(FunctionParamTest, StoredWithTraceback) {
	lua.diagnostics.setTracebackEnabled(true);
	run("sched:every(function() error('late') end)");
	try {
		sched.runTicks();
		FAIL() << "no exception";
	} catch (const LuaException& e) {
		EXPECT_TRUE(e.error().message.traceback().has_value());
		EXPECT_NE(std::string(e.what()).find("stack traceback"), std::string::npos);
	}
}

TEST_F(FunctionParamTest, CalledAfterTheStateIsGone) {
	std::function<void()> tick;
	{
		State other{State::LibBase};
		Metatable<Scheduler>::registerMetatable(other);
		other.binding.method<Scheduler, &Scheduler::every>("every");
		Scheduler s;
		other.variables.write("sched", std::ref(s));
		ASSERT_EQ(other.loadAndExecuteScript("sched:every(function() end)"), Status::Ok);
		tick = s.ticks.front();
	}
	EXPECT_THROW(tick(), std::logic_error);
}

// Coroutines: the callback runs on the main thread.

TEST_F(FunctionParamTest, RegisteredInACoroutineThatIsGone) {
	run(R"(
		count = 0
		local co = coroutine.create(function()
			local step = 5
			sched:every(function() count = count + step end)
			coroutine.yield()
		end)
		coroutine.resume(co)
		co = nil
		collectgarbage()
	)");
	sched.runTicks();
	EXPECT_EQ(readVar<int>(lua, "count"), 5);
}

TEST_F(FunctionParamTest, CalledWhileACoroutineRuns) {
	run(R"(
		log = {}
		sched:every(function() log[#log + 1] = "tick" end)
		local co = coroutine.wrap(function(a)
			log[#log + 1] = "before " .. a
			sched:runTicks()                 -- C++ calls the stored callback
			local b = coroutine.yield(a + 1)
			log[#log + 1] = "after " .. b
			sched:runTicks()
			return "done"
		end)
		assert(co(1) == 2)
		assert(co(10) == "done")
		assert(table.concat(log, ",") == "before 1,tick,after 10,tick", table.concat(log, ","))
	)");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(FunctionParamTest, CallbackCannotYield) {
	run(R"(
		local co = coroutine.create(function()
			return sched:tryCall(function() coroutine.yield() return 1 end)
		end)
		ok, r = coroutine.resume(co)
	)");
	EXPECT_EQ(readVar<double>(lua, "r"), -1);
	ASSERT_TRUE(sched.caught.has_value());
	EXPECT_NE(sched.caught->message.raw().find("yield"), std::string::npos) << sched.caught->message.raw();
}

// Limits apply inside the callback, and their status survives the way back.

TEST_F(FunctionParamTest, BudgetStopsTheCallback) {
	lua.limits.setInstructionBudget(10000);
	run("function spin() sched:integrate(function() while true do end end, 0, 1) end");
	EXPECT_EQ(lua.executeFunction("spin"), Status::BudgetExceeded);
	run("x = 1"); // the next call runs normally
}

TEST_F(FunctionParamTest, BudgetForAStoredCallback) {
	run("sched:every(function() while true do end end)");
	lua.limits.setInstructionBudget(10000);
	try {
		sched.runTicks();
		FAIL() << "no exception";
	} catch (const LuaException& e) {
		EXPECT_EQ(e.error().status, Status::BudgetExceeded);
	}
}

TEST_F(FunctionParamTest, MemoryErrorKeepsItsStatus) {
	run("function grow() sched:integrate(function() return #string.rep('x', 1 << 26) end, 0, 1) end");
	lua.limits.setMemoryLimit(4u << 20);
	EXPECT_EQ(lua.executeFunction("grow"), Status::MemoryError);
	lua.limits.setMemoryLimit(0);
	run("x = 1");
}

} // namespace
} // namespace Lua
