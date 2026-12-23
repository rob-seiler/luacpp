#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/LuaRef.hpp>

#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

// Lua::FieldProxy: paths into nested tables, resolved on read, write or ref.

namespace Lua {
namespace {

using Status = LuaError::Status;

struct FieldProxyTest : ::testing::Test {
	State lua{State::LibBase};

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok); }
	int top() { return lua.getStackSize(); }
};

// The proxy is for one expression: no member works on an lvalue.
template <typename P, typename = void>
struct GetOnLvalue : std::false_type {};
template <typename P>
struct GetOnLvalue<P, std::void_t<decltype(std::declval<P&>().template get<int>())>> : std::true_type {};
template <typename P, typename = void>
struct IndexOnLvalue : std::false_type {};
template <typename P>
struct IndexOnLvalue<P, std::void_t<decltype(std::declval<P&>()["k"])>> : std::true_type {};
using GlobalPath = decltype(std::declval<Variables&>()["a"]);
static_assert(!GetOnLvalue<GlobalPath>::value, "get on a stored proxy must not compile");
static_assert(!IndexOnLvalue<GlobalPath>::value, "[] on a stored proxy must not compile");
static_assert(!std::is_copy_constructible_v<GlobalPath>, "a proxy is not copied");

TEST_F(FieldProxyTest, ReadsNestedFields) {
	run("config = { window = { width = 800, title = 'main' }, list = { 'a', { name = 'b' } } }");
	EXPECT_EQ(lua.variables["config"]["window"]["width"].get<int>(), 800);
	EXPECT_EQ(lua.variables["config"]["window"]["title"].get<std::string>(), "main");
	EXPECT_EQ(lua.variables["config"]["list"][1].get<std::string>(), "a");
	EXPECT_EQ(lua.variables["config"]["list"][2]["name"].get<std::string>(), "b");
	EXPECT_EQ(lua.variables[std::string("config")][std::string("window")]["width"].tryGet<int>(), 800);
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, KeysOfEveryKind) {
	run("t = { [-1] = 'neg', [3] = 'three', [2.5] = 'half', [true] = 'yes', ['a\\0b'] = 'nul' }");
	EXPECT_EQ(lua.variables["t"][-1].get<std::string>(), "neg");
	EXPECT_EQ(lua.variables["t"][3u].get<std::string>(), "three");
	EXPECT_EQ(lua.variables["t"][3.0].get<std::string>(), "three"); // as Lua: 3.0 is key 3
	EXPECT_EQ(lua.variables["t"][2.5].get<std::string>(), "half");
	EXPECT_EQ(lua.variables["t"][true].get<std::string>(), "yes");
	EXPECT_EQ(lua.variables["t"][std::string("a\0b", 3)].get<std::string>(), "nul");
	EXPECT_EQ(lua.variables["t"][std::string("a")].tryGet<std::string>(), std::nullopt);
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, BrokenPathIsReportedOnlyWhenResolved) {
	run("config = { window = 5 }");
	// Building the path never throws, whatever is missing.
	auto readMissing = [this] { return lua.variables["config"]["window"]["width"]["x"].tryGet<int>(); };
	EXPECT_EQ(readMissing(), std::nullopt);
	EXPECT_EQ(lua.variables["nothing"]["at"]["all"].tryGet<int>(), std::nullopt);
	EXPECT_EQ(lua.variables["config"]["window"].tryGet<std::string>(), std::nullopt); // wrong type

	try {
		(void)lua.variables["config"]["window"]["width"].get<int>();
		FAIL() << "expected TypeMismatchException";
	} catch (const TypeMismatchException& e) {
		EXPECT_EQ(e.getExpectedType(), Type::Table);
		EXPECT_EQ(e.getActualType(), Type::Number);
		EXPECT_NE(std::string(e.what()).find("config.window"), std::string::npos) << e.what();
	}
	try {
		(void)lua.variables["config"]["missing"].get<int>();
		FAIL() << "expected TypeMismatchException";
	} catch (const TypeMismatchException& e) {
		EXPECT_EQ(e.getExpectedType(), Type::Number);
		EXPECT_EQ(e.getActualType(), Type::Nil);
		EXPECT_NE(std::string(e.what()).find("config.missing"), std::string::npos) << e.what();
	}
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, WritesTheLastKey) {
	run("config = { window = {} }");
	lua.variables["config"]["window"]["width"] = 1024;
	lua.variables["config"]["window"]["title"].set(std::string("big"));
	lua.variables["config"]["list"] = lua.newTable().set(1, "x");
	lua.variables["counter"] = 3; // a global
	run("assert(config.window.width == 1024 and config.window.title == 'big')");
	run("assert(config.list[1] == 'x' and counter == 3)");
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, WriteNeedsTheTablesOnTheWay) {
	run("config = { window = 5 }");
	EXPECT_THROW(lua.variables["config"]["window"]["width"] = 1, TypeMismatchException);
	EXPECT_THROW(lua.variables["config"]["missing"]["width"] = 1, TypeMismatchException);
	run("assert(config.window == 5 and config.missing == nil)"); // nothing created
	run("t = {}");
	EXPECT_THROW(lua.variables["t"][std::numeric_limits<double>::quiet_NaN()] = 1, std::invalid_argument);
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, AccessIsRaw) {
	run("hidden = setmetatable({}, { __index = function() return 42 end,"
	    "                            __newindex = function() error('no') end })");
	EXPECT_EQ(lua.variables["hidden"]["x"].tryGet<int>(), std::nullopt);
	lua.variables["hidden"]["x"] = 1;
	run("assert(rawget(hidden, 'x') == 1)");
}

TEST_F(FieldProxyTest, RefKeepsTheValue) {
	run("config = { window = { width = 800 } }");
	LuaRef window = lua.variables["config"]["window"].ref();
	run("config = nil; collectgarbage()");
	EXPECT_EQ(window.field<int>("width"), 800);
	EXPECT_TRUE(lua.variables["config"]["window"].tryGet<int>() == std::nullopt);
	EXPECT_THROW((void)lua.variables["config"]["window"].ref(), TypeMismatchException);
	run("config = {}");
	EXPECT_TRUE(lua.variables["config"]["window"].ref().isNil()); // missing last key: nil
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, StartsFromALuaRef) {
	run("config = { window = { width = 800 } }");
	LuaRef config = lua.variables.ref("config");
	EXPECT_EQ(config["window"]["width"].get<int>(), 800);
	config["window"]["width"] = 640;
	run("assert(config.window.width == 640)");
	// From a temporary ref: the proxy takes it over.
	EXPECT_EQ(lua.variables.ref("config")["window"]["width"].get<int>(), 640);
	// An empty ref reads as nil.
	EXPECT_EQ(LuaRef()["x"].tryGet<int>(), std::nullopt);
	EXPECT_THROW((void)LuaRef()["x"].get<int>(), TypeMismatchException);
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, WritesFromARefWithEveryKeyKind) {
	run("t = { list = {} }");
	LuaRef t = lua.variables.ref("t");
	t["name"] = "x";                       // string key: direct raw set
	t["list"][1] = 10;                     // integer key: lua_rawseti
	t["list"][std::string("a\0b", 3)] = 2; // NUL byte: general path
	t[2.5] = true;                         // other key type: general path
	run("assert(t.name == 'x' and t.list[1] == 10 and t.list['a\\0b'] == 2 and t[2.5] == true)");
	EXPECT_EQ(t["list"][1].get<int>(), 10);
	EXPECT_EQ(top(), 0);
}

TEST_F(FieldProxyTest, RefToNilTakesTheGeneralPath) {
	const LuaRef missing = lua.variables.ref("missing"); // a ref to nil
	EXPECT_EQ(missing["x"].tryGet<int>(), std::nullopt);
	EXPECT_THROW((void)missing["x"].get<int>(), TypeMismatchException);
	EXPECT_THROW(missing["x"] = 1, TypeMismatchException);
	EXPECT_EQ(top(), 0);
}

// A value push that throws leaves nothing behind (write pushes the globals
// table and the key first).
TEST_F(FieldProxyTest, ThrowingWritesKeepTheStackBalanced) {
	run("t = {}");
	const std::map<Generic, Generic> nanKey{{Generic(std::nan("")), Generic(1)}};
	EXPECT_THROW(lua.variables.write("g", Generic(nanKey)), std::invalid_argument);
	EXPECT_EQ(top(), 0);
	EXPECT_THROW(lua.variables["t"]["x"] = Generic(nanKey), std::invalid_argument);
	EXPECT_THROW(lua.variables["t"][1] = Generic(nanKey), std::invalid_argument);
	EXPECT_EQ(top(), 0);
	run("assert(g == nil and t.x == nil and t[1] == nil)");
}

TEST_F(FieldProxyTest, RefOfAGoneVmThrowsOnResolve) {
	LuaRef stale;
	{
		State other;
		other.loadAndExecuteScript("t = { x = 1 }");
		stale = other.variables.ref("t");
	}
	EXPECT_THROW((void)stale["x"].tryGet<int>(), std::logic_error);
}

} // namespace
} // namespace Lua
