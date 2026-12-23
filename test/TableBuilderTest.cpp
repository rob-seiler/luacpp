#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/LuaRef.hpp>

#include "TestSupport.hpp"

#include <lua/lua.hpp>

#include <memory>
#include <optional>
#include <string>

// Building tables from C++: State::newTable + LuaRef::set (#102).

namespace Lua {
namespace {

using Status = LuaError::Status;

struct Measurement {
	double value = 0.0;
};

struct TableBuilderTest : ::testing::Test {
	State lua{State::LibBase | State::LibTable | State::LibMath};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void check(const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok)
		    << (log.entries().empty() ? std::string{} : log.entries().back().message.raw());
	}
};

TEST_F(TableBuilderTest, NestedTableInOneExpression) {
	LuaRef result = lua.newTable()
	                    .set("ok", true)
	                    .set("status", "done")
	                    .set("cycleId", 17)
	                    .set("measurements", lua.newTable().set("Fmax", 12.5).set(1, "first"));
	lua.variables.write("result", result);
	check(R"(
		assert(result.ok == true and result.status == "done" and result.cycleId == 17)
		assert(math.type(result.cycleId) == "integer")
		assert(result.measurements.Fmax == 12.5 and result.measurements[1] == "first")
	)");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(TableBuilderTest, EmptyOptionalLeavesTheFieldOut) {
	LuaRef result = lua.newTable()
	                    .set("reason", std::optional<std::string>{})
	                    .set("errorCode", std::optional<int>{4});
	lua.variables.write("result", result);
	check(R"(
		assert(result.reason == nil and result.errorCode == 4)
		local n = 0
		for _ in pairs(result) do n = n + 1 end
		assert(n == 1)
	)");
}

TEST_F(TableBuilderTest, SameTableUnderTwoKeysKeepsOneIdentity) {
	LuaRef m = lua.newTable().set("name", "Fmax");
	LuaRef cycle = lua.newTable().set("byId", lua.newTable().set(7, m)).set("byName", lua.newTable().set("Fmax", m));
	lua.variables.write("cycle", cycle);
	check("assert(rawequal(cycle.byId[7], cycle.byName.Fmax))");
}

TEST_F(TableBuilderTest, BuildingOnANamedRef) {
	LuaRef t = lua.newTable(2, 1);
	t.set(1, "a").set(2, "b");
	t.set("n", 2);
	lua.variables.write("t", t);
	check("assert(#t == 2 and t[2] == 'b' and t.n == 2)");
}

TEST_F(TableBuilderTest, BoundUserdataAsValue) {
	Metatable<Measurement>::registerMetatable(lua);
	lua.binding.property<Measurement, &Measurement::value>("value");
	auto m = std::make_shared<Measurement>();
	m->value = 3.5;
	lua.variables.write("cycle", lua.newTable().set("Fmax", m));
	check("assert(cycle.Fmax.value == 3.5)");
}

TEST_F(TableBuilderTest, ReturnedFromABoundFunction) {
	lua.registerMethod("makeResult", [](State& s) {
		return s.setReturnValue(s.newTable().set("ok", false).set("reason", "timeout"));
	});
	check("local r = makeResult(); assert(r.ok == false and r.reason == 'timeout')");
}

TEST_F(TableBuilderTest, SetMetatableByName) {
	lua_State* L = lua.getState();
	luaL_newmetatable(L, "rx.CommandResult");
	lua_pushstring(L, "CommandResult");
	lua_setfield(L, -2, "__name");
	lua_pop(L, 1);

	LuaRef result = lua.newTable().set("ok", true);
	EXPECT_TRUE(result.setMetatable("rx.CommandResult"));
	EXPECT_FALSE(result.setMetatable("rx.Missing"));
	lua.variables.write("result", result);
	check(R"(
		local mt = getmetatable(result)
		assert(mt and mt.__name == "CommandResult")
	)");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(TableBuilderTest, SetMetatableRefusesNonTables) {
	Metatable<Measurement>::registerMetatable(lua);
	lua.variables.write("m", std::make_shared<Measurement>());
	LuaRef m = lua.variables.ref("m");
	EXPECT_THROW((void)m.setMetatable("rx.CommandResult"), TypeMismatchException);
	EXPECT_THROW((void)LuaRef{}.setMetatable("rx.CommandResult"), TypeMismatchException);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(TableBuilderTest, InvalidKeyThrowsAndKeepsTheTable) {
	LuaRef t = lua.newTable().set("a", 1);
	EXPECT_THROW(t.set(LuaRef{}, 2), std::invalid_argument); // nil key
	EXPECT_EQ(t.field<int>("a"), 1);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
