#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/Options.hpp>

#include "TestSupport.hpp"

#include <optional>
#include <string>
#include <string_view>

// Lua::Options: option table arguments with defaults and uniform errors.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

struct Move {
	double velocity = 0;
	std::string mode;
	std::optional<int> id;
};

struct OptionsTest : ::testing::Test {
	State lua{State::LibBase | State::LibString};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
	Move last;
	int topInside = -1;

	OptionsTest() {
		lua.registerMethod("moveTo", [this](State& s) -> int {
			const int top = s.getStackSize();
			Options opts(s.getState(), 3);
			last.velocity = opts.get("velocity", 1.0);
			last.mode = opts.get<std::string>("mode", "linear");
			last.id = opts.get<std::optional<int>>("id");
			topInside = s.getStackSize() - top; // reads leave the stack as they found it
			return 0;
		});
		lua.registerMethod("needsMode", [](State& s) -> int {
			Options opts(s.getState(), 1);
			Stack<std::string>::push(s.getState(), opts.get<std::string>("mode"));
			return 1;
		});
	}

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }
	std::string fails(const char* src) {
		EXPECT_EQ(lua.loadAndExecuteScript(src), Status::RuntimeError);
		return lastMessage(log);
	}
};

TEST_F(OptionsTest, ReadsGivenOptions) {
	run("moveTo(1, 2, { velocity = 0.5, mode = 'joint', id = 7 })");
	EXPECT_DOUBLE_EQ(last.velocity, 0.5);
	EXPECT_EQ(last.mode, "joint");
	EXPECT_EQ(last.id, 7);
	EXPECT_EQ(topInside, 0);
}

TEST_F(OptionsTest, MissingOptionsTakeTheirDefaults) {
	run("moveTo(1, 2, {})");
	EXPECT_DOUBLE_EQ(last.velocity, 1.0);
	EXPECT_EQ(last.mode, "linear");
	EXPECT_FALSE(last.id.has_value());
	run("moveTo(1, 2, { velocity = 3 })");
	EXPECT_DOUBLE_EQ(last.velocity, 3.0);
	EXPECT_EQ(last.mode, "linear");
}

TEST_F(OptionsTest, NoTableMeansNoOptions) {
	run("moveTo(1, 2)");
	EXPECT_DOUBLE_EQ(last.velocity, 1.0);
	run("moveTo(1, 2, nil)");
	EXPECT_EQ(last.mode, "linear");
	EXPECT_EQ(topInside, 0);
}

TEST_F(OptionsTest, WrongTypeIsAnErrorNotTheDefault) {
	const std::string message = fails("moveTo(1, 2, { velocity = 'fast' })");
	EXPECT_NE(message.find(":1: bad option 'velocity' to 'moveTo' (number expected, got string)"),
	          std::string::npos)
		<< message;
}

TEST_F(OptionsTest, ConvertsLikeAnArgument) {
	const std::string message = fails("moveTo(1, 2, { id = 2.5 })");
	EXPECT_NE(message.find("bad option 'id' to 'moveTo' (number has no integer representation)"),
	          std::string::npos)
		<< message;
	run("moveTo(1, 2, { id = 3.0 })");
	EXPECT_EQ(last.id, 3);
}

TEST_F(OptionsTest, RequiredOptionMissing) {
	EXPECT_NE(fails("needsMode({})").find("bad option 'mode' to 'needsMode' (string expected, got nil)"),
	          std::string::npos)
		<< lastMessage(log);
	EXPECT_NE(fails("needsMode()").find("bad option 'mode' to 'needsMode' (string expected, got nil)"),
	          std::string::npos)
		<< lastMessage(log);
}

TEST_F(OptionsTest, NonTableArgumentIsABadArgument) {
	const std::string message = fails("moveTo(1, 2, 5)");
	EXPECT_NE(message.find("bad argument #3 to 'moveTo' (table expected, got number)"), std::string::npos)
		<< message;
}

TEST_F(OptionsTest, ScriptCanCatchTheError) {
	run(R"(
		local ok, err = pcall(moveTo, 1, 2, { velocity = true })
		assert(not ok and err:find("bad option 'velocity'", 1, true), err)
	)");
}

TEST_F(OptionsTest, ReadsRaw) {
	run("moveTo(1, 2, setmetatable({}, { __index = { velocity = 9 } }))");
	EXPECT_DOUBLE_EQ(last.velocity, 1.0);
}

TEST_F(OptionsTest, BorrowedStringsLiveForTheCall) {
	std::string seen;
	lua.registerMethod("label", [&seen](State& s) -> int {
		Options opts(s.getState(), 1);
		const std::string_view text = opts.get<std::string_view>("text");
		const char* fallback = opts.get("other", "none");
		seen = std::string(text) + "/" + fallback;
		return 0;
	});
	run("label({ text = 'hello' })");
	EXPECT_EQ(seen, "hello/none");
}

struct Robot {
	double speed = 0;
	void configure(int axis, Options opts) { speed = axis * opts.get("speed", 2.0); }
};

TEST_F(OptionsTest, ParameterOfABoundMethod) {
	Metatable<Robot>::registerMetatable(lua);
	lua.binding.method<Robot, &Robot::configure>("configure");
	Robot robot;
	lua.variables.write("robot", std::ref(robot));
	run("robot:configure(3, { speed = 1.5 })");
	EXPECT_DOUBLE_EQ(robot.speed, 4.5);
	run("robot:configure(2)");
	EXPECT_DOUBLE_EQ(robot.speed, 4.0);
	const std::string message = fails("robot:configure(1, { speed = 'x' })");
	EXPECT_NE(message.find("bad option 'speed' to 'configure' (number expected, got string)"),
	          std::string::npos)
		<< message;
	EXPECT_NE(fails("robot:configure(1, 'x')").find("table expected, got string"), std::string::npos)
		<< lastMessage(log);
}

} // namespace
} // namespace Lua
