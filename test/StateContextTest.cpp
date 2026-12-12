#include <gtest/gtest.h>

#include <luacpp/State.hpp>
#include <luacpp/Metatable.hpp>
#include <luacpp/Bind.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <atomic>
#include <cstdlib>
#include <new>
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
	lua_State* raw = lua_newstate(&BudgetAllocator::alloc, &allocator, 0);
	ASSERT_NE(raw, nullptr);

	// No Lua allocation left for the context's registry entry. The wrapper
	// must report it as bad_alloc (not abort through the panic handler) and,
	// since it was handed the main thread, close the VM.
	allocator.budget = 0;
	EXPECT_THROW({ State lua(raw); }, std::bad_alloc);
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
