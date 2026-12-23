#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>

// executeFunction*Returning: a result of the wrong type is reported (#101).

namespace Lua {
namespace {

using Status = LuaError::Status;

struct Widget {
	int id = 0;
};

struct ResultTypeMismatchTest : ::testing::Test {
	State lua{State::LibBase};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void run(const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok);
	}
	std::string lastMessage() {
		return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
	}
	Status lastStatus() {
		return log.entries().empty() ? Status::Ok : log.entries().back().status;
	}
};

TEST_F(ResultTypeMismatchTest, SingleResultNamesFunctionPositionAndTypes) {
	run("function evaluate() return nil end");
	EXPECT_EQ(lua.executeFunctionReturning<double>("evaluate"), std::nullopt);
	EXPECT_EQ(lastStatus(), Status::ResultTypeMismatch);
	EXPECT_EQ(log.entries().back().category, LuaError::Category::Runtime);
	EXPECT_EQ(lastMessage(), "executeFunctionReturning: 'evaluate': result 1: number expected, got nil");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(ResultTypeMismatchTest, IntegerRangeAndRepresentation) {
	run("function half() return 2.5 end; function big() return 300 end");
	EXPECT_EQ(lua.executeFunctionReturning<int>("half"), std::nullopt);
	EXPECT_NE(lastMessage().find("result 1:"), std::string::npos) << lastMessage();
	EXPECT_NE(lastMessage().find("integer"), std::string::npos) << lastMessage();
	EXPECT_EQ(lua.executeFunctionReturning<std::int8_t>("big"), std::nullopt);
	EXPECT_EQ(lastStatus(), Status::ResultTypeMismatch);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(ResultTypeMismatchTest, TupleReportsTheFirstFailingElement) {
	run("function evaluate() return 1.5, 'yes', 'reason' end");
	using Result = std::tuple<double, std::optional<bool>, std::optional<std::string>>;
	EXPECT_EQ(lua.executeFunctionReturning<Result>("evaluate"), std::nullopt);
	EXPECT_EQ(lastMessage(), "executeFunctionReturning: 'evaluate': result 2: boolean expected, got string");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(ResultTypeMismatchTest, MissingStrictTrailingResult) {
	run("function short() return 1 end");
	EXPECT_EQ((lua.executeFunctionReturning<std::tuple<int, std::string>>("short")), std::nullopt);
	EXPECT_EQ(lastMessage(), "executeFunctionReturning: 'short': result 2: string expected, got nil");
}

TEST_F(ResultTypeMismatchTest, MatchingResultsReportNothing) {
	run("function f() return 1, nil end");
	auto r = lua.executeFunctionReturning<std::tuple<int, std::optional<std::string>>>("f");
	ASSERT_TRUE(r.has_value());
	EXPECT_TRUE(log.entries().empty());
}

TEST_F(ResultTypeMismatchTest, ReferenceCall) {
	run("function f() return {} end");
	LuaRef f = lua.variables.ref("f");
	EXPECT_EQ(lua.executeFunctionReturning<int>(f), std::nullopt);
	EXPECT_EQ(lastMessage(), "executeFunctionReturning: reference: result 1: number expected, got table");
}

TEST_F(ResultTypeMismatchTest, ArgsArrayCall) {
	run("function f(a, b) return tostring(a + b) end");
	const int args[] = {1, 2};
	EXPECT_EQ(lua.executeFunctionWithArgsArrayReturning<int>("f", args, 2), std::nullopt);
	EXPECT_EQ(lastMessage(),
	          "executeFunctionWithArgsArrayReturning: 'f': result 1: number expected, got string");
}

TEST_F(ResultTypeMismatchTest, BoundClassNamesTheClass) {
	Metatable<Widget>::registerMetatable(lua);
	run("function f() return 'not a widget' end");
	EXPECT_EQ(lua.executeFunctionReturning<Widget*>("f"), std::nullopt);
	EXPECT_EQ(lastStatus(), Status::ResultTypeMismatch);
	EXPECT_NE(lastMessage().find("result 1:"), std::string::npos) << lastMessage();
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(ResultTypeMismatchTest, ThrowingHandlerLeavesTheStackClean) {
	lua.diagnostics.installErrorHandler<ThrowHandler>();
	run("function f() return 1, 'x' end");
	using Pair = std::tuple<int, int>;
	EXPECT_THROW((void)lua.executeFunctionReturning<Pair>("f"), LuaException);
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_THROW((void)lua.executeFunctionReturning<bool>("f"), LuaException);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
