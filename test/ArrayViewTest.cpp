#include <gtest/gtest.h>

#include <luacpp/State.hpp>
#include <luacpp/Bind.hpp>
#include <luacpp/ArrayView.hpp>

#include "TestSupport.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Lua::ArrayView<T>: zero-copy, read-only view of a C++ buffer.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

struct ArrayViewTest : ::testing::Test {
	State lua{State::LibBase | State::LibTable};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }
};

TEST_F(ArrayViewTest, IndexLengthAndIpairs) {
	run(R"(
		function analyze(c)
			n = #c
			first, last, outside, zero = c[1], c[#c], c[#c + 1], c[0]
			sum = 0
			for i, y in ipairs(c) do sum = sum + y end
			byFloat = c[2.0]
			byString = c["2"]
		end
	)");
	const std::vector<double> curve{1.5, 2.5, 3.0, 4.0};
	ASSERT_EQ(lua.executeFunction("analyze", ArrayView<double>(curve)), Status::Ok) << lastMessage(log);
	EXPECT_EQ(readVar<int>(lua, "n"), 4);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "first"), 1.5);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "last"), 4.0);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "sum"), 11.0);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "byFloat"), 2.5);
	run("assert(outside == nil and zero == nil and byString == nil)");
}

TEST_F(ArrayViewTest, ReadsTheBufferWithoutCopying) {
	run("function at(c, i) return c[i] end");
	std::vector<int> data{1, 2, 3};
	ArrayView<int> view(data);
	data[1] = 42; // same buffer: the view sees the change
	EXPECT_EQ(lua.executeFunctionReturning<int>("at", view, 2), 42);
}

TEST_F(ArrayViewTest, ElementTypes) {
	run("function at(c, i) v = c[i] end");
	const std::array<float, 2> floats{0.5f, 1.25f};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<float>(floats), 2), Status::Ok);
	EXPECT_FLOAT_EQ(readVar<float>(lua, "v"), 1.25f);

	const std::uint8_t bytes[] = {7, 255};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<std::uint8_t>(bytes), 2), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "v"), 255);

	const std::int64_t big[] = {-1, 1LL << 40};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<std::int64_t>(big, 2), 2), Status::Ok);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), 1LL << 40);
}

TEST_F(ArrayViewTest, IsReadOnly) {
	run("function write(c) c[1] = 0 end");
	const std::vector<double> curve{1.0};
	EXPECT_EQ(lua.executeFunction("write", ArrayView<double>(curve)), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("read-only"), std::string::npos);
	EXPECT_DOUBLE_EQ(curve[0], 1.0);
}

TEST_F(ArrayViewTest, InvalidAfterTheCall) {
	run(R"(
		function keep(c) kept = c end
		function len() return #kept end
		function at() return kept[1] end
	)");
	{
		const std::vector<double> curve{1.0, 2.0};
		ASSERT_EQ(lua.executeFunction("keep", ArrayView<double>(curve)), Status::Ok);
	} // the buffer is gone; Lua still holds the view
	EXPECT_EQ(lua.executeFunction("len"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("ArrayView was destroyed"), std::string::npos);
	EXPECT_EQ(lua.executeFunction("at"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("for _ in ipairs(kept) do end"), Status::RuntimeError);
}

TEST_F(ArrayViewTest, NamedViewStaysValidWhileItLives) {
	const std::vector<double> curve{3.0, 4.0};
	{
		ArrayView<double> view(curve);
		lua.variables.write("c", view);
		run("a = c[2]");
		EXPECT_DOUBLE_EQ(readVar<double>(lua, "a"), 4.0);
	}
	EXPECT_EQ(lua.loadAndExecuteScript("b = c[2]"), Status::RuntimeError);
}

TEST_F(ArrayViewTest, EmptyView) {
	run("function count(c) n = #c for _ in ipairs(c) do n = n + 100 end end");
	const std::vector<double> none;
	ASSERT_EQ(lua.executeFunction("count", ArrayView<double>(none)), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "n"), 0);
}

TEST_F(ArrayViewTest, MetamethodsRejectOtherValues) {
	const std::vector<double> curve{1.0};
	ArrayView<double> view(curve);
	lua.variables.write("c", view);
	run(R"(
		local mt = getmetatable(c)
		ok = pcall(mt.__len, {})
		ok2 = pcall(mt.__index, 42, 1)
	)");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_FALSE(readVar<bool>(lua, "ok2"));
}

struct Recorder {
	std::vector<double> samples{0.1, 0.2, 0.3};
	ArrayView<double> view{samples};
	ArrayView<double> getView() const { return view; }
};

TEST_F(ArrayViewTest, ReturnedFromABoundMethod) {
	Metatable<Recorder>::registerMetatable(lua);
	lua.binding.method<Recorder, &Recorder::getView>("samples");
	Recorder recorder;
	lua.variables.write("rec", std::ref(recorder));
	run("s = rec:samples() n = #s x = s[3]");
	EXPECT_EQ(readVar<int>(lua, "n"), 3);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "x"), 0.3);
}

} // namespace
} // namespace Lua
