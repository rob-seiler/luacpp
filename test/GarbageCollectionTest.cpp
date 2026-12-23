#include <gtest/gtest.h>

#include <luaembed/State.hpp>

#include "TestSupport.hpp"

#include <optional>

// State::collectGarbage / collectGarbageStep (#108).

namespace Lua {
namespace {

using Status = LuaError::Status;

struct GarbageCollectionTest : ::testing::Test {
	State lua{State::LibBase};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok); }
};

TEST_F(GarbageCollectionTest, FullCollectionRunsPendingFinalizers) {
	run(R"(
		finalized = 0
		do
			local leftover = setmetatable({}, { __gc = function() finalized = finalized + 1 end })
		end
	)");
	lua.collectGarbage();
	EXPECT_EQ(lua.variables.read<int>("finalized"), 1);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(GarbageCollectionTest, ReachableValuesSurvive) {
	run("kept = setmetatable({}, { __gc = function() finalized = true end })");
	lua.collectGarbage();
	EXPECT_EQ(lua.variables.read<bool>("finalized"), std::nullopt);
}

// The use case: a finalizer left by one run must not spend the next run's
// instruction budget.
TEST_F(GarbageCollectionTest, CollectingBetweenRunsKeepsFinalizersOutOfTheNextBudget) {
	run(R"(
		do
			setmetatable({}, { __gc = function()
				local x = 0
				for i = 1, 100000 do x = x + i end
				heavyDone = true
			end })
		end
	)");
	lua.collectGarbage(); // host-side: no budget applies
	EXPECT_EQ(lua.variables.read<bool>("heavyDone"), true);

	lua.limits.setInstructionBudget(1000);
	EXPECT_EQ(lua.loadAndExecuteScript("local y = 1 + 1"), Status::Ok);
}

TEST_F(GarbageCollectionTest, FinalizerErrorIsNotFatal) {
	run("do setmetatable({}, { __gc = function() error('in finalizer') end }) end");
	EXPECT_NO_THROW(lua.collectGarbage());
	run("ok = true");
}

TEST_F(GarbageCollectionTest, StepsFinishACycle) {
	run("t = {} for i = 1, 1000 do t[i] = {} end t = nil");
	bool finished = false;
	for (int i = 0; i < 100000 && !finished; ++i) finished = lua.collectGarbageStep(64);
	EXPECT_TRUE(finished);
}

} // namespace
} // namespace Lua
