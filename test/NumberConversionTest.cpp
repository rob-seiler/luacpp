#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Generic.hpp>

#include "TestSupport.hpp"

#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>

// Integer / float subtypes and checked number and string conversion:
// integers only from exact integer values in range, floats only within the
// target's range, no string <-> number coercion.

namespace {

struct Gauge {
	int count = 0;
	float level = 0;
};

int asInt(int v) { return v; }
int asInt8(std::int8_t v) { return v; }
int asUint8(std::uint8_t v) { return v; }
std::uint64_t asUint64(std::uint64_t v) { return v; }
double asFloat(float v) { return v; }
double asDouble(double v) { return v; }
bool negate(bool v) { return !v; }
std::size_t textLength(const std::string& s) { return s.size(); }
std::uint64_t uint64Max() { return std::numeric_limits<std::uint64_t>::max(); }

} // namespace

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

class NumberConversionTest : public ::testing::Test {
protected:
	State lua{State::LibBase | State::LibMath};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void SetUp() override {
		Metatable<Gauge>::registerMetatable(lua);
		lua.binding.constructor<Gauge>("Gauge");
		lua.binding.property<Gauge, &Gauge::count>("count");
		lua.binding.property<Gauge, &Gauge::level>("level");
		ASSERT_EQ(lua.loadAndExecuteScript("F = {}"), Status::Ok);
		lua.binding.staticFunction<&asInt>("F", "int");
		lua.binding.staticFunction<&asInt8>("F", "int8");
		lua.binding.staticFunction<&asUint8>("F", "uint8");
		lua.binding.staticFunction<&asUint64>("F", "uint64");
		lua.binding.staticFunction<&asFloat>("F", "float");
		lua.binding.staticFunction<&asDouble>("F", "double");
		lua.binding.staticFunction<&negate>("F", "negate");
		lua.binding.staticFunction<&textLength>("F", "len");
		lua.binding.staticFunction<&uint64Max>("F", "uint64Max");
	}

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }

	// The script must fail with a message containing @p text.
	void fails(const char* src, const char* text) {
		EXPECT_EQ(lua.loadAndExecuteScript(src), Status::RuntimeError) << src;
		EXPECT_NE(lastMessage(log).find(text), std::string::npos) << src << ": " << lastMessage(log);
	}
};

TEST_F(NumberConversionTest, IntegerParameters) {
	run(R"(
		assert(F.int(2) == 2 and F.int(2.0) == 2 and F.int(-7) == -7)
		assert(F.int8(-128) == -128 and F.uint8(255) == 255)
	)");
	fails("F.int(2.5)", "number has no integer representation");
	fails("F.int('2')", "number expected, got string");
	fails("F.int(true)", "number expected, got boolean");
	fails("F.int()", "number expected, got no value");
	fails("F.int(2^31)", "out of range");
	fails("F.int8(300)", "value 300 out of range (-128..127)");
	fails("F.uint8(-1)", "out of range (0..255)");
}

TEST_F(NumberConversionTest, Uint64WrapsLikeItsPush) {
	// uint64_t values above INT64_MAX travel as negative Lua integers, both ways.
	run("m = F.uint64Max(); back = F.uint64(m); viaMinusOne = F.uint64(-1)");
	EXPECT_EQ(readVar<std::int64_t>(lua, "m"), -1);
	EXPECT_EQ(readVar<std::uint64_t>(lua, "back"), std::numeric_limits<std::uint64_t>::max());
	EXPECT_EQ(readVar<std::uint64_t>(lua, "viaMinusOne"), std::numeric_limits<std::uint64_t>::max());
}

TEST_F(NumberConversionTest, FloatParameters) {
	run(R"(
		assert(F.float(2) == 2 and F.float(0.5) == 0.5)
		assert(F.double(1e300) == 1e300)
		assert(F.float(math.huge) == math.huge)   -- inf converts
		local nan = F.float(0/0); assert(nan ~= nan)
	)");
	fails("F.float(1e300)", "out of range");
	fails("F.double('1')", "number expected, got string");
}

TEST_F(NumberConversionTest, StringParameters) {
	run("assert(F.len('abc') == 3 and F.len('a\\0b') == 3)");
	fails("F.len({})", "string expected, got table");
	fails("F.len(42)", "string expected, got number");
	fails("F.len()", "string expected, got no value");
}

TEST_F(NumberConversionTest, BooleanParametersAreStrict) {
	// Like numbers and strings: no Lua truthiness (0 and '' are not booleans).
	run("assert(F.negate(true) == false and F.negate(false) == true)");
	fails("F.negate(0)", "boolean expected, got number");
	fails("F.negate('')", "boolean expected, got string");
	fails("F.negate(nil)", "boolean expected, got nil");
	fails("F.negate()", "boolean expected, got no value");
}

TEST_F(NumberConversionTest, BooleanGetAndTryGetAgree) {
	run("t = 0; f = false; n = nil");
	EXPECT_EQ(lua.variables.read<bool>("t"), std::nullopt);
	EXPECT_EQ(lua.variables.read<bool>("f"), std::optional<bool>(false));
	EXPECT_EQ(lua.variables.read<bool>("n"), std::nullopt);
}

TEST_F(NumberConversionTest, PropertySetters) {
	run("g = Gauge(); g.count = 3; g.count = 4.0; g.level = 0.25");
	fails("g.count = 4.5", "number has no integer representation");
	fails("g.level = 'high'", "number expected, got string");
	run("assert(g.count == 4 and g.level == 0.25)");
}

TEST_F(NumberConversionTest, NativeFunctionArguments) {
	lua.registerNativeFunction("half", [](lua_State* lvm) -> int {
		State L(lvm);
		return L.setReturnValue(L.getArgument<int>(1) / 2);
	});
	run("assert(half(8) == 4 and half(8.0) == 4)");
	fails("half(8.5)", "number has no integer representation");
}

TEST_F(NumberConversionTest, PushKeepsTheSubtype) {
	run("function types(a, b, c) return math.type(a) .. ' ' .. math.type(b) .. ' ' .. math.type(c) end");
	EXPECT_EQ(lua.executeFunctionReturning<std::string>("types", 3, 3.0, 3.0f), "integer float float");
	run("assert(math.type(F.int(3)) == 'integer' and math.type(F.double(3)) == 'float')");
}

TEST_F(NumberConversionTest, HostReadsReturnNulloptInsteadOfConverting) {
	run("i = 2; f = 2.0; half = 2.5; big = 300; huge = 1e300; s = '2'");
	EXPECT_EQ(lua.variables.read<int>("i"), 2);
	EXPECT_EQ(lua.variables.read<int>("f"), 2);
	EXPECT_EQ(lua.variables.read<int>("half"), std::nullopt);
	EXPECT_EQ(lua.variables.read<std::int8_t>("big"), std::nullopt);
	EXPECT_EQ(lua.variables.read<int>("big"), 300);
	EXPECT_EQ(lua.variables.read<double>("i"), 2.0);
	EXPECT_EQ(lua.variables.read<float>("huge"), std::nullopt);
	EXPECT_EQ(lua.variables.read<double>("huge"), 1e300);
	EXPECT_EQ(lua.variables.read<int>("s"), std::nullopt);

	run("function f() return 2.5 end");
	EXPECT_EQ(lua.executeFunctionReturning<int>("f"), std::nullopt);
	EXPECT_EQ(lua.executeFunctionReturning<double>("f"), 2.5);
	EXPECT_EQ(lua.getStackSize(), 0);

	run("function whole() return 2.0 end; function zero() return -0.0 end; function str() return '2' end");
	EXPECT_EQ(lua.executeFunctionReturning<int>("whole"), 2);
	EXPECT_EQ(lua.executeFunctionReturning<int>("zero"), 0);
	EXPECT_EQ(lua.executeFunctionReturning<int>("str"), std::nullopt);
	EXPECT_EQ(lua.executeFunctionReturning<std::uint8_t>("whole"), 2);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(NumberConversionTest, TableReadsCheckTheSubtype) {
	run("t = { a = 1, b = 2.5, c = 3.0 }");
	lua.variables.withTableDo("t", [](Table& table) {
		int a = 0, b = 0, c = 0;
		EXPECT_TRUE(table.readValue<int>("a", a));
		EXPECT_FALSE(table.readValue<int>("b", b)); // no silent 0
		EXPECT_TRUE(table.readValue<int>("c", c));
		EXPECT_EQ(a, 1);
		EXPECT_EQ(c, 3);
	}, false);
	EXPECT_THROW(((void)lua.variables.readTable<std::string, int>("t")), TypeMismatchException);
	const auto ints = lua.variables.readTableIfMatching<std::string, int>("t");
	EXPECT_EQ(ints, (std::map<std::string, int>{{"a", 1}, {"c", 3}}));
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(NumberConversionTest, GenericKeepsTheSubtype) {
	run("t = { i = 2, f = 2.0, h = 2.5, s = 'a\\0b' }");
	const auto map = lua.variables.readTableGeneric("t");
	const Generic& i = map.at(Generic("i"));
	const Generic& f = map.at(Generic("f"));
	const Generic& h = map.at(Generic("h"));
	EXPECT_TRUE(i.isInteger());
	EXPECT_TRUE(f.isDouble());
	EXPECT_EQ(i.toString(), "2");
	EXPECT_EQ(f.toString(), "2.0");
	EXPECT_EQ(h.toString(), "2.5");
	EXPECT_EQ(map.at(Generic("s")).get<std::string>(), std::string("a\0b", 3));

	// get converts between the subtypes when the value fits.
	EXPECT_EQ(i.get<double>(), 2.0);
	EXPECT_EQ(f.get<int>(), 2);
	EXPECT_THROW((void)h.get<int>(), std::out_of_range);
	EXPECT_THROW((void)Generic(300).get<std::int8_t>(), std::out_of_range);
	EXPECT_THROW((void)Generic(1e300).get<float>(), std::out_of_range);
	EXPECT_THROW((void)Generic("x").get<int>(), std::bad_variant_access);

	// Equal across subtypes, as in Lua; ordering is exact for large integers.
	EXPECT_TRUE(Generic(2) == Generic(2.0));
	EXPECT_FALSE(Generic(2) < Generic(2.0));
	EXPECT_FALSE(Generic(2.0) < Generic(2));
	const std::int64_t big = (std::int64_t{1} << 53) + 1; // not representable as double
	EXPECT_TRUE(Generic(static_cast<double>(big - 1)) < Generic(big));
	EXPECT_FALSE(Generic(big) == Generic(static_cast<double>(big)));

	// nan: unequal to itself (as in Lua), ordered after every number.
	const Generic nan(std::numeric_limits<double>::quiet_NaN());
	EXPECT_FALSE(nan == nan);
	EXPECT_TRUE(Generic(1) < nan);
	EXPECT_TRUE(Generic(1e300) < nan);
	EXPECT_FALSE(nan < Generic(1));
	EXPECT_FALSE(nan < nan);

	// Pushing keeps the subtype and the full string.
	lua.variables.withTableDo("out", [&](Table& table) {
		table.writeGeneric({{Generic("f"), f}, {Generic("i"), i}, {Generic("s"), map.at(Generic("s"))}});
	}, true);
	run("assert(math.type(out.f) == 'float' and math.type(out.i) == 'integer' and #out.s == 3)");
}

} // namespace
} // namespace Lua
