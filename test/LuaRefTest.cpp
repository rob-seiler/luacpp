#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/LuaRef.hpp>

#include "TestSupport.hpp"

#include <lua/lua.hpp>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// Lua::LuaRef: strong references to Lua values held from C++.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

struct LuaRefTest : ::testing::Test {
	State lua{State::LibBase | State::LibTable | State::LibCoroutine};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log); }
	int top() { return lua.getStackSize(); }
};

// A C++ object owning a LuaRef, collected with its VM.
struct Holder {
	LuaRef ref;
};

TEST_F(LuaRefTest, ReadsAValueAndKeepsItAlive) {
	run("t = { answer = 42 }");
	LuaRef ref = lua.variables.ref("t");
	run("t = nil; collectgarbage()");
	EXPECT_EQ(ref.type(), Type::Table);
	EXPECT_EQ(ref.field<int>("answer"), 42);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, HoldsTheValueTheGlobalHadWhenMade) {
	run("x = 1");
	LuaRef ref = lua.variables.ref("x");
	run("x = 2");
	EXPECT_EQ(ref.get<int>(), 1);
}

TEST_F(LuaRefTest, GetAndTryGet) {
	run("s = 'text'; n = 2.5");
	LuaRef s = lua.variables.ref("s");
	LuaRef n = lua.variables.ref("n");
	EXPECT_EQ(s.get<std::string>(), "text");
	EXPECT_EQ(s.tryGet<int>(), std::nullopt);
	EXPECT_DOUBLE_EQ(n.get<double>(), 2.5);
	EXPECT_THROW((void)n.get<int>(), TypeMismatchException);
	EXPECT_THROW((void)s.get<bool>(), TypeMismatchException);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, MissingGlobalIsANilRef) {
	LuaRef ref = lua.variables.ref("missing");
	EXPECT_TRUE(ref.isNil());
	// nil reads as an empty optional: the read succeeds.
	EXPECT_EQ(ref.tryGet<std::optional<int>>(), std::optional<std::optional<int>>(std::optional<int>{}));
}

TEST_F(LuaRefTest, EmptyRefReadsAsNil) {
	LuaRef empty;
	EXPECT_TRUE(empty.isNil());
	EXPECT_EQ(empty.type(), Type::Nil);
	EXPECT_EQ(empty.tryGet<int>(), std::nullopt);
	EXPECT_THROW((void)empty.get<int>(), TypeMismatchException);
	EXPECT_THROW((void)empty.field<int>("x"), TypeMismatchException);
	EXPECT_TRUE(empty == lua.variables.ref("missing"));

	lua.variables.write("e", empty); // pushes nil
	EXPECT_TRUE(lua.variables.ref("e").isNil());
}

TEST_F(LuaRefTest, MakeRefLeavesTheStack) {
	run("v = 7");
	lua.pushGlobalToStack("v");
	LuaRef ref = lua.makeRef(-1);
	EXPECT_EQ(top(), 1);
	lua.popStack(1);
	EXPECT_EQ(ref.get<int>(), 7);
}

TEST_F(LuaRefTest, CopyAndMove) {
	run("t = {}");
	LuaRef a = lua.variables.ref("t");
	LuaRef b = a;            // new reference, same value
	EXPECT_TRUE(a == b);
	LuaRef c = std::move(a); // takes the reference over
	EXPECT_TRUE(a.isNil());  // NOLINT(bugprone-use-after-move): moved-from is empty
	EXPECT_TRUE(b == c);
	b.reset();
	EXPECT_TRUE(b.isNil());
	EXPECT_EQ(c.type(), Type::Table);

	LuaRef d;
	d = c;
	EXPECT_TRUE(d == c);
	d = LuaRef{};
	EXPECT_TRUE(d.isNil());
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, ReleasingRefsFreesTheirRegistrySlots) {
	run("t = {}");
	const LuaRef first = lua.variables.ref("t");
	// Many refs made and dropped reuse the freed slots: the registry does
	// not grow by one entry per ref.
	for (int i = 0; i < 1000; ++i) {
		LuaRef tmp = lua.variables.ref("t");
		(void)tmp;
	}
	const LuaRef again = lua.variables.ref("t");
	lua.pushToStack(again);
	lua_State* L = lua.getState();
	EXPECT_LT(luaL_len(L, LUA_REGISTRYINDEX), 50);
	lua.popStack(1);
}

TEST_F(LuaRefTest, EqualityIsRaw) {
	run(R"(
		local mt = { __eq = function() return true end }
		a = setmetatable({}, mt)
		b = setmetatable({}, mt)
	)");
	LuaRef a = lua.variables.ref("a");
	EXPECT_TRUE(a == lua.variables.ref("a"));
	EXPECT_FALSE(a == lua.variables.ref("b")); // __eq is not consulted
	EXPECT_TRUE(a != lua.variables.ref("b"));
}

TEST_F(LuaRefTest, Fields) {
	run("cfg = { width = 640, window = { title = 'main' } }");
	LuaRef cfg = lua.variables.ref("cfg");
	EXPECT_EQ(cfg.field<int>("width"), 640);
	EXPECT_EQ(cfg.field<int>("missing"), std::nullopt);
	LuaRef window = cfg.field("window");
	EXPECT_EQ(window.field<std::string>("title"), "main");
	EXPECT_TRUE(cfg.field("missing").isNil());

	cfg.setField("width", 800);
	cfg.setField(1, window);
	run("assert(cfg.width == 800 and cfg[1] == cfg.window)");
	EXPECT_THROW(cfg.setField(LuaRef{}, 1), std::invalid_argument); // nil key
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, FieldAccessIsRaw) {
	run(R"(
		hits = 0
		t = setmetatable({}, {
			__index = function() hits = hits + 1; return 1 end,
			__newindex = function() hits = hits + 1 end })
	)");
	LuaRef t = lua.variables.ref("t");
	EXPECT_EQ(t.field<int>("x"), std::nullopt);
	t.setField("y", 2);
	EXPECT_EQ(lua.variables.read<int>("hits"), 0);
	EXPECT_EQ(t.field<int>("y"), 2);
}

TEST_F(LuaRefTest, FieldOfANonTableThrowsAndLeavesTheStack) {
	run("n = 1");
	LuaRef n = lua.variables.ref("n");
	EXPECT_THROW((void)n.field<int>("x"), TypeMismatchException);
	EXPECT_THROW((void)n.field("x"), TypeMismatchException);
	EXPECT_THROW(n.setField("x", 1), TypeMismatchException);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, CallsAFunctionWithoutANameLookup) {
	run("function add(a, b) return a + b end");
	LuaRef add = lua.variables.ref("add");
	run("add = nil");
	EXPECT_EQ(lua.executeFunctionReturning<int>(add, 2, 3), 5);
	EXPECT_EQ(lua.executeFunction(add, 1, 1), Status::Ok);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, RefsAsArgumentsAndMixedResults) {
	run(R"(
		function evaluate(cycle)
			if cycle.value < 0 then return cycle.value, false, 'negative' end
			return cycle.value
		end
		cycle = { value = 3.5 }
	)");
	LuaRef evaluate = lua.variables.ref("evaluate");
	LuaRef cycle = lua.variables.ref("cycle");
	using Result = std::tuple<double, std::optional<bool>, std::optional<std::string>>;
	auto ok = lua.executeFunctionReturning<Result>(evaluate, cycle);
	ASSERT_TRUE(ok.has_value());
	EXPECT_DOUBLE_EQ(std::get<0>(*ok), 3.5);
	EXPECT_EQ(std::get<1>(*ok), std::nullopt);

	cycle.setField("value", -1.0);
	auto bad = lua.executeFunctionReturning<Result>(evaluate, cycle);
	ASSERT_TRUE(bad.has_value());
	EXPECT_EQ(std::get<1>(*bad), false);
	EXPECT_EQ(std::get<2>(*bad), "negative");
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, CallingANonFunctionReportsFunctionNotFound) {
	run("t = {}");
	EXPECT_EQ(lua.executeFunction(lua.variables.ref("t")), Status::FunctionNotFound);
	EXPECT_NE(lastMessage(log).find("reference is not a function (table)"), std::string::npos)
	    << lastMessage(log);
	EXPECT_EQ(lua.executeFunction(LuaRef{}), Status::FunctionNotFound);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, RuntimeErrorsGoThroughTheHandler) {
	run("function boom() error('kaputt') end");
	EXPECT_EQ(lua.executeFunction(lua.variables.ref("boom")), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("kaputt"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, LoadCompilesWithoutRunning) {
	std::optional<LuaRef> chunk = lua.load("runs = (runs or 0) + 1", "=counter");
	ASSERT_TRUE(chunk.has_value()) << lastMessage(log);
	EXPECT_EQ(chunk->type(), Type::Function);
	EXPECT_EQ(lua.variables.read<int>("runs"), std::nullopt);
	EXPECT_EQ(lua.executeFunction(*chunk), Status::Ok);
	EXPECT_EQ(lua.executeFunction(*chunk), Status::Ok);
	EXPECT_EQ(lua.variables.read<int>("runs"), 2);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, LoadReportsSyntaxErrors) {
	EXPECT_EQ(lua.load("this is not lua", "=broken"), std::nullopt);
	ASSERT_FALSE(log.entries().empty());
	EXPECT_EQ(log.entries().back().category, LuaError::Category::Load);
	EXPECT_NE(lastMessage(log).find("broken"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, LoadUsesTheChunkName) {
	std::optional<LuaRef> chunk = lua.load("error('x')", "=myChunk");
	ASSERT_TRUE(chunk.has_value());
	EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("myChunk:1"), std::string::npos) << lastMessage(log);
}

TEST_F(LuaRefTest, BoundFunctionTakesARefParameter) {
	LuaRef handler;
	lua.registerMethod("setHandler", [&handler](State& s) {
		handler = s.getArgument<LuaRef>(1);
		return 0;
	});
	run("setHandler(function(v) return v * 2 end)");
	EXPECT_EQ(handler.type(), Type::Function);
	EXPECT_EQ(lua.executeFunctionReturning<int>(handler, 21), 42);
}

TEST_F(LuaRefTest, BoundFunctionReturnsARef) {
	run("stored = { 'kept' }");
	LuaRef stored = lua.variables.ref("stored");
	lua.registerMethod("getStored", [&stored](State& s) { return s.setReturnValue(stored); });
	run("assert(getStored() == stored)");
}

TEST_F(LuaRefTest, RefMadeInsideACoroutineWorksOutside) {
	LuaRef captured;
	lua.registerMethod("capture", [&captured](State& s) {
		captured = s.getArgument<LuaRef>(1);
		return 0;
	});
	run(R"(
		local co = coroutine.create(function() capture({ n = 5 }) end)
		assert(coroutine.resume(co))
	)");
	EXPECT_EQ(captured.field<int>("n"), 5);
}

TEST_F(LuaRefTest, RefOutlivingItsStateThrowsOnAccessAndReleasesQuietly) {
	LuaRef ref;
	{
		State other{State::LibBase};
		ASSERT_EQ(other.loadAndExecuteScript("t = { 1 }"), Status::Ok);
		ref = other.variables.ref("t");
		LuaRef copy = ref;
		EXPECT_TRUE(copy == ref);
	}
	EXPECT_THROW((void)ref.type(), std::logic_error);
	EXPECT_THROW((void)ref.get<int>(), std::logic_error);
	EXPECT_THROW((void)ref.field<int>(1), std::logic_error);
	EXPECT_THROW(lua.executeFunction(ref), std::logic_error);
	LuaRef copy = ref; // copying a dead ref is fine, using it is not
	EXPECT_THROW((void)copy.isNil(), std::logic_error);
	ref.reset();
	EXPECT_TRUE(ref.isNil());
	EXPECT_EQ(top(), 0);
} // destroying copy and ref: no-ops

TEST_F(LuaRefTest, RefOfAnotherVmIsRejected) {
	State other{State::LibBase};
	ASSERT_EQ(other.loadAndExecuteScript("function f() end"), Status::Ok);
	LuaRef f = other.variables.ref("f");
	EXPECT_FALSE(f.belongsTo(lua.getState()));
	EXPECT_TRUE(f.belongsTo(other.getState()));
	EXPECT_THROW(lua.executeFunction(f), std::logic_error);
	EXPECT_THROW(lua.variables.write("g", f), std::logic_error);
	EXPECT_FALSE(f == lua.variables.ref("print"));
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, BorrowedWrapperSharesTheVm) {
	run("x = 3");
	State borrowed(lua.getState());
	LuaRef x = borrowed.variables.ref("x");
	EXPECT_TRUE(x.belongsTo(lua.getState()));
	EXPECT_EQ(lua.executeFunctionReturning<int>(lua.variables.ref("tonumber"), x), 3);
}

// A C++ object owning a LuaRef is collected with its VM: releasing the ref
// from the finalizer during lua_close must be safe.
TEST(LuaRefLifetime, RefHeldByAUserdataIsReleasedDuringClose) {
	auto lua = std::make_unique<State>(State::LibBase);
	Metatable<Holder>::registerMetatable(*lua);
	ASSERT_EQ(lua->loadAndExecuteScript("t = {}"), Status::Ok);
	Holder* holder = Metatable<Holder>::create(*lua);
	holder->ref = lua->variables.ref("t");
	lua->popStack(1); // the userdata is garbage now, collected at the latest by lua_close
	lua.reset(); // runs Holder's destructor inside lua_close
	SUCCEED();
}

// A bound class taking and returning LuaRefs: any Lua value, not a userdata.
struct Slot {
	LuaRef value;
	void store(LuaRef v) { value = std::move(v); }
	LuaRef load() const { return value; }
};

TEST_F(LuaRefTest, ParameterAndResultOfABoundMethod) {
	Metatable<Slot>::registerMetatable(lua);
	lua.binding.method<Slot, &Slot::store>("store");
	lua.binding.method<Slot, &Slot::load>("load");
	Slot slot;
	lua.variables.write("slot", std::ref(slot));
	run("slot:store(42)");
	EXPECT_EQ(slot.value.get<int>(), 42);
	run("t = { 1, 2 } slot:store(t) assert(slot:load() == t)");
	EXPECT_EQ(slot.value.type(), Type::Table);
	run("slot:store(nil) assert(slot:load() == nil)");
	run("slot:store() assert(slot:load() == nil)");
	EXPECT_TRUE(slot.value.isNil());
}

// Accepted by type, but reading it always fails.
struct Unreadable {};

} // namespace

template <>
struct Stack<Unreadable> {
	static std::optional<Unreadable> tryGet(lua_State*, int) { throw std::runtime_error("unreadable"); }
	static Unreadable get(lua_State* state, int index) { return *tryGet(state, index); }
};

namespace {

TEST_F(LuaRefTest, ThrowingReadLeavesTheStackBalanced) {
	run("v = {}");
	const LuaRef v = lua.variables.ref("v");
	EXPECT_THROW((void)v.tryGet<Unreadable>(), std::runtime_error);
	EXPECT_EQ(top(), 0);
}

TEST_F(LuaRefTest, ThrowingReadIfMatchingLeavesTheTableOnTop) {
	run("v = {1, 2}");
	lua.variables.ref("v").push(lua.getState());
	Table table(lua.getState(), -1);
	EXPECT_THROW((table.readIfMatching<int, Unreadable>()), std::runtime_error);
	EXPECT_EQ(top(), 1);
}

} // namespace
} // namespace Lua
