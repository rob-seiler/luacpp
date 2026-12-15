#include <gtest/gtest.h>

#include <luacpp/State.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>

// Host-side API calls run outside any pcall: a Lua error raised there goes to
// the panic handler and aborts the process. Each test below reaches such a
// path from script-controlled data or a documented host action; the API must
// report the problem instead.

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

// Table reads check the type with matches<T> before converting: a number is
// not a string, so it must be a mismatch, not a raising conversion.
TEST(HostSafetyTest, StringReadOfANumberIsAMismatch) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript("lut = { 1.5, 2.5 } c = 42"), Status::Ok);
	EXPECT_THROW(((void)lua.variables.readTable<std::string, double>("lut")), TypeMismatchException);
	EXPECT_TRUE((lua.variables.readTableIfMatching<std::string, double>("lut").empty()));
	EXPECT_EQ(lua.getStackSize(), 0);
}

// The error object is stringified after the pcall returned.
TEST(HostSafetyTest, ErrorObjectWithFailingToString) {
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	EXPECT_EQ(lua.loadAndExecuteScript(
	              "error(setmetatable({}, { __tostring = function() return 1 end }))"),
	          Status::RuntimeError);
	EXPECT_FALSE(lastMessage(log).empty());
	EXPECT_EQ(lua.loadAndExecuteScript(
	              "error(setmetatable({}, { __tostring = function() error('boom') end }))"),
	          Status::RuntimeError);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// Host writes may exceed the memory limit (documented); the next protected
// call must then fail with MemoryError, also with the traceback handler on.
TEST(HostSafetyTest, MemoryLimitExceededByTheHostWithTraceback) {
	State lua(State::LibBase);
	lua.diagnostics.setLogger(nullptr);
	lua.diagnostics.setTracebackEnabled(true);
	lua.limits.setMemoryLimit(1); // below current usage
	EXPECT_EQ(lua.loadAndExecuteScript("t = {}"), Status::MemoryError);
	lua.limits.setMemoryLimit(0);
	EXPECT_EQ(lua.loadAndExecuteScript("t = {}"), Status::Ok);
}

struct CountingAlloc {
	long live = 0;
	static void* alloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
		auto* self = static_cast<CountingAlloc*>(ud);
		if (ptr != nullptr) --self->live;
		if (nsize == 0) {
			std::free(ptr);
			return nullptr;
		}
		void* result = std::realloc(ptr, nsize);
		if (result != nullptr) ++self->live;
		else if (ptr != nullptr) ++self->live;
		return result;
	}
};

// A wrapper around a coroutine of a foreign VM does not own the VM.
TEST(HostSafetyTest, WrappingAForeignCoroutineDoesNotCloseTheVM) {
	CountingAlloc counter;
	lua_State* L = lua_newstate(&CountingAlloc::alloc, &counter, 0);
	ASSERT_NE(L, nullptr);
	lua_State* co = lua_newthread(L);
	{
		State wrapper(co);
		EXPECT_EQ(wrapper.loadAndExecuteScript("x = 1"), Status::Ok);
	}
	ASSERT_GT(counter.live, 0) << "the VM was closed by a non-owning wrapper";
	lua_getglobal(L, "x");
	EXPECT_EQ(lua_tointeger(L, -1), 1);
	lua_close(L);
	EXPECT_EQ(counter.live, 0);
}

struct DestructionCounter {
	int* destroyed;
	explicit DestructionCounter(int* d) : destroyed(d) {}
	DestructionCounter(DestructionCounter&& other) noexcept : destroyed(other.destroyed) {
		other.destroyed = nullptr;
	}
	~DestructionCounter() {
		if (destroyed) ++*destroyed;
	}
};

// Registry integer keys are luaL_ref slots (registry[1] is its free list,
// [2] the globals, [3] the main thread): a script key must not replace them.
TEST(HostSafetyTest, IntegerScriptKeysDoNotHitRegistryReferences) {
	int destroyed = 0;
	{
		State lua(State::LibBase);
		lua.transferOwnership(DestructionCounter(&destroyed));
		lua_State* L = lua.getState();
		const auto ref = static_cast<int>(lua_rawlen(L, LUA_REGISTRYINDEX)); // the anchor
		ASSERT_EQ(lua.loadScript(ref, "return 1"), Status::Ok);
		ASSERT_EQ(lua.loadScript(LUA_RIDX_GLOBALS, "return 2"), Status::Ok);
		lua_gc(L, LUA_GCCOLLECT);
		EXPECT_EQ(destroyed, 0) << "an owned object was released early";
		EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok); // globals intact
		EXPECT_EQ(lua.executeScript(ref), Status::Ok);
		EXPECT_EQ(lua.getStackSize(), 0);
	}
	EXPECT_EQ(destroyed, 1);
}

// readTableGeneric copies nested tables: a cycle has no finite copy.
TEST(HostSafetyTest, GenericReadOfACyclicTable) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript("t = { a = 1 } t.self = t"), Status::Ok);
	EXPECT_THROW((void)lua.variables.readTableGeneric("t"), std::runtime_error);
	EXPECT_EQ(lua.getStackSize(), 0);

	// Deep but finite nesting is copied.
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "d = {} local c = d for i = 1, 40 do c.n = {} c = c.n end c.leaf = true"),
	          Status::Ok);
	auto map = lua.variables.readTableGeneric("d");
	int depth = 0;
	for (const auto* level = &map; level->count(Generic("n")) != 0; ++depth) {
		level = &level->at(Generic("n")).get<const std::map<Generic, Generic>&>();
	}
	EXPECT_EQ(depth, 40);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
