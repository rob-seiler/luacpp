#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

// Lua::Synchronize<T>: bound members run under T's mutex; lockGuard gives Lua
// a <close> guard for multi-step access.

namespace {

struct Counter {
	inline static int alive = 0;
	std::recursive_mutex m;
	int value = 0;
	Counter() { ++alive; }
	~Counter() { --alive; }
	void inc() { ++value; }
	int get() const { return value; }
};

struct Plain { int v = 0; };

// Mutex that records an unlock after its owner was destroyed, judged by its
// address alone (no member is read).
struct ProbeMutex {
	inline static std::set<const ProbeMutex*> live;
	inline static int unlocksAfterDestruction = 0;
	ProbeMutex() { live.insert(this); }
	ProbeMutex(const ProbeMutex&) = delete;
	ProbeMutex& operator=(const ProbeMutex&) = delete;
	~ProbeMutex() { live.erase(this); }
	void lock() {}
	void unlock() {
		if (live.count(this) == 0) ++unlocksAfterDestruction;
	}
};

struct Account {
	ProbeMutex m;
	int balance = 0;
};
std::shared_ptr<Account> makeSharedAccount() { return std::make_shared<Account>(); }

} // namespace

template <>
struct Lua::Synchronize<Counter> {
	static std::recursive_mutex& mutex(Counter& c) { return c.m; }
};

template <>
struct Lua::Synchronize<Account> {
	static ProbeMutex& mutex(Account& a) { return a.m; }
};

namespace Lua {
namespace {

static_assert(detail::is_synchronized_v<Counter>);
static_assert(detail::is_synchronized_v<const Counter>);
static_assert(!detail::is_synchronized_v<Plain>);

constexpr int kIterations = 20000;

// True if another thread can take the mutex right now.
bool lockableFromOtherThread(std::recursive_mutex& m) {
	bool ok = false;
	std::thread t([&] {
		ok = m.try_lock();
		if (ok) m.unlock();
	});
	t.join();
	return ok;
}

class SynchronizeTest : public ::testing::Test {
protected:
	void SetUp() override { Counter::alive = 0; }

	static void bind(State& lua) {
		Metatable<Counter>::registerMetatable(lua);
		lua.binding.constructor<Counter>("Counter");
		lua.binding.method<Counter, &Counter::inc>("inc");
		lua.binding.method<Counter, &Counter::get>("get");
		lua.binding.property<Counter, &Counter::value>("value");
		lua.binding.lockGuard<Counter>("locked");
	}
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
};

TEST_F(SynchronizeTest, MethodCallsAreLockedAgainstOtherThreads) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Counter()");
	Counter* c = *lua.variables.read<Counter*>("c");

	std::thread writer([c] {
		for (int i = 0; i < kIterations; ++i) {
			std::lock_guard<std::recursive_mutex> lock(c->m);
			++c->value;
		}
	});
	const std::string loop = "for i = 1, " + std::to_string(kIterations) + " do c:inc() end";
	run(lua, loop.c_str());
	writer.join();
	EXPECT_EQ(c->value, 2 * kIterations);
}

TEST_F(SynchronizeTest, GuardMakesReadModifyWriteAtomic) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Counter()");
	Counter* c = *lua.variables.read<Counter*>("c");

	std::thread writer([c] {
		for (int i = 0; i < kIterations; ++i) {
			std::lock_guard<std::recursive_mutex> lock(c->m);
			++c->value;
		}
	});
	const std::string loop = "for i = 1, " + std::to_string(kIterations) + R"( do
		local g <close> = c:locked()
		c.value = c.value + 1        -- read + write under one lock
	end)";
	run(lua, loop.c_str());
	writer.join();
	EXPECT_EQ(c->value, 2 * kIterations);
}

TEST_F(SynchronizeTest, GuardUnlocksOnScopeExitAndOnError) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		c = Counter()
		do
			local g <close> = c:locked()
			inside = g:isLocked()
		end
		ok = pcall(function()
			local g <close> = c:locked()
			error("boom")
		end)
	)");
	EXPECT_TRUE(readVar<bool>(lua, "inside"));
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	Counter* c = *lua.variables.read<Counter*>("c");
	EXPECT_TRUE(lockableFromOtherThread(c->m));
}

TEST_F(SynchronizeTest, ExplicitUnlockAndHeldLock) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Counter(); g = c:locked()");
	Counter* c = *lua.variables.read<Counter*>("c");
	EXPECT_FALSE(lockableFromOtherThread(c->m));

	run(lua, "g:unlock(); g:unlock(); still = g:isLocked()"); // second unlock: no-op
	EXPECT_FALSE(readVar<bool>(lua, "still"));
	EXPECT_TRUE(lockableFromOtherThread(c->m));
}

TEST_F(SynchronizeTest, GuardMetatableIsHidden) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Counter(); g = c:locked(); mt = getmetatable(g); g:unlock()");
	EXPECT_FALSE(readVar<bool>(lua, "mt"));
}

TEST_F(SynchronizeTest, GuardFunctionsRejectOtherValues) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		c = Counter()
		g = c:locked()
		okUnlock, errUnlock = pcall(g.unlock, c)     -- c is no guard
		okIs = pcall(g.isLocked, 42)
		okNone = pcall(g.unlock)
		still = g:isLocked()
		g:unlock()
	)");
	EXPECT_FALSE(readVar<bool>(lua, "okUnlock"));
	EXPECT_NE(readVar<std::string>(lua, "errUnlock").find("luaembed.lockguard"), std::string::npos);
	EXPECT_FALSE(readVar<bool>(lua, "okIs"));
	EXPECT_FALSE(readVar<bool>(lua, "okNone"));
	EXPECT_TRUE(readVar<bool>(lua, "still"));
	EXPECT_EQ(Counter::alive, 1);
}

TEST_F(SynchronizeTest, GuardKeepsTheObjectAlive) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "g = Counter():locked(); collectgarbage(); collectgarbage()");
	EXPECT_EQ(Counter::alive, 1);
	run(lua, "g:unlock(); g = nil; collectgarbage(); collectgarbage()");
	EXPECT_EQ(Counter::alive, 0);
}

TEST_F(SynchronizeTest, CollectedGuardReleasesTheLock) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Counter(); g = c:locked()");
	Counter* c = *lua.variables.read<Counter*>("c");
	EXPECT_FALSE(lockableFromOtherThread(c->m));
	run(lua, "g = nil; collectgarbage(); collectgarbage()");
	EXPECT_TRUE(lockableFromOtherThread(c->m));
}

TEST_F(SynchronizeTest, MethodsWorkWhileTheGuardIsHeld) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		c = Counter()
		do
			local g <close> = c:locked()
			c:inc(); c:inc()          -- re-locks the recursive mutex
			v = c:get()
		end
	)");
	EXPECT_EQ(readVar<int>(lua, "v"), 2);
}

// Lua finalizes newest first: a guard taken in a newer finalizer outlives the
// object's own __gc. Unlocking it must not touch the destroyed object.
TEST(SynchronizeFinalizerTest, GuardDoesNotUnlockADestroyedObject) {
	ProbeMutex::live.clear();
	ProbeMutex::unlocksAfterDestruction = 0;
	State lua(State::LibBase);
	Metatable<Account>::registerMetatable(lua);
	lua.binding.constructor<Account>("Account");
	lua.binding.lockGuard<Account>("locked");
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		local o = Account()
		local h = setmetatable({ o = o }, { __gc = function(h) keep = h.o:locked() end })
		o, h = nil, nil
		collectgarbage() collectgarbage()
	)"), LuaError::Status::Ok);
	ASSERT_TRUE(ProbeMutex::live.empty()) << "the object's __gc did not run";
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		keep:unlock()
		still = keep:isLocked()
		keep = nil
		collectgarbage() collectgarbage()
	)"), LuaError::Status::Ok);
	EXPECT_FALSE(readVar<bool>(lua, "still"));
	EXPECT_TRUE(ProbeMutex::live.empty());
	EXPECT_EQ(ProbeMutex::unlocksAfterDestruction, 0);
}

// A shared-owned object stays alive while a guard holds it, so the guard still
// unlocks it after the owner box was finalized.
TEST(SynchronizeFinalizerTest, GuardKeepsASharedObjectAliveThroughFinalizers) {
	ProbeMutex::live.clear();
	ProbeMutex::unlocksAfterDestruction = 0;
	State lua(State::LibBase);
	Metatable<Account>::registerMetatable(lua);
	lua.binding.constructor<Account>("Account");
	lua.binding.staticFunction<&makeSharedAccount>("Account", "make");
	lua.binding.lockGuard<Account>("locked");
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		local o = Account.make()
		local h = setmetatable({ o = o }, { __gc = function(h) keep = h.o:locked() end })
		o, h = nil, nil
		collectgarbage() collectgarbage()
	)"), LuaError::Status::Ok);
	EXPECT_EQ(ProbeMutex::live.size(), 1u) << "the guard must keep the object alive";
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		keep:unlock()
		keep = nil
		collectgarbage() collectgarbage()
	)"), LuaError::Status::Ok);
	EXPECT_TRUE(ProbeMutex::live.empty());
	EXPECT_EQ(ProbeMutex::unlocksAfterDestruction, 0);
}

} // namespace
} // namespace Lua
