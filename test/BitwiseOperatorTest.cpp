#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <cstdint>
#include <string>

// Auto-detected bitwise metamethods (__band/__bor/__bxor/__shl/__shr/__bnot).

namespace Lua {
namespace {

struct Flags {
	std::uint32_t bits = 0;
	Flags() = default;
	explicit Flags(std::uint32_t b) : bits(b) {}
	std::uint32_t get() const { return bits; }

	Flags operator&(const Flags& o) const { return Flags(bits & o.bits); }
	Flags operator|(const Flags& o) const { return Flags(bits | o.bits); }
	Flags operator^(const Flags& o) const { return Flags(bits ^ o.bits); }
	Flags operator~() const { return Flags(~bits); }
	Flags operator<<(std::int64_t n) const { return Flags(bits << n); }
	Flags operator>>(std::int64_t n) const { return Flags(bits >> n); }
	// Mixed operands: Flags & integer, integer | Flags.
	std::int64_t operator&(std::int64_t mask) const { return bits & mask; }
	friend Flags operator|(std::int64_t lhs, const Flags& f) {
		return Flags(static_cast<std::uint32_t>(lhs) | f.bits);
	}
};

// Narrow integral parameters: the int64_t operand must not be truncated.
struct NarrowFlags {
	std::uint32_t bits = 0;
	NarrowFlags() = default;
	explicit NarrowFlags(std::uint32_t b) : bits(b) {}
	std::uint32_t get() const { return bits; }
	NarrowFlags operator<<(int n) const { return NarrowFlags(bits << n); }
	NarrowFlags operator&(std::uint32_t mask) const { return NarrowFlags(bits & mask); }
	friend NarrowFlags operator|(int lhs, const NarrowFlags& f) {
		return NarrowFlags(static_cast<std::uint32_t>(lhs) | f.bits);
	}
};

struct Plain { int v = 0; }; // no operators: no metamethods

class BitwiseOperatorTest : public ::testing::Test {
protected:
	static void bind(State& lua) {
		Metatable<Flags>::registerMetatable(lua);
		lua.binding.constructor<Flags, std::uint32_t>("Flags");
		lua.binding.method<Flags, &Flags::get>("get");
	}
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
};

TEST_F(BitwiseOperatorTest, ClassOperandsDispatchToCppOperators) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		a, b = Flags(12), Flags(10)
		band = (a & b):get()
		bor  = (a | b):get()
		bxor = (a ~ b):get()
		bnot = (~a):get()
		shl  = (a << 2):get()
		shr  = (a >> 2):get()
	)");
	EXPECT_EQ(readVar<std::int64_t>(lua, "band"), 8);
	EXPECT_EQ(readVar<std::int64_t>(lua, "bor"), 14);
	EXPECT_EQ(readVar<std::int64_t>(lua, "bxor"), 6);
	EXPECT_EQ(readVar<std::int64_t>(lua, "bnot"), static_cast<std::uint32_t>(~12u));
	EXPECT_EQ(readVar<std::int64_t>(lua, "shl"), 48);
	EXPECT_EQ(readVar<std::int64_t>(lua, "shr"), 3);
}

TEST_F(BitwiseOperatorTest, MixedIntegerOperands) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		a = Flags(12)
		masked = a & 4            -- Flags & integer -> integer
		widened = (1 | a):get()   -- integer | Flags -> Flags
		fromFloat = a & 4.0       -- float with exact integer value converts
	)");
	EXPECT_EQ(readVar<std::int64_t>(lua, "masked"), 4);
	EXPECT_EQ(readVar<std::int64_t>(lua, "widened"), 13);
	EXPECT_EQ(readVar<std::int64_t>(lua, "fromFloat"), 4);
}

TEST_F(BitwiseOperatorTest, ErrorsForUnsupportedOperands) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		a = Flags(12)
		ok1, e1 = pcall(function() return a & 1.5 end)
		ok2, e2 = pcall(function() return 1 & a end)   -- no integer & Flags
	)");
	EXPECT_FALSE(readVar<bool>(lua, "ok1"));
	EXPECT_NE(readVar<std::string>(lua, "e1").find("no integer representation"), std::string::npos);
	EXPECT_FALSE(readVar<bool>(lua, "ok2"));
	EXPECT_NE(readVar<std::string>(lua, "e2").find("operator&"), std::string::npos);
}

// An operand outside the operator's integral parameter type raises instead of
// being narrowed (0x100000001 would otherwise shift by 1).
TEST_F(BitwiseOperatorTest, NarrowIntegralParameterIsRangeChecked) {
	State lua(State::LibBase);
	Metatable<NarrowFlags>::registerMetatable(lua);
	lua.binding.constructor<NarrowFlags, std::uint32_t>("NarrowFlags");
	lua.binding.method<NarrowFlags, &NarrowFlags::get>("get");
	run(lua, R"(
		a = NarrowFlags(3)
		shl = (a << 2):get()
		band = (a & 1):get()
		bor = (4 | a):get()
		ok1, e1 = pcall(function() return a << 0x100000001 end)
		ok2 = pcall(function() return a & -1 end)          -- negative into uint32_t
		ok3 = pcall(function() return a & 0x100000000 end)
		ok4 = pcall(function() return 0x100000004 | a end)
	)");
	EXPECT_EQ(readVar<std::int64_t>(lua, "shl"), 12);
	EXPECT_EQ(readVar<std::int64_t>(lua, "band"), 1);
	EXPECT_EQ(readVar<std::int64_t>(lua, "bor"), 7);
	EXPECT_FALSE(readVar<bool>(lua, "ok1"));
	EXPECT_NE(readVar<std::string>(lua, "e1").find("no integer representation"), std::string::npos);
	EXPECT_FALSE(readVar<bool>(lua, "ok2"));
	EXPECT_FALSE(readVar<bool>(lua, "ok3"));
	EXPECT_FALSE(readVar<bool>(lua, "ok4"));
}

TEST_F(BitwiseOperatorTest, TypesWithoutOperatorsGetNoMetamethods) {
	State lua(State::LibBase | State::LibDebug);
	Metatable<Plain>::registerMetatable(lua);
	lua.binding.constructor<Plain>("Plain");
	run(lua, R"(
		mt = debug.getmetatable(Plain())
		none = mt.__band == nil and mt.__bor == nil and mt.__bxor == nil
		   and mt.__shl == nil and mt.__shr == nil and mt.__bnot == nil
	)");
	EXPECT_TRUE(readVar<bool>(lua, "none"));
}

// Arithmetic operator taking only an integral scalar: a float operand must not
// be truncated silently (issue #62).
struct IntScaled {
	int v = 0;
	IntScaled() = default;
	explicit IntScaled(int x) : v(x) {}
	int get() const { return v; }
	IntScaled operator*(int k) const { return IntScaled(v * k); }
};

TEST(ArithmeticIntegerOperandTest, FloatOperandIsNotTruncated) {
	State lua(State::LibBase);
	Metatable<IntScaled>::registerMetatable(lua);
	lua.binding.constructor<IntScaled, int>("IntScaled");
	lua.binding.method<IntScaled, &IntScaled::get>("get");
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		a = IntScaled(5)
		r1 = (a * 2):get()
		r2 = (a * 2.0):get()
		ok, err = pcall(function() return a * 2.5 end)
	)"), LuaError::Status::Ok);
	EXPECT_EQ(readVar<int>(lua, "r1"), 10);
	EXPECT_EQ(readVar<int>(lua, "r2"), 10);
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("no integer representation"), std::string::npos);
}

// An integer beyond the operator's int parameter raises instead of wrapping.
TEST(ArithmeticIntegerOperandTest, OutOfRangeIntegerRaises) {
	State lua(State::LibBase);
	Metatable<IntScaled>::registerMetatable(lua);
	lua.binding.constructor<IntScaled, int>("IntScaled");
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		a = IntScaled(1)
		ok = pcall(function() return a * 4294967296 end)
	)"), LuaError::Status::Ok);
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
}

// float and double overloads side by side: still bound, the double one wins.
struct MixedScaled {
	double v = 0;
	MixedScaled() = default;
	explicit MixedScaled(double x) : v(x) {}
	double get() const { return v; }
	MixedScaled operator*(float k) const { return MixedScaled(-1.0 * k); }
	MixedScaled operator*(double k) const { return MixedScaled(v * k); }
};

TEST(ArithmeticIntegerOperandTest, FloatAndDoubleOverloadsAreBound) {
	State lua(State::LibBase);
	Metatable<MixedScaled>::registerMetatable(lua);
	lua.binding.constructor<MixedScaled, double>("MixedScaled");
	lua.binding.method<MixedScaled, &MixedScaled::get>("get");
	ASSERT_EQ(lua.loadAndExecuteScript("r = (MixedScaled(1.5) * 2):get()"), LuaError::Status::Ok);
	EXPECT_EQ(readVar<double>(lua, "r"), 3.0);
}

} // namespace
} // namespace Lua
