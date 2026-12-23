#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <atomic>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

// Per-VM context bookkeeping: the context lives in each VM's own Lua registry,
// so there is no process-global table to race on and no lookup cost beyond a
// single registry read per wrapper.

namespace Lua {
namespace {

struct CtxCounter {
	int value = 0;
	void inc() { ++value; }
	int get() const { return value; }
};

struct BudgetAllocator {
	int budget;

	static void* alloc(void* ud, void* ptr, size_t /*osize*/, size_t nsize) {
		auto* self = static_cast<BudgetAllocator*>(ud);
		if (nsize == 0) {
			std::free(ptr);
			return nullptr;
		}
		if (self->budget <= 0) return nullptr;
		--self->budget;
		return std::realloc(ptr, nsize);
	}
};

TEST(StateContextTest, ConstructorOutOfMemory_ThrowsBadAllocAndClosesVM) {
	BudgetAllocator allocator{1 << 20};
	lua_State* raw = newRawState(&BudgetAllocator::alloc, &allocator);
	ASSERT_NE(raw, nullptr);

	// No Lua allocation left for the context's registry entry. The wrapper
	// must report it as bad_alloc (not abort through the panic handler) and,
	// since it was handed the main thread, close the VM.
	allocator.budget = 0;
	EXPECT_THROW({ State lua(raw); }, std::bad_alloc);
}

struct LiveBytesAllocator {
	std::size_t live = 0;

	static void* alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
		auto* self = static_cast<LiveBytesAllocator*>(ud);
		if (ptr != nullptr) self->live -= osize;
		if (nsize == 0) {
			std::free(ptr);
			return nullptr;
		}
		void* result = std::realloc(ptr, nsize);
		if (result != nullptr) self->live += nsize;
		else if (ptr != nullptr) self->live += osize;
		return result;
	}
};

TEST(StateContextTest, BorrowedVmMemoryLimitOutlivesTheWrapper) {
	// Lua 5.5 builds long strings (string.rep, luaL_Buffer) in a buffer from
	// the allocator in force and frees it later through that same allocator:
	// the memory-limit wrapper's data must outlive the context of a borrowed
	// VM, and go away with the VM (ASan/LSan check both).
	LiveBytesAllocator counter;
	lua_State* L = newRawState(&LiveBytesAllocator::alloc, &counter);
	ASSERT_NE(L, nullptr);
	luaL_openlibs(L);
	lua_State* co = lua_newthread(L); // anchored on L's stack
	{
		State wrapper(co);
		wrapper.limits.setMemoryLimit(wrapper.limits.memoryUsed() + (16 << 20));
		ASSERT_EQ(wrapper.loadAndExecuteScript(
			"s1 = string.rep('x', 100000) s2 = string.rep('y', 100000)"), LuaError::Status::Ok);
	}
	// s1 is collected while the VM runs on, s2 when it is closed.
	lua_pushnil(L);
	lua_setglobal(L, "s1");
	lua_gc(L, LUA_GCCOLLECT);
	EXPECT_EQ(luaL_dostring(L, "s3 = string.rep('z', 100000) .. #s2"), LUA_OK);

	// A later wrapper of the same VM limits it again.
	{
		State wrapper(co);
		wrapper.limits.setMemoryLimit(wrapper.limits.memoryUsed() + 64 * 1024);
		EXPECT_GT(wrapper.limits.memoryUsed(), 200000u);
		EXPECT_EQ(wrapper.loadAndExecuteScript("s4 = string.rep('w', 1000000)"),
		          LuaError::Status::MemoryError);
		EXPECT_EQ(wrapper.loadAndExecuteScript("s4 = string.rep('w', 1000)"), LuaError::Status::Ok);
	}
	lua_close(L);
	EXPECT_EQ(counter.live, 0u);
}

// A State around a foreign coroutine only borrows the VM, which outlives the
// State: registerMethod is refused (its closure would outlive the callback),
// registerNativeFunction still works.
TEST(StateContextTest, RegisterMethodIsRefusedOnABorrowedVM) {
	lua_State* L = luaL_newstate();
	ASSERT_NE(L, nullptr);
	luaL_openlibs(L);
	lua_State* co = lua_newthread(L); // anchored on L's stack
	{
		State wrapper(co);
		EXPECT_THROW(wrapper.registerMethod("m", [](State&) { return 0; }), std::logic_error);
		wrapper.registerNativeFunction("n", [](lua_State* s) -> int {
			lua_pushinteger(s, 5);
			return 1;
		});
	}
	EXPECT_EQ(luaL_dostring(L, "assert(m == nil and n() == 5)"), LUA_OK);
	lua_close(L);
}

TEST(StateContextTest, SeparateVMsOnSeparateThreads) {
	static constexpr int kThreads         = 8;
	static constexpr int kStatesPerThread = 20;
	static constexpr int kCallsPerScript  = 500; // must match the script's loop bound

	std::atomic<int> failures{0};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&failures] {
			for (int s = 0; s < kStatesPerThread; ++s) {
				State lua(State::LibBase);
				Metatable<CtxCounter>::registerMetatable(lua);
				lua.binding.constructor<CtxCounter>("Counter");
				lua.binding.method<CtxCounter, &CtxCounter::inc>("inc");
				lua.binding.method<CtxCounter, &CtxCounter::get>("get");

				const auto rc = lua.loadAndExecuteScript(
					"c = Counter() for i = 1, 500 do c:inc() end result = c:get()");
				const auto result = lua.variables.read<int>("result");
				if (rc != LuaError::Status::Ok || !result || *result != kCallsPerScript) {
					++failures;
				}
			}
		});
	}
	for (auto& th : threads) th.join();
	EXPECT_EQ(failures.load(), 0);
}

} // namespace
} // namespace Lua
