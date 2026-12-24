#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/LuaRef.hpp>

#include "TestSupport.hpp"

#include <optional>
#include <stdexcept>
#include <string>

// State::load with chunk name and mode, loadScript chunk names,
// LuaRef::setEnvironment (#103).

namespace Lua {
namespace {

using Status = LuaError::Status;

struct LoadEnvironmentTest : ::testing::Test {
	State lua{State::LibBase | State::LibString};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	std::string lastMessage() {
		return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
	}
	LuaRef env() { return lua.newTable(); }
};

TEST_F(LoadEnvironmentTest, EachRunGetsItsOwnGlobals) {
	std::optional<LuaRef> chunk = lua.load("count = (count or 0) + 1; result = count", "=evaluation");
	ASSERT_TRUE(chunk.has_value()) << lastMessage();

	LuaRef first = env();
	chunk->setEnvironment(first);
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok) << lastMessage();
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok) << lastMessage();
	EXPECT_EQ(first.field<int>("result"), 2);

	LuaRef second = env();
	chunk->setEnvironment(second);
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok) << lastMessage();
	EXPECT_EQ(second.field<int>("result"), 1); // nothing carried over
	EXPECT_EQ(lua.variables.read<int>("count"), std::nullopt); // real globals untouched
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(LoadEnvironmentTest, EnvironmentCanExposeChosenFunctions) {
	std::optional<LuaRef> chunk = lua.load("out = tostring(41 + 1)", "=evaluation");
	ASSERT_TRUE(chunk.has_value());
	LuaRef sandbox = lua.newTable().set("tostring", lua.variables.ref("tostring"));
	chunk->setEnvironment(sandbox);
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok) << lastMessage();
	EXPECT_EQ(sandbox.field<std::string>("out"), "42");

	LuaRef empty = env(); // no tostring: the run fails, nothing leaks into it
	chunk->setEnvironment(empty);
	EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError);
}

TEST_F(LoadEnvironmentTest, NilEnvironmentMeansNoGlobals) {
	std::optional<LuaRef> chunk = lua.load("local x = 1 + 1; return x", "=local");
	ASSERT_TRUE(chunk.has_value());
	chunk->setEnvironment(LuaRef{});
	EXPECT_EQ(lua.executeFunctionReturning<int>(*chunk), 2);

	std::optional<LuaRef> global = lua.load("y = 1", "=global");
	ASSERT_TRUE(global.has_value());
	global->setEnvironment(LuaRef{});
	EXPECT_EQ(lua.executeFunction(*global), Status::RuntimeError); // indexing a nil _ENV
}

TEST_F(LoadEnvironmentTest, ClosuresOfEarlierRunsSeeTheNewEnvironment) {
	std::optional<LuaRef> chunk = lua.load("function get() return marker end", "=defs");
	ASSERT_TRUE(chunk.has_value());
	LuaRef first = lua.newTable().set("marker", 1);
	chunk->setEnvironment(first);
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok);
	LuaRef get = first.field("get");

	chunk->setEnvironment(lua.newTable().set("marker", 2));
	EXPECT_EQ(lua.executeFunctionReturning<int>(get), 2); // shares the chunk's _ENV upvalue
}

TEST_F(LoadEnvironmentTest, RefusesValuesThatAreNotMainChunks) {
	ASSERT_EQ(lua.loadAndExecuteScript("function pure(a) return a end"), Status::Ok);
	EXPECT_THROW(lua.variables.ref("pure").setEnvironment(env()), std::logic_error); // no upvalue
	EXPECT_THROW(lua.variables.ref("print").setEnvironment(env()), std::logic_error); // C function
	EXPECT_THROW(lua.newTable().setEnvironment(env()), std::logic_error);
	EXPECT_THROW(LuaRef{}.setEnvironment(env()), std::logic_error);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(LoadEnvironmentTest, EnvironmentOfAnotherVmIsRefused) {
	std::optional<LuaRef> chunk = lua.load("x = 1", "=c");
	ASSERT_TRUE(chunk.has_value());
	State other;
	EXPECT_THROW(chunk->setEnvironment(other.newTable()), std::logic_error);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(LoadEnvironmentTest, ChunkNameAppearsInErrors) {
	std::optional<LuaRef> chunk = lua.load("\nerror('boom')", "=evaluation");
	ASSERT_TRUE(chunk.has_value());
	EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError);
	EXPECT_NE(lastMessage().find("evaluation:2: boom"), std::string::npos) << lastMessage();
}

TEST_F(LoadEnvironmentTest, LoadScriptTakesAChunkName) {
	ASSERT_EQ(lua.loadScript("eval", "function evaluate(cycle)\n  error('bad')\nend\nevaluate()", "=evaluation"),
	          Status::Ok);
	EXPECT_EQ(lua.executeScript("eval"), Status::RuntimeError);
	EXPECT_NE(lastMessage().find("evaluation:2: bad"), std::string::npos) << lastMessage();
	EXPECT_EQ(lastMessage().find("[string"), std::string::npos) << lastMessage();
}

TEST_F(LoadEnvironmentTest, ModeRestrictsChunkKind) {
	EXPECT_EQ(lua.load("x = 1", "=text", "b"), std::nullopt); // text refused in binary mode
	EXPECT_NE(lastMessage().find("text chunk"), std::string::npos) << lastMessage();
	EXPECT_TRUE(lua.load("x = 1", "=text", "t").has_value());

	ASSERT_EQ(lua.loadAndExecuteScript("bytes = string.dump(function() return 7 end)"), Status::Ok);
	const std::optional<std::string> bytes = lua.variables.read<std::string>("bytes");
	ASSERT_TRUE(bytes.has_value());
	EXPECT_EQ(lua.load(*bytes, "=bin", "t"), std::nullopt); // binary refused in text mode
	std::optional<LuaRef> binary = lua.load(*bytes, "=bin", "b");
	ASSERT_TRUE(binary.has_value()) << lastMessage();
	EXPECT_EQ(lua.executeFunctionReturning<int>(*binary), 7);
}

TEST(LoadPolicy, TextOnlyPolicyWinsOverTheRequestedMode) {
	State source{State::LibBase | State::LibString};
	ASSERT_EQ(source.loadAndExecuteScript("bytes = string.dump(function() return 7 end)"), Status::Ok);
	const std::optional<std::string> bytes = source.variables.read<std::string>("bytes");
	ASSERT_TRUE(bytes.has_value());

	State::Policy policy;
	policy.binaryChunks = false;
	State lua{State::LibBase, policy};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
	EXPECT_EQ(lua.load(*bytes, "=bin", "bt"), std::nullopt);
	EXPECT_EQ(lua.load(*bytes, "=bin", "b"), std::nullopt);
	EXPECT_FALSE(log.entries().empty());
	EXPECT_TRUE(lua.load("x = 1", "=text", "bt").has_value());
}

TEST_F(LoadEnvironmentTest, EnvironmentOfAChunkStrippedOfDebugInfo) {
	ASSERT_EQ(lua.loadAndExecuteScript("bytes = string.dump(load('x = 5'), true)"), Status::Ok);
	std::optional<LuaRef> chunk = lua.load(readVar<std::string>(lua, "bytes"), "=run", "b");
	ASSERT_TRUE(chunk.has_value());
	const LuaRef own = env();
	chunk->setEnvironment(own);
	ASSERT_EQ(lua.executeFunction(*chunk), Status::Ok) << lastMessage();
	EXPECT_EQ(own.field<int>("x"), 5);
	EXPECT_TRUE(lua.variables.ref("x").isNil());
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
