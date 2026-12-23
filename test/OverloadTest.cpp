#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/LuaRef.hpp>

#include "TestSupport.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

// Overload resolution (#81): several C++ signatures under one Lua name; the
// call picks the best match by C++'s rule or raises.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

} // namespace

// The test types live in a named namespace: GCC 8 gives a template
// instantiated with a member pointer of an anonymous-namespace class weak
// external linkage, so same-named types of other test files would collide.
namespace overload_test {

struct Shape {
	virtual ~Shape() = default;
	std::string kind() const { return "shape"; }
};
struct Circle : Shape {};
struct Square : Shape {};
struct Ring : Circle {};

struct Probe {
	std::string last;

	// int vs double
	void num(int) { last = "int"; }
	void num(double) { last = "double"; }
	// string vs number
	void text(const std::string&) { last = "string"; }
	void text(double) { last = "number"; }
	// class vs base class
	void shape(const Shape&) { last = "Shape"; }
	void shape(const Circle&) { last = "Circle"; }
	// arity and optionals
	void arity(int) { last = "1"; }
	void arity(int, std::optional<int> b) { last = b ? "2" : "2-nil"; }
	// ambiguity: each is better in one argument
	void cross(int, double) { last = "int,double"; }
	void cross(double, int) { last = "double,int"; }
	// any value vs a type
	void any(int) { last = "int"; }
	void any(LuaRef) { last = "any"; }
	// function vs number
	void callback(std::function<void()> f) { f(); last = "function"; }
	void callback(double) { last = "number"; }
	// overloads that throw
	void fails(int) { throw ScriptError("int overload failed"); }
	void fails(const std::string&) { last = "string"; }
};

struct Vec {
	double x = 0, y = 0;
	std::string made;
	Vec() : made("default") {}
	Vec(double v) : x(v), y(v), made("scalar") {}
	Vec(double ax, double ay) : x(ax), y(ay), made("xy") {}
};

int parse(const char* s) { return std::stoi(s); }
int parse(const char* s, int base) { return std::stoi(s, nullptr, base); }

struct One {
	int n = 0;
	void set(int v) { n = v; }
};

} // namespace overload_test

namespace {

using namespace overload_test;

struct OverloadTest : ::testing::Test {
	State lua{State::LibBase | State::LibString | State::LibTable | State::LibCoroutine | State::LibMath};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
	Probe probe;

	OverloadTest() {
		Metatable<Shape>::registerMetatable(lua);
		Metatable<Circle>::registerMetatable(lua);
		Metatable<Square>::registerMetatable(lua);
		Metatable<Ring>::registerMetatable(lua);
		lua.binding.base<Circle, Shape>();
		lua.binding.base<Square, Shape>();
		lua.binding.base<Ring, Circle>();
		lua.binding.constructor<Shape>("Shape");
		lua.binding.constructor<Circle>("Circle");
		lua.binding.constructor<Square>("Square");
		lua.binding.constructor<Ring>("Ring");

		Metatable<Probe>::registerMetatable(lua);
		lua.binding.method<Probe, resolve<void(int)>(&Probe::num), resolve<void(double)>(&Probe::num)>("num");
		lua.binding.method<Probe, resolve<void(const std::string&)>(&Probe::text),
		                   resolve<void(double)>(&Probe::text)>("text");
		lua.binding.method<Probe, resolve<void(const Shape&)>(&Probe::shape),
		                   resolve<void(const Circle&)>(&Probe::shape)>("shape");
		lua.binding.method<Probe, resolve<void(int)>(&Probe::arity),
		                   resolve<void(int, std::optional<int>)>(&Probe::arity)>("arity");
		lua.binding.method<Probe, resolve<void(int, double)>(&Probe::cross),
		                   resolve<void(double, int)>(&Probe::cross)>("cross");
		lua.binding.method<Probe, resolve<void(int)>(&Probe::any), resolve<void(LuaRef)>(&Probe::any)>("any");
		lua.binding.method<Probe, resolve<void(std::function<void()>)>(&Probe::callback),
		                   resolve<void(double)>(&Probe::callback)>("callback");
		lua.binding.method<Probe, resolve<void(int)>(&Probe::fails),
		                   resolve<void(const std::string&)>(&Probe::fails)>("fails");
		lua.variables.write("p", std::ref(probe));
	}

	std::string call(const char* src) {
		probe.last.clear();
		EXPECT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log);
		return probe.last;
	}
	std::string error(const char* src) {
		EXPECT_EQ(lua.loadAndExecuteScript(src), Status::RuntimeError);
		return lastMessage(log);
	}
};

TEST_F(OverloadTest, IntegerVersusFloat) {
	EXPECT_EQ(call("p:num(1)"), "int");
	EXPECT_EQ(call("p:num(1.5)"), "double");
	EXPECT_EQ(call("p:num(2.0)"), "double"); // a float is exact for double
}

TEST_F(OverloadTest, StringVersusNumber) {
	EXPECT_EQ(call("p:text('a')"), "string");
	EXPECT_EQ(call("p:text(1)"), "number");
	EXPECT_EQ(call("p:text('1')"), "string"); // no string -> number coercion
}

TEST_F(OverloadTest, ExactClassBeatsBaseClass) {
	EXPECT_EQ(call("p:shape(Circle())"), "Circle");
	EXPECT_EQ(call("p:shape(Shape())"), "Shape");
	EXPECT_EQ(call("p:shape(Square())"), "Shape"); // only via its base
}

TEST_F(OverloadTest, NearerBaseClassWins) {
	// Ring -> Circle is one step, Ring -> Shape two: C++ picks Circle.
	EXPECT_EQ(call("p:shape(Ring())"), "Circle");
}

TEST_F(OverloadTest, ArityAndOptionals) {
	EXPECT_EQ(call("p:arity(1)"), "1"); // exact arity beats a missing optional
	EXPECT_EQ(call("p:arity(1, 2)"), "2");
	EXPECT_EQ(call("p:arity(1, nil)"), "2-nil");
	const std::string message = error("p:arity(1, 2, 3)"); // more arguments than any candidate
	EXPECT_NE(message.find("no matching overload"), std::string::npos) << message;
}

TEST_F(OverloadTest, AmbiguousCall) {
	const std::string message = error("p:cross(1, 2)");
	EXPECT_NE(message.find(":1: bad call to 'cross' (integer, integer): ambiguous between "
	                       "cross(integer, number), cross(number, integer)"),
	          std::string::npos)
		<< message;
	EXPECT_EQ(call("p:cross(1, 2.5)"), "int,double");
	EXPECT_EQ(call("p:cross(1.5, 2)"), "double,int");
}

TEST_F(OverloadTest, NoMatch) {
	const std::string message = error("p:num('x', true)");
	EXPECT_NE(message.find(":1: bad call to 'num' (string, boolean): no matching overload; "
	                       "candidates: num(integer), num(number)"),
	          std::string::npos)
		<< message;
	const std::string classes = error("p:shape(p)");
	EXPECT_NE(classes.find("Probe): no matching overload; candidates: shape("), std::string::npos)
		<< classes; // the argument by its metatable name
}

TEST_F(OverloadTest, AnyValueRanksBelowAType) {
	EXPECT_EQ(call("p:any(1)"), "int");
	EXPECT_EQ(call("p:any('x')"), "any");
	EXPECT_EQ(call("p:any({})"), "any");
	EXPECT_EQ(call("p:any(1.5)"), "any"); // 1.5 fits no int
}

TEST_F(OverloadTest, FunctionVersusNumber) {
	EXPECT_EQ(call("p:callback(function() end)"), "function");
	EXPECT_EQ(call("p:callback(2)"), "number");
}

TEST_F(OverloadTest, ErrorsOfTheChosenOverloadPassThrough) {
	EXPECT_NE(error("p:fails(1)").find("int overload failed"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(call("p:fails('a')"), "string");
}

TEST_F(OverloadTest, HostileArgumentsRunNoMetamethods) {
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		touched = false
		local function touch() touched = true end
		local trap = setmetatable({}, {
			__index = touch, __eq = touch, __len = touch, __call = touch,
			__tostring = function() touched = true return "trap" end, __name = "trap",
		})
		local values = { trap, 2^63, 0/0, math.huge, -0.0, 1 << 40, math.maxinteger,
		                 coroutine.create(print), print, p }
		for _, v in ipairs(values) do
			for _, name in ipairs({ "num", "text", "shape", "arity", "cross", "callback" }) do
				pcall(p[name], p, v)
				pcall(p[name], p, v, v)
			end
		end
		assert(not touched, "a metamethod ran")
		assert(not pcall(p.text, p, true))       -- and nothing matched raises
	)"), Status::Ok) << lastMessage(log);
}

struct One {
	int n = 0;
	void set(int v) { n = v; }
};

TEST_F(OverloadTest, OverloadedConstructors) {
	Metatable<Vec>::registerMetatable(lua);
	lua.binding.constructor<Vec, Args<>, Args<double>, Args<double, double>>("Vec");
	lua.binding.property<Vec, &Vec::made>("made");
	lua.binding.property<Vec, &Vec::y>("y");
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		assert(Vec().made == "default")
		assert(Vec(2).made == "scalar")
		local v = Vec(1, 3)
		assert(v.made == "xy" and v.y == 3)
	)"), Status::Ok) << lastMessage(log);
	EXPECT_EQ(lua.loadAndExecuteScript("Vec('a')"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("bad call to 'Vec' (string): no matching overload; candidates: "
	                                "Vec(), Vec(number), Vec(number, number)"),
	          std::string::npos)
		<< lastMessage(log);
}

TEST_F(OverloadTest, OverloadedSharedConstructors) {
	Metatable<Vec>::registerMetatable(lua);
	lua.binding.sharedConstructor<Vec, Args<>, Args<double, double>>("Vec");
	lua.binding.property<Vec, &Vec::made>("made");
	EXPECT_EQ(lua.loadAndExecuteScript("assert(Vec().made == 'default' and Vec(1, 2).made == 'xy')"),
	          Status::Ok)
		<< lastMessage(log);
}

TEST_F(OverloadTest, OverloadedStaticFunctions) {
	lua.createTable("Util", [](Table&) {});
	lua.binding.staticFunction<resolve<int(const char*)>(&parse), resolve<int(const char*, int)>(&parse)>(
		"Util", "parse");
	EXPECT_EQ(lua.loadAndExecuteScript("assert(Util.parse('42') == 42 and Util.parse('ff', 16) == 255)"),
	          Status::Ok)
		<< lastMessage(log);
	EXPECT_EQ(lua.loadAndExecuteScript("Util.parse(1)"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("bad call to 'parse' (integer): no matching overload; candidates: "
	                                "parse(string), parse(string, integer)"),
	          std::string::npos)
		<< lastMessage(log);
}

TEST_F(OverloadTest, SingleRegistrationIgnoresExtraArguments) {
	Metatable<One>::registerMetatable(lua);
	lua.binding.method<One, &One::set>("set");
	One one;
	lua.variables.write("one", std::ref(one));
	EXPECT_EQ(lua.loadAndExecuteScript("one:set(5, 'extra')"), Status::Ok) << lastMessage(log);
	EXPECT_EQ(one.n, 5);
}

} // namespace
} // namespace Lua
