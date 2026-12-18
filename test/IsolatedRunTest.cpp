#include <gtest/gtest.h>

#include <luacpp/Bind.hpp>
#include <luacpp/IsolatedRun.hpp>
#include <luacpp/Metatable.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <optional>
#include <stdexcept>
#include <string>

namespace Lua {
namespace {

using Status = LuaError::Status;

LuaRef compile(State& lua, const char* code) {
	std::optional<LuaRef> chunk = lua.load(code, "=run");
	if (!chunk) throw std::runtime_error(std::string("does not compile: ") + code);
	return *chunk;
}

TEST(IsolatedRunTest, GlobalsOfARunAreGoneInTheNext) {
	State lua(State::LibBase);
	const LuaRef chunk = compile(lua, "x = (x or 0) + 1 return x");
	for (int i = 0; i < 3; ++i) {
		IsolatedRun run(lua);
		EXPECT_EQ(run.executeReturning<int>(chunk), std::optional<int>(1));
	}
	EXPECT_EQ(lua.variables.read<int>("x"), std::nullopt);
}

TEST(IsolatedRunTest, LibrariesAreReadOnlyStandIns) {
	State lua(State::LibBase | State::LibMath | State::LibString);
	const LuaRef chunk = compile(lua, R"(
		assert(not pcall(function() math.floor = nil end))
		assert(getmetatable(math) == false)
		rawset(math, "pi", 4)            -- lands in this run's stand-in only
		local n = 0
		for k in pairs(string) do n = n + 1 end
		local _, state = pairs(math)
		assert(state == math)            -- never the real table
		return n > 5 and math.pi
	)");
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.executeReturning<int>(chunk), std::optional<int>(4));
	}
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.executeReturning<double>(compile(lua, "return math.pi")).value_or(0) > 3.14,
		          true);
	}
	EXPECT_EQ(lua.loadAndExecuteScript("assert(math.floor and math.pi < 4)"), Status::Ok);
}

TEST(IsolatedRunTest, StringMetatableIsHidden) {
	State lua(State::LibBase | State::LibString);
	IsolatedRun run(lua);
	EXPECT_EQ(run.execute(compile(lua, "assert(getmetatable('') == false and ('a'):upper() == 'A')")),
	          Status::Ok);
}

TEST(IsolatedRunTest, LoadDefaultsToTheRunEnvironment) {
	State lua(State::LibBase);
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(compile(lua, R"(
			assert(_G == _ENV)
			load("y = 5")()
			assert(rawget(_G, "y") == 5)
			local own = {}
			load("z = 1", "c", "t", own)()
			assert(own.z == 1 and z == nil)
		)")), Status::Ok);
	}
	EXPECT_EQ(lua.variables.read<int>("y"), std::nullopt);
}

TEST(IsolatedRunTest, FileHandleMetatableIsHidden) {
	State lua(State::LibBase | State::LibIO);
	IsolatedRun run(lua);
	EXPECT_EQ(run.execute(compile(lua, "assert(getmetatable(io.stdout) == false)")), Status::Ok);
}

TEST(IsolatedRunTest, ClosuresKeepTheirRunsEnvironment) {
	State lua(State::LibBase);
	const LuaRef chunk = compile(lua, "return function() n = (n or 0) + 1 return n end");
	std::optional<LuaRef> first;
	std::optional<LuaRef> second;
	{
		IsolatedRun run(lua);
		first = run.executeReturning<LuaRef>(chunk);
	}
	{
		IsolatedRun run(lua);
		second = run.executeReturning<LuaRef>(chunk);
		ASSERT_TRUE(first && second);
		EXPECT_EQ(lua.executeFunctionReturning<int>(*first), std::optional<int>(1));
		EXPECT_EQ(lua.executeFunctionReturning<int>(*second), std::optional<int>(1));
	}
	EXPECT_EQ(lua.executeFunctionReturning<int>(*first), std::optional<int>(2));
	EXPECT_EQ(lua.variables.read<int>("n"), std::nullopt);
	const std::optional<LuaRef> plain = lua.executeFunctionReturning<LuaRef>(chunk);
	ASSERT_TRUE(plain.has_value());
	EXPECT_EQ(lua.executeFunctionReturning<int>(*plain), std::optional<int>(1));
	EXPECT_EQ(lua.variables.read<int>("n"), std::optional<int>(1)); // outside a run: real globals
}

TEST(IsolatedRunTest, HiddenGlobals) {
	State lua(State::LibBase | State::LibPackage | State::LibDebug);
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(compile(lua,
		              "assert(package == nil and debug == nil and require == nil and dofile == nil)")),
		          Status::Ok);
	}
	IsolationOptions options;
	options.hiddenGlobals = {"print"};
	IsolatedRun run(lua, options);
	EXPECT_EQ(run.execute(compile(lua, "assert(print == nil and debug)")), Status::Ok);
}

TEST(IsolatedRunTest, HostValuesGoIntoTheEnvironment) {
	State lua(State::LibBase);
	const LuaRef chunk = compile(lua, "return factor * 2");
	IsolatedRun run(lua);
	run.environment().setField("factor", 3);
	EXPECT_EQ(run.executeReturning<int>(chunk), std::optional<int>(6));
}

struct Counter {
	int value = 0;
	static int twice(int x) { return 2 * x; }
};

TEST(IsolatedRunTest, ClassTablesStayUsable) {
	State lua(State::LibBase);
	Metatable<Counter>::registerMetatable(lua);
	lua.binding.constructor<Counter>("Counter");
	lua.binding.staticFunction<&Counter::twice>("Counter", "twice");
	IsolatedRun run(lua);
	EXPECT_EQ(run.executeReturning<int>(compile(lua, R"(
		local c = Counter()
		assert(type(c) == "userdata" and getmetatable(c) == false)
		assert(not pcall(function() Counter.twice = nil end))
		return Counter.twice(4)
	)")), std::optional<int>(8));
}

int finalizedCount = 0;
int finalized(lua_State*) {
	++finalizedCount;
	return 0;
}

TEST(IsolatedRunTest, FinalizersOfARunRunBeforeTheNext) {
	State lua(State::LibBase);
	lua.registerNativeFunction("finalized", finalized);
	finalizedCount = 0;
	const LuaRef chunk = compile(lua, "setmetatable({}, { __gc = function() finalized() end })");
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(chunk), Status::Ok);
		EXPECT_EQ(finalizedCount, 0);
	}
	EXPECT_EQ(finalizedCount, 1);
}

TEST(IsolatedRunTest, RefuseFinalizers) {
	State lua(State::LibBase | State::LibString);
	IsolationOptions options;
	options.refuseFinalizers = true;
	IsolatedRun run(lua, options);
	EXPECT_EQ(run.execute(compile(lua, R"(
		local ok, msg = pcall(setmetatable, {}, { __gc = function() end })
		assert(not ok and msg:find("__gc", 1, true), msg)
		local t = setmetatable({}, { __index = function() return 1 end })
		assert(t.x == 1)
	)")), Status::Ok);
}

TEST(IsolatedRunTest, StoppedCollectorIsRestarted) {
	State lua(State::LibBase);
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(compile(lua, "collectgarbage('stop')")), Status::Ok);
	}
	EXPECT_NE(lua_gc(lua.getState(), LUA_GCISRUNNING), 0);
}

TEST(IsolatedRunTest, StoppedCollectorStaysStopped) {
	State lua(State::LibBase);
	lua_gc(lua.getState(), LUA_GCSTOP);
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(compile(lua, "collectgarbage('restart')")), Status::Ok);
	}
	EXPECT_EQ(lua_gc(lua.getState(), LUA_GCISRUNNING), 0);
}

TEST(IsolatedRunTest, ChunkGetsItsEnvironmentBack) {
	State lua(State::LibBase);
	const LuaRef chunk = compile(lua, "z = 1");
	{
		IsolatedRun run(lua);
		EXPECT_EQ(run.execute(chunk), Status::Ok);
		EXPECT_EQ(run.execute(chunk), Status::Ok); // same chunk twice in one run
	}
	EXPECT_EQ(lua.variables.read<int>("z"), std::nullopt);
	EXPECT_EQ(lua.executeFunction(chunk), Status::Ok);
	EXPECT_EQ(lua.variables.read<int>("z"), std::optional<int>(1));
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST(IsolatedRunTest, NotAChunkThrows) {
	State lua(State::LibBase);
	const std::optional<LuaRef> print = lua.variables.read<LuaRef>("print");
	ASSERT_TRUE(print.has_value());
	IsolatedRun run(lua);
	EXPECT_THROW((void)run.execute(*print), std::logic_error);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
