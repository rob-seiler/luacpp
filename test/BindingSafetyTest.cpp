#include <gtest/gtest.h>

#include <luacpp/State.hpp>
#include <luacpp/Metatable.hpp>
#include <luacpp/Bind.hpp>

#include "TestSupport.hpp"

#include <set>
#include <stdexcept>
#include <string>

// Memory safety of class bindings against what a script can do: multiple
// inheritance through the cast cache, finalizer order, C++ exceptions from
// bound functions, and comparisons between different bound classes.

namespace {

// Two non-empty bases: MB sits at a non-zero offset inside MD.
struct MA {
	int a = 1;
	int getA() const { return a; }
};
struct MB {
	int b = 2;
	int getB() const { return b; }
};
struct MD : MA, MB {};

// Knows whether `this` is still alive without touching its members.
struct Tracked {
	inline static std::set<const Tracked*> live;
	Tracked() { live.insert(this); }
	Tracked(const Tracked&) { live.insert(this); }
	~Tracked() { live.erase(this); }
	bool alive() const { return live.count(this) != 0; }
};

struct Thrower {
	int fail(int) { throw std::runtime_error("boom from C++"); }
};

struct EqA {
	int v = 0;
	bool operator==(const EqA& other) const { return v == other.v; }
};
struct EqB {
	int w = 0;
};

} // namespace

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

class BindingSafetyTest : public ::testing::Test {
protected:
	State lua{State::LibBase};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }
};

// The cast cache must store the path that found the base, not the last one
// the ambiguity search walked.
TEST_F(BindingSafetyTest, CachedUpcastWithTwoNonEmptyBases) {
	Metatable<MA>::registerMetatable(lua);
	Metatable<MB>::registerMetatable(lua);
	Metatable<MD>::registerMetatable(lua);
	lua.binding.base<MD, MA>();
	lua.binding.base<MD, MB>();
	lua.binding.method<MA, &MA::getA>("getA");
	lua.binding.method<MB, &MB::getB>("getB");
	lua.binding.constructor<MD>("MD");
	run(R"(
		local d = MD()
		a1 = d:getA(); a2 = d:getA()
		b1 = d:getB(); b2 = d:getB()
	)");
	EXPECT_EQ(readVar<int>(lua, "a1"), 1);
	EXPECT_EQ(readVar<int>(lua, "a2"), 1);
	EXPECT_EQ(readVar<int>(lua, "b1"), 2);
	EXPECT_EQ(readVar<int>(lua, "b2"), 2);
}

// Lua runs finalizers newest first: a script finalizer marked earlier still
// reaches an object whose __gc already destroyed it. That must be an error,
// not a call on a destroyed object.
TEST_F(BindingSafetyTest, DestroyedObjectIsNotUsableFromALaterFinalizer) {
	Tracked::live.clear();
	Metatable<Tracked>::registerMetatable(lua);
	lua.binding.constructor<Tracked>("Tracked");
	lua.binding.method<Tracked, &Tracked::alive>("alive");
	run(R"(
		local h = setmetatable({}, { __gc = function(h) result = h.t:alive() end })
		h.t = Tracked()
		h = nil
		collectgarbage() collectgarbage()
	)");
	EXPECT_TRUE(Tracked::live.empty());
	EXPECT_NE(lua.variables.read<bool>("result"), std::optional<bool>(false))
		<< "a method ran on a destroyed object";
}

// A C++ exception from a bound function is a Lua error with its message.
TEST_F(BindingSafetyTest, CppExceptionBecomesALuaError) {
	Metatable<Thrower>::registerMetatable(lua);
	lua.binding.constructor<Thrower>("Thrower");
	lua.binding.method<Thrower, &Thrower::fail>("fail");
	run(R"(
		local t = Thrower()
		ok, msg = pcall(t.fail, t, 5)
	)");
	EXPECT_EQ(lua.variables.read<bool>("ok"), false);
	const auto msg = lua.variables.read<std::string>("msg");
	ASSERT_TRUE(msg.has_value());
	EXPECT_NE(msg->find("boom from C++"), std::string::npos) << *msg;

	EXPECT_EQ(lua.loadAndExecuteScript("Thrower():fail(1)"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("boom from C++"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// Lua 5.5 calls the first operand's __eq for any two userdata.
TEST_F(BindingSafetyTest, EqualityWithAnotherBoundClassIsFalse) {
	Metatable<EqA>::registerMetatable(lua);
	Metatable<EqB>::registerMetatable(lua);
	lua.binding.constructor<EqA>("EqA");
	lua.binding.constructor<EqB>("EqB");
	run(R"(
		same = EqA() == EqA()
		mixed = EqA() == EqB()
		mixed2 = EqB() == EqA()
	)");
	EXPECT_EQ(lua.variables.read<bool>("same"), true);
	EXPECT_EQ(lua.variables.read<bool>("mixed"), false);
	EXPECT_EQ(lua.variables.read<bool>("mixed2"), false);
}

} // namespace
} // namespace Lua
