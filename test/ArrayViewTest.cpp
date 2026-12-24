#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/ArrayView.hpp>

#include "TestSupport.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Lua::ArrayView<T>: zero-copy view of a C++ buffer, read-only for const T.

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
	ASSERT_EQ(lua.executeFunction("analyze", ArrayView<const double>(curve)), Status::Ok) << lastMessage(log);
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
	ArrayView<const int> view(data);
	data[1] = 42; // same buffer: the view sees the change
	EXPECT_EQ(lua.executeFunctionReturning<int>("at", view, 2), 42);
}

TEST_F(ArrayViewTest, ElementTypes) {
	run("function at(c, i) v = c[i] end");
	const std::array<float, 2> floats{0.5f, 1.25f};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<const float>(floats), 2), Status::Ok);
	EXPECT_FLOAT_EQ(readVar<float>(lua, "v"), 1.25f);

	const std::uint8_t bytes[] = {7, 255};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<const std::uint8_t>(bytes), 2), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "v"), 255);

	const std::int64_t big[] = {-1, 1LL << 40};
	ASSERT_EQ(lua.executeFunction("at", ArrayView<const std::int64_t>(big, 2), 2), Status::Ok);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), 1LL << 40);
}

TEST_F(ArrayViewTest, IsReadOnly) {
	run("function write(c) c[1] = 0 end");
	const std::vector<double> curve{1.0};
	EXPECT_EQ(lua.executeFunction("write", ArrayView<const double>(curve)), Status::RuntimeError);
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
		ASSERT_EQ(lua.executeFunction("keep", ArrayView<const double>(curve)), Status::Ok);
	} // the buffer is gone; Lua still holds the view
	EXPECT_EQ(lua.executeFunction("len"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("array view is no longer available"), std::string::npos);
	EXPECT_EQ(lua.executeFunction("at"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("for _ in ipairs(kept) do end"), Status::RuntimeError);
}

TEST_F(ArrayViewTest, NamedViewStaysValidWhileItLives) {
	const std::vector<double> curve{3.0, 4.0};
	{
		ArrayView<const double> view(curve);
		lua.variables.write("c", view);
		run("a = c[2]");
		EXPECT_DOUBLE_EQ(readVar<double>(lua, "a"), 4.0);
	}
	EXPECT_EQ(lua.loadAndExecuteScript("b = c[2]"), Status::RuntimeError);
}

TEST_F(ArrayViewTest, EmptyView) {
	run("function count(c) n = #c for _ in ipairs(c) do n = n + 100 end end");
	const std::vector<double> none;
	ASSERT_EQ(lua.executeFunction("count", ArrayView<const double>(none)), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "n"), 0);
}

TEST_F(ArrayViewTest, MetatableIsHidden) {
	const std::vector<double> curve{1.0};
	ArrayView<const double> view(curve);
	lua.variables.write("c", view);
	run(R"(
		hidden = getmetatable(c) == false
		replaced = pcall(setmetatable, c, {})
	)");
	EXPECT_TRUE(readVar<bool>(lua, "hidden"));
	EXPECT_FALSE(readVar<bool>(lua, "replaced"));
}

TEST_F(ArrayViewTest, MetamethodsRejectMisuse) {
	lua.openLibrary(State::LibDebug); // reaches the hidden metatable
	const std::vector<double> curve{1.0, 2.0};
	ArrayView<const double> view(curve);
	lua.variables.write("c", view);
	run(R"(
		local mt = debug.getmetatable(c)
		lenOther = pcall(mt.__len, {})
		indexOther = pcall(mt.__index, 42, 1)
		mt.__gc({})                -- another value: ignored
		mt.__gc(c); mt.__gc(c)     -- not the finalizer: ignored
		afterGc = c[1]
	)");
	EXPECT_FALSE(readVar<bool>(lua, "lenOther"));
	EXPECT_FALSE(readVar<bool>(lua, "indexOther"));
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "afterGc"), 1.0);
	run("c = nil collectgarbage() collectgarbage()"); // the real __gc
}

TEST_F(ArrayViewTest, FloatWriteOutOfRange) {
	run("function set(c, v) c[1] = v end");
	float values[] = {0.0f};
	EXPECT_EQ(lua.executeFunction("set", ArrayView<float>(values), 1e300), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("out of range"), std::string::npos);
	EXPECT_EQ(lua.executeFunction("set", ArrayView<float>(values), 1.5), Status::Ok);
	EXPECT_FLOAT_EQ(values[0], 1.5f);
	EXPECT_EQ(lua.executeFunction("set", ArrayView<float>(values), std::numeric_limits<double>::infinity()), Status::Ok); // inf fits
}

// ---- const correctness ----------------------------------------------------

static_assert(std::is_constructible_v<ArrayView<const double>, std::vector<double>&>);
static_assert(std::is_constructible_v<ArrayView<const double>, const std::vector<double>&>);
static_assert(std::is_constructible_v<ArrayView<double>, std::vector<double>&>);
static_assert(!std::is_constructible_v<ArrayView<double>, const std::vector<double>&>);
static_assert(!std::is_constructible_v<ArrayView<int>, std::vector<double>&>);
static_assert(std::is_constructible_v<ArrayView<const double>, ArrayView<double>>);
static_assert(!std::is_constructible_v<ArrayView<double>, ArrayView<const double>>);

// ---- writable views ---------------------------------------------------------

TEST_F(ArrayViewTest, WritesReachTheBuffer) {
	run(R"(
		function normalize(c)
			local max = 0
			for _, y in ipairs(c) do if y > max then max = y end end
			for i = 1, #c do c[i] = c[i] / max end
		end
	)");
	std::vector<double> curve{1.0, 4.0, 2.0};
	ASSERT_EQ(lua.executeFunction("normalize", ArrayView<double>(curve)), Status::Ok) << lastMessage(log);
	EXPECT_DOUBLE_EQ(curve[0], 0.25);
	EXPECT_DOUBLE_EQ(curve[1], 1.0);
	EXPECT_DOUBLE_EQ(curve[2], 0.5);
}

// uint64_t elements of 2^63 and more read as negative integers (as Stack
// pushes them) and must write back unchanged (#76).
TEST_F(ArrayViewTest, Uint64ElementsRoundTrip) {
	run("function copy(c) for i = 1, #c do c[i] = c[i] end end "
	    "function setneg(c) c[1] = -1 end");
	std::uint64_t values[] = {std::numeric_limits<std::uint64_t>::max(), std::uint64_t{1} << 63, 7};
	ASSERT_EQ(lua.executeFunction("copy", ArrayView<std::uint64_t>(values)), Status::Ok) << lastMessage(log);
	EXPECT_EQ(values[0], std::numeric_limits<std::uint64_t>::max());
	EXPECT_EQ(values[1], std::uint64_t{1} << 63);
	EXPECT_EQ(values[2], 7u);
	ASSERT_EQ(lua.executeFunction("setneg", ArrayView<std::uint64_t>(values)), Status::Ok) << lastMessage(log);
	EXPECT_EQ(values[0], std::numeric_limits<std::uint64_t>::max());
}

TEST_F(ArrayViewTest, WriteChecksIndexAndValue) {
	run("function set(c, i, v) c[i] = v end");
	std::uint8_t bytes[] = {1, 2};
	std::int32_t ints[] = {0};
	bool flags[] = {false};
	auto fails = [&](auto view, auto key, auto value, const char* text) {
		EXPECT_EQ(lua.executeFunction("set", view, key, value), Status::RuntimeError) << text;
		EXPECT_NE(lastMessage(log).find(text), std::string::npos) << lastMessage(log);
	};
	fails(ArrayView<std::uint8_t>(bytes), 3, 1, "out of range (1..2)");
	fails(ArrayView<std::uint8_t>(bytes), 0, 1, "out of range");
	fails(ArrayView<std::uint8_t>(bytes), "x", 1, "out of range");
	fails(ArrayView<std::uint8_t>(bytes), 1, 300, "300 out of range (0..255)");
	fails(ArrayView<std::uint8_t>(bytes), 1, -1, "out of range");
	fails(ArrayView<std::int32_t>(ints), 1, 2.5, "must be an integer");
	fails(ArrayView<std::int32_t>(ints), 1, "7", "must be a number, got string");
	fails(ArrayView<bool>(flags), 1, 1, "must be a boolean, got number");
	EXPECT_EQ(bytes[0], 1);
	EXPECT_EQ(ints[0], 0);

	ASSERT_EQ(lua.executeFunction("set", ArrayView<std::uint8_t>(bytes), 2, 255), Status::Ok);
	ASSERT_EQ(lua.executeFunction("set", ArrayView<std::int32_t>(ints), 1, 3.0), Status::Ok);
	ASSERT_EQ(lua.executeFunction("set", ArrayView<bool>(flags), 1, true), Status::Ok);
	EXPECT_EQ(bytes[1], 255);
	EXPECT_EQ(ints[0], 3);
	EXPECT_TRUE(flags[0]);
}

TEST_F(ArrayViewTest, ReadOnlyConversionSharesTheLifetime) {
	run("function keep(c) kept = c end function at() return kept[1] end");
	std::vector<double> curve{5.0};
	{
		ArrayView<double> writable(curve);
		ArrayView<const double> readOnly = writable;
		ASSERT_EQ(lua.executeFunction("keep", readOnly), Status::Ok);
		EXPECT_EQ(lua.executeFunctionReturning<double>("at"), 5.0);
		EXPECT_EQ(lua.loadAndExecuteScript("kept[1] = 1"), Status::RuntimeError);
	}
	EXPECT_EQ(lua.executeFunction("at"), Status::RuntimeError);
}

struct Recorder {
	std::vector<double> samples{0.1, 0.2, 0.3};
	ArrayView<const double> view{samples};
	ArrayView<const double> getView() const { return view; }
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

// AnyArrayView: element type from a runtime tag.

TEST_F(ArrayViewTest, AnyViewReadsEveryElementType) {
	run("function at(c, i) v = c[i] n = #c end");
	auto at = [&](const AnyArrayView& view, int i) {
		ASSERT_EQ(lua.executeFunction("at", view, i), Status::Ok) << lastMessage(log);
	};
	const std::int8_t i8[] = {1, -128};
	at(AnyArrayView(i8, 2, ElementType::Int8), 2);
	EXPECT_EQ(readVar<int>(lua, "v"), -128);
	EXPECT_EQ(readVar<int>(lua, "n"), 2);
	const std::uint8_t u8[] = {255};
	at(AnyArrayView(u8, 1, ElementType::UInt8), 1);
	EXPECT_EQ(readVar<int>(lua, "v"), 255);
	const std::int16_t i16[] = {-30000};
	at(AnyArrayView(i16, 1, ElementType::Int16), 1);
	EXPECT_EQ(readVar<int>(lua, "v"), -30000);
	const std::uint16_t u16[] = {65535};
	at(AnyArrayView(u16, 1, ElementType::UInt16), 1);
	EXPECT_EQ(readVar<int>(lua, "v"), 65535);
	const std::int32_t i32[] = {-2000000000};
	at(AnyArrayView(i32, 1, ElementType::Int32), 1);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), -2000000000);
	const std::uint32_t u32[] = {4000000000u};
	at(AnyArrayView(u32, 1, ElementType::UInt32), 1);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), 4000000000LL);
	const std::int64_t i64[] = {-(1LL << 40)};
	at(AnyArrayView(i64, 1, ElementType::Int64), 1);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), -(1LL << 40));
	const std::uint64_t u64[] = {1ULL << 40};
	at(AnyArrayView(u64, 1, ElementType::UInt64), 1);
	EXPECT_EQ(readVar<std::int64_t>(lua, "v"), 1LL << 40);
	const float f[] = {0.5f};
	at(AnyArrayView(f, 1, ElementType::Float), 1);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "v"), 0.5);
	const double d[] = {2.25};
	at(AnyArrayView(d, 1, ElementType::Double), 1);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "v"), 2.25);
	const bool b[] = {true};
	at(AnyArrayView(b, 1, ElementType::Bool), 1);
	run("assert(v == true)");
}

TEST_F(ArrayViewTest, AnyViewIsReadOnly) {
	run("function write(c) c[1] = 0 end");
	std::vector<double> curve{1.0};
	EXPECT_EQ(lua.executeFunction("write", AnyArrayView(ArrayView<double>(curve))), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("read-only"), std::string::npos);
	EXPECT_EQ(lua.executeFunction("write", AnyArrayView(curve.data(), 1, ElementType::Double)),
	          Status::RuntimeError);
	EXPECT_DOUBLE_EQ(curve[0], 1.0);
}

TEST_F(ArrayViewTest, AnyViewFromArrayViewSharesTheLifetime) {
	run("function keep(c) kept = c end function at() return kept[1] end");
	const std::vector<std::int16_t> samples{7};
	{
		ArrayView<const std::int16_t> typed(samples);
		AnyArrayView any = typed;
		EXPECT_EQ(any.type(), ElementType::Int16);
		EXPECT_EQ(any.size(), 1u);
		EXPECT_EQ(any.data(), samples.data());
		ASSERT_EQ(lua.executeFunction("keep", any), Status::Ok);
		EXPECT_EQ(lua.executeFunctionReturning<int>("at"), 7);
	}
	EXPECT_EQ(lua.executeFunction("at"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("array view is no longer available"), std::string::npos);
}

TEST_F(ArrayViewTest, AnyViewTagsByteAndPlatformTypes) {
	EXPECT_EQ(AnyArrayView(ArrayView<const unsigned char>(nullptr, 0)).type(), ElementType::UInt8);
	EXPECT_EQ(AnyArrayView(ArrayView<const long long>(nullptr, 0)).type(), ElementType::Int64);
	EXPECT_EQ(AnyArrayView(ArrayView<const bool>(nullptr, 0)).type(), ElementType::Bool);
}

TEST_F(ArrayViewTest, AnyViewRejectsAnUnknownTag) {
	const double d[] = {1.0};
	EXPECT_THROW(AnyArrayView(d, 1, static_cast<ElementType>(99)), std::invalid_argument);
}

TEST_F(ArrayViewTest, BoolBufferReadAsUint8GivesNumbers) {
	run("function at(c) v = c[1] end");
	const bool flags[] = {true};
	ASSERT_EQ(lua.executeFunction("at", AnyArrayView(flags, 1, ElementType::UInt8)), Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "v"), 1);
}

// The error message converts the index with __tostring, which can drop the
// last C++ copy of the view: its size must not be read after that.
TEST_F(ArrayViewTest, IndexConversionMayDropTheView) {
	std::array<int, 3> data{1, 2, 3};
	auto view = std::make_unique<ArrayView<int>>(data.data(), data.size());
	lua.variables.write("v", *view);
	lua.registerMethod("drop", [&view](State&) {
		view.reset();
		return 0;
	});
	run(R"(
		local key = setmetatable({}, {__tostring = function() drop() return "odd" end})
		ok, message = pcall(function() v[key] = 1 end)
	)");
	EXPECT_EQ(view, nullptr);
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "message").find("index odd out of range (1..3)"),
	          std::string::npos) << readVar<std::string>(lua, "message");
}

} // namespace
} // namespace Lua
