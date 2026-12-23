#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <cstdint>
#include <optional>
#include <string>

// Enums as Lua integers; Bind::enumeration for names and value checking.

namespace Lua {
namespace {

enum class Color : std::uint8_t { Red = 1, Green = 2, Blue = 4 };
enum Plain { PlainA = 10, PlainB = 20 };          // unscoped, unbound
enum class Perm : unsigned { Read = 1, Write = 2, Exec = 4 };

Color g_last = Color::Red;
void paint(Color c) { g_last = c; }
Color favorite() { return Color::Blue; }
int plainValue(Plain p) { return static_cast<int>(p); }
unsigned permBits(Perm p) { return static_cast<unsigned>(p); }
std::optional<Color> maybeColor(bool give) {
	return give ? std::optional<Color>(Color::Green) : std::nullopt;
}

struct Pixel {
	Color color = Color::Green;
	Color getColor() const { return color; }
};

class EnumTest : public ::testing::Test {
protected:
	static void bind(State& lua) {
		lua.binding.enumeration<Color>("Color", {
			{"Red", Color::Red}, {"Green", Color::Green}, {"Blue", Color::Blue}});
		lua.binding.enumeration<Perm>("Perm", {
			{"Read", Perm::Read}, {"Write", Perm::Write}, {"Exec", Perm::Exec}}, EnumCheck::None);
		lua.binding.staticFunction<&paint>("Color", "paint");
		lua.binding.staticFunction<&favorite>("Color", "favorite");
		lua.binding.staticFunction<&maybeColor>("Color", "maybe");
		lua.binding.staticFunction<&permBits>("Perm", "bits");

		Metatable<Pixel>::registerMetatable(lua);
		lua.binding.constructor<Pixel>("Pixel");
		lua.binding.property<Pixel, &Pixel::color>("color");
	}
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
	static std::string runError(State& lua, const char* src) {
		lua.loadAndExecuteScript((std::string("ok, err = pcall(function() ") + src + " end)").c_str());
		EXPECT_FALSE(readVar<bool>(lua, "ok")) << src;
		return readVar<std::string>(lua, "err");
	}
};

TEST_F(EnumTest, NamesParametersAndResults) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "Color.paint(Color.Green); fav = Color.favorite(); isBlue = fav == Color.Blue");
	EXPECT_EQ(g_last, Color::Green);
	EXPECT_EQ(readVar<int>(lua, "fav"), 4);
	EXPECT_TRUE(readVar<bool>(lua, "isBlue"));
}

TEST_F(EnumTest, BoundValuesAreChecked) {
	State lua(State::LibBase);
	bind(lua);
	EXPECT_NE(runError(lua, "Color.paint(3)").find("invalid Color value 3"), std::string::npos);
	EXPECT_NE(runError(lua, "Color.paint('Red')").find("Color expected"), std::string::npos);
	EXPECT_NE(runError(lua, "Color.paint(1.5)").find("Color expected"), std::string::npos);
	run(lua, "Color.paint(4.0)"); // a float with an integer value is fine
	EXPECT_EQ(g_last, Color::Blue);
}

TEST_F(EnumTest, UnknownNamesRaise) {
	State lua(State::LibBase);
	bind(lua);
	EXPECT_NE(runError(lua, "return Color.Rde").find("Color has no value 'Rde'"), std::string::npos);
	EXPECT_NE(runError(lua, "Color.Purple = 9").find("cannot add 'Purple' to enum Color"),
	          std::string::npos);
	run(lua, "n = 0; for k, v in pairs(Color) do if type(v) == 'number' then n = n + 1 end end");
	EXPECT_EQ(readVar<int>(lua, "n"), 3);
}

TEST_F(EnumTest, CallingTheTableMapsValuesToNames) {
	State lua(State::LibBase);
	bind(lua);
	lua.binding.enumeration<Plain>("Plain", {{"A", PlainA}, {"Alias", PlainA}, {"B", PlainB}});
	run(lua, R"(
		blue = Color(Color.Blue)
		viaFloat = Color(2.0)
		unknown = Color(3) == nil
		notNumber = Color('Red') == nil
		alias = Plain(10)
		combo = Perm(Perm.Read | Perm.Write) == nil
	)");
	EXPECT_EQ(readVar<std::string>(lua, "blue"), "Blue");
	EXPECT_EQ(readVar<std::string>(lua, "viaFloat"), "Green");
	EXPECT_TRUE(readVar<bool>(lua, "unknown"));
	EXPECT_TRUE(readVar<bool>(lua, "notNumber"));
	EXPECT_EQ(readVar<std::string>(lua, "alias"), "A");
	EXPECT_TRUE(readVar<bool>(lua, "combo"));
}

TEST_F(EnumTest, UncheckedEnumAcceptsCombinations) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "b = Perm.bits(Perm.Read | Perm.Exec)");
	EXPECT_EQ(readVar<int>(lua, "b"), 5);
}

TEST_F(EnumTest, UnboundEnumPassesIntegersButNotStrings) {
	State lua(State::LibBase);
	lua.createTable("Plain", [](Table&) {});
	lua.binding.staticFunction<&plainValue>("Plain", "value");
	run(lua, "v = Plain.value(20); w = Plain.value(7)");
	EXPECT_EQ(readVar<int>(lua, "v"), 20);
	EXPECT_EQ(readVar<int>(lua, "w"), 7);
	EXPECT_NE(runError(lua, "Plain.value('x')").find("Plain expected"), std::string::npos);
}

TEST_F(EnumTest, PropertiesAndOptional) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		p = Pixel()
		before = p.color
		p.color = Color.Red
		after = p.color
		ok = pcall(function() p.color = 99 end)
		m1 = Color.maybe(true); m2 = Color.maybe(false)
	)");
	EXPECT_EQ(readVar<int>(lua, "before"), 2);
	EXPECT_EQ(readVar<int>(lua, "after"), 1);
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_EQ(readVar<int>(lua, "m1"), 2);
	run(lua, "m2nil = m2 == nil");
	EXPECT_TRUE(readVar<bool>(lua, "m2nil"));
}

TEST_F(EnumTest, VariablesReadAndWrite) {
	State lua(State::LibBase);
	bind(lua);
	lua.variables.write("c", Color::Blue);
	run(lua, "isBlue = c == Color.Blue; bad = 3; str = 'Red'");
	EXPECT_TRUE(readVar<bool>(lua, "isBlue"));
	EXPECT_EQ(lua.variables.read<Color>("c"), std::optional<Color>(Color::Blue));
	EXPECT_EQ(lua.variables.read<Color>("bad"), std::nullopt);
	EXPECT_EQ(lua.variables.read<Color>("str"), std::nullopt);
}

TEST_F(EnumTest, ValuesOutsideTheUnderlyingTypeAreRejected) {
	State lua(State::LibBase);
	bind(lua);
	// Color is uint8_t-based: 257 must not truncate to 1 (Red).
	EXPECT_NE(runError(lua, "Color.paint(257)").find("out of range"), std::string::npos);
	EXPECT_NE(runError(lua, "Perm.bits(-1)").find("out of range"), std::string::npos);
	run(lua, "big = 257");
	EXPECT_EQ(lua.variables.read<Color>("big"), std::nullopt);
}

TEST_F(EnumTest, TableReadsCheckEnumValues) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		good = { a = Color.Red, b = Color.Blue }
		mixed = { a = Color.Red, b = 3, c = 'x' }
	)");
	const auto good = lua.variables.readTable<std::string, Color>("good");
	ASSERT_EQ(good.size(), 2u);
	EXPECT_EQ(good.at("a"), Color::Red);
	EXPECT_EQ(good.at("b"), Color::Blue);

	EXPECT_THROW(((void)lua.variables.readTable<std::string, Color>("mixed")), TypeMismatchException);
	const auto matching = lua.variables.readTableIfMatching<std::string, Color>("mixed");
	ASSERT_EQ(matching.size(), 1u);
	EXPECT_EQ(matching.at("a"), Color::Red);
}

} // namespace
} // namespace Lua
