#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <memory>
#include <optional>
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
	int failInt(int) { throw 42; }
	// A Lua error raised from bound code must reach Lua untouched.
	int failLua(int) { luaL_error(lastState, "plain lua error"); return 0; }
	inline static lua_State* lastState = nullptr;
};

struct EqA {
	int v = 0;
	bool operator==(const EqA& other) const { return v == other.v; }
};
struct EqB {
	int w = 0;
};

// Counts live objects; never registered as a bound class.
struct Unregistered {
	inline static int live = 0;
	Unregistered() { ++live; }
	Unregistered(const Unregistered&) { ++live; }
	~Unregistered() { --live; }
};

struct ThrowingCtor {
	ThrowingCtor() { throw std::runtime_error("ctor failed"); }
	~ThrowingCtor() {}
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

struct FinChild {
	int x = 7;
	int getX() const { return x; }
};
struct FinOwner {
	FinChild child;
	FinChild& childRef() { return child; }
	~FinOwner() { child.x = -1; } // a read after destruction would see this
};
std::shared_ptr<FinOwner> makeSharedFinOwner() { return std::make_shared<FinOwner>(); }

// A reference userdata must not outlive its owner's finalization: the later
// finalizer gets a Lua error, not a read through a dangling pointer.
TEST_F(BindingSafetyTest, ReferenceToFinalizedOwnerIsNotUsableFromALaterFinalizer) {
	Metatable<FinChild>::registerMetatable(lua);
	Metatable<FinOwner>::registerMetatable(lua);
	lua.binding.constructor<FinChild>("FinChild");
	lua.binding.method<FinChild, &FinChild::getX>("getX");
	lua.binding.constructor<FinOwner>("FinOwner");
	lua.binding.method<FinOwner, &FinOwner::childRef>("childRef");
	run(R"(
		local h = setmetatable({}, { __gc = function(h)
			ok, err = pcall(function() return h.ref:getX() end)
		end })
		local owner = FinOwner()
		h.ref = owner:childRef()
		h.ref2 = h.ref  -- a reference to a reference
		owner, h = nil, nil
		collectgarbage() collectgarbage()
	)");
	EXPECT_EQ(lua.variables.read<bool>("ok"), std::optional<bool>(false));
	EXPECT_NE(lua.variables.read<std::string>("err").value_or("").find("destroyed"), std::string::npos);
}

// Same through a shared_ptr box finalized before the script finalizer.
TEST_F(BindingSafetyTest, SharedBoxFinalizedBeforeLaterFinalizer) {
	Metatable<FinOwner>::registerMetatable(lua);
	lua.binding.method<FinOwner, &FinOwner::childRef>("childRef");
	Metatable<FinChild>::registerMetatable(lua);
	lua.binding.method<FinChild, &FinChild::getX>("getX");
	lua.binding.constructor<FinOwner>("FinOwner");
	lua.binding.staticFunction<&makeSharedFinOwner>("FinOwner", "make");
	run(R"(
		local h = setmetatable({}, { __gc = function(h)
			ok, err = pcall(function() return h.child:getX() end)
			ok2 = pcall(function() return h.o:childRef() end)
		end })
		local o = FinOwner.make()
		h.o = o
		h.child = o:childRef()
		o, h = nil, nil
		collectgarbage() collectgarbage()
	)");
	EXPECT_EQ(lua.variables.read<bool>("ok"), std::optional<bool>(false));
	EXPECT_EQ(lua.variables.read<bool>("ok2"), std::optional<bool>(false));
}

// While the owner lives, references keep working.
TEST_F(BindingSafetyTest, ReferenceToLiveOwnerStillWorks) {
	Metatable<FinChild>::registerMetatable(lua);
	Metatable<FinOwner>::registerMetatable(lua);
	lua.binding.method<FinChild, &FinChild::getX>("getX");
	lua.binding.constructor<FinOwner>("FinOwner");
	lua.binding.method<FinOwner, &FinOwner::childRef>("childRef");
	run("local o = FinOwner() local r = o:childRef() collectgarbage() x = r:getX()");
	EXPECT_EQ(lua.variables.read<int>("x"), std::optional<int>(7));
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

// The error carries the calling script's position, as luaL_error would.
TEST_F(BindingSafetyTest, CppExceptionCarriesTheScriptPosition) {
	lua.registerMethod("moveTo", [](State&) -> int { throw std::invalid_argument("bad velocity"); });
	std::optional<LuaRef> chunk = lua.load("\nmoveTo(1)", "=motion");
	ASSERT_TRUE(chunk.has_value());
	EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("motion:2: C++ exception: bad velocity"), std::string::npos)
	    << lastMessage(log);
}

// A ScriptError is raised as is: position and message, no prefix.
TEST_F(BindingSafetyTest, ScriptErrorIsRaisedWithoutPrefix) {
	lua.registerMethod("moveTo", [](State&) -> int { throw ScriptError("velocity must be positive"); });
	std::optional<LuaRef> chunk = lua.load("\nmoveTo(1)", "=motion");
	ASSERT_TRUE(chunk.has_value());
	EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("motion:2: velocity must be positive"), std::string::npos)
	    << lastMessage(log);
	EXPECT_EQ(lastMessage(log).find("C++ exception"), std::string::npos) << lastMessage(log);

	run("ok, msg = pcall(moveTo, 1)");
	EXPECT_EQ(lua.variables.read<std::string>("msg"), "velocity must be positive"); // pcall'd C function: no position
}

// Any other C++ exception is a Lua error too (Lua itself would map it to a
// message-less status -1); Lua's own errors keep their message.
TEST_F(BindingSafetyTest, NonStdExceptionBecomesALuaError) {
	Metatable<Thrower>::registerMetatable(lua);
	lua.binding.constructor<Thrower>("Thrower");
	lua.binding.method<Thrower, &Thrower::failInt>("failInt");
	lua.binding.method<Thrower, &Thrower::failLua>("failLua");
	Thrower::lastState = lua.getState();
	run(R"(
		local t = Thrower()
		ok, msg = pcall(t.failInt, t, 5)
		ok2, msg2 = pcall(t.failLua, t, 5)
	)");
	EXPECT_EQ(lua.variables.read<bool>("ok"), false);
	EXPECT_NE(lua.variables.read<std::string>("msg").value_or("").find("C++ exception: unknown"),
	          std::string::npos);
	EXPECT_EQ(lua.variables.read<bool>("ok2"), false);
	const auto msg2 = lua.variables.read<std::string>("msg2").value_or("");
	EXPECT_NE(msg2.find("plain lua error"), std::string::npos) << msg2;
	EXPECT_EQ(msg2.find("C++ exception"), std::string::npos) << msg2;

	EXPECT_EQ(lua.loadAndExecuteScript("Thrower():failInt(1)"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("C++ exception: unknown"), std::string::npos) << lastMessage(log);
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

// A constructor of an unregistered class must fail before the object exists:
// an object without its metatable would never be destroyed (#73).
TEST_F(BindingSafetyTest, ConstructorOfAnUnregisteredClassBuildsNothing) {
	lua.binding.constructor<Unregistered>("Unregistered");
	EXPECT_EQ(lua.loadAndExecuteScript("u = Unregistered()"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("no metatable registered"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(Unregistered::live, 0);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(BindingSafetyTest, CreateOfAnUnregisteredClassThrowsAndBuildsNothing) {
	EXPECT_THROW(Metatable<Unregistered>::create(lua), std::logic_error);
	EXPECT_EQ(Unregistered::live, 0);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(BindingSafetyTest, CreateWithAThrowingConstructorLeavesTheStack) {
	Metatable<ThrowingCtor>::registerMetatable(lua);
	EXPECT_THROW(Metatable<ThrowingCtor>::create(lua), std::runtime_error);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
