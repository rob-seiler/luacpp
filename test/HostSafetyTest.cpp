#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>
#include <lua/lua.hpp>

#include "TestSupport.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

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

// A C++ exception escaping a raw native function has no Lua status (-1, or
// 255 in 5.5): it must still be reported as a runtime error, stack balanced.
TEST(HostSafetyTest, ThrowingNativeFunctionIsARuntimeError) {
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.registerNativeFunction("boom", +[](lua_State*) -> int { throw std::runtime_error("lost"); });
	EXPECT_EQ(lua.loadAndExecuteScript("boom()"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("C++ exception escaped a native function"), std::string::npos)
	    << lastMessage(log);
	EXPECT_EQ(lua.executeFunction("boom"), Status::RuntimeError);
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok); // the State stays usable
}

int throwingNative(lua_State*) { throw std::runtime_error("native detail"); }
int upvalueNative(lua_State* L) {
	lua_pushvalue(L, lua_upvalueindex(1));
	return 1;
}

// The compile-time overload catches: the exception becomes a Lua error with
// its message, also under a script pcall and inside a coroutine.
TEST(HostSafetyTest, CatchingNativeFunctionKeepsTheMessage) {
	State lua(State::LibBase | State::LibCoroutine);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	lua.registerNativeFunction<&throwingNative>("boom");
	lua_pushinteger(lua.getState(), 7);
	lua.registerNativeFunction<&upvalueNative>("up", 1);
	EXPECT_EQ(lua.loadAndExecuteScript("boom()"), Status::RuntimeError);
	EXPECT_NE(lastMessage(log).find("native detail"), std::string::npos) << lastMessage(log);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		ok1, err1 = pcall(boom)
		ok2, err2 = coroutine.resume(coroutine.create(boom))
		still = coroutine.resume(coroutine.create(function() return up() end))
		u = up()
	)"), Status::Ok);
	EXPECT_EQ(lua.variables.read<bool>("ok1"), std::optional<bool>(false));
	EXPECT_NE(lua.variables.read<std::string>("err1").value_or("").find("native detail"), std::string::npos);
	EXPECT_EQ(lua.variables.read<bool>("ok2"), std::optional<bool>(false));
	EXPECT_NE(lua.variables.read<std::string>("err2").value_or("").find("native detail"), std::string::npos);
	EXPECT_EQ(lua.variables.read<bool>("still"), std::optional<bool>(true));
	EXPECT_EQ(lua.variables.read<int>("u"), std::optional<int>(7));
	EXPECT_EQ(lua.getStackSize(), 0);
}

// The runtime overload in a coroutine: resume reports failure with an
// arbitrary error object (the exception's message is lost) and the State
// stays usable. The coroutine is left unusable: "dead" in Lua 5.5; 5.4 does
// not recognise the status as an error and leaves it "normal".
TEST(HostSafetyTest, RawNativeFunctionThrowingInACoroutine) {
	State lua(State::LibBase | State::LibCoroutine);
	lua.diagnostics.setLogger(nullptr);
	lua.registerNativeFunction("raw", &throwingNative);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		co = coroutine.create(raw)
		ok = coroutine.resume(co)
	)"), Status::Ok);
	EXPECT_EQ(lua.variables.read<bool>("ok"), std::optional<bool>(false));
	EXPECT_EQ(lua.loadAndExecuteScript("coroutine.wrap(raw)()"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("x = 1"), Status::Ok);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// A registerMethod callback that registers further methods while it runs:
// the running callback must not be moved under its own feet.
TEST(HostSafetyTest, RegisterMethodFromInsideACallback) {
	State lua(State::LibBase);
	// A small, nothrow-movable capture lives inside the std::function itself,
	// so moving the function (container growth) moves the capture too.
	const int tag = 64;
	lua.registerMethod("grow", [&lua, tag](State& s) -> int {
		for (int i = 0; i < 100; ++i) {
			lua.registerMethod(("m" + std::to_string(i)).c_str(), [](State& t) { return t.setReturnValue(1); });
		}
		return s.setReturnValue(tag); // reads its own capture after growing
	});
	ASSERT_EQ(lua.loadAndExecuteScript("n = grow() + m99()"), Status::Ok);
	EXPECT_EQ(lua.variables.read<int>("n"), std::optional<int>(65));
}

// State::loadScript with a key the registry refuses reports InvalidKey
// (no error object on the stack to pop).
TEST(HostSafetyTest, LoadScriptWithInvalidKeyIsReported) {
	State lua(State::LibBase);
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	const char* nullKey = nullptr;
	EXPECT_EQ(lua.loadScript(nullKey, "x = 1"), Status::InvalidKey);
	EXPECT_NE(lastMessage(log).find("invalid registry key"), std::string::npos) << lastMessage(log);
	EXPECT_EQ(lua.loadScript(std::optional<std::string>{}, "x = 1"), Status::InvalidKey);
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
	lua_State* L = newRawState(&CountingAlloc::alloc, &counter);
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

// Function, userdata and thread keys have no Generic form: those entries are
// skipped instead of colliding as nil keys, and the copy writes back (#75).
TEST(HostSafetyTest, GenericReadSkipsUnrepresentableKeys) {
	State lua(State::LibBase | State::LibCoroutine);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		t = { a = 1, [print] = 2, [coroutine.create(print)] = 3, f = print }
	)"), Status::Ok);
	const auto map = lua.variables.readTableGeneric("t");
	ASSERT_EQ(map.size(), 2u); // a and f; f's function value reads as nil
	EXPECT_EQ(map.at(Generic("a")), Generic(1));
	EXPECT_EQ(map.at(Generic("f")), Generic());
	EXPECT_NO_THROW(lua.variables.write("copy", Generic(map)));
	EXPECT_EQ(lua.loadAndExecuteScript("assert(copy.a == 1 and copy.f == nil)"), Status::Ok);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// A Generic holding a table is pushed as a new table (nested ones too).
TEST(HostSafetyTest, PushingATableGenericCreatesATable) {
	State lua(State::LibBase);
	const std::map<Generic, Generic> inner{{Generic("x"), Generic(1)}};
	const std::map<Generic, Generic> map{{Generic("a"), Generic(2)}, {Generic("n"), Generic(inner)}};
	lua.variables.write("t", Generic(map));
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(t.a == 2 and t.n.x == 1)"), Status::Ok);
	EXPECT_EQ(lua.variables.readTableGeneric("t"), map);
}

// lua_rawset raises on a nil or NaN key: the host gets an exception instead.
TEST(HostSafetyTest, NilAndNaNTableKeysAreRejected) {
	State lua(State::LibBase);
	const double nan = std::nan("");
	lua.createTable("t", [nan](Table& table) {
		EXPECT_THROW(table.setElement(nan, 1), std::invalid_argument);
		EXPECT_THROW(table.writeGeneric({{Generic(), Generic(1)}}), std::invalid_argument);
		EXPECT_THROW(table.writeGeneric({{Generic(nan), Generic(1)}}), std::invalid_argument);
		table.setElement("ok", 1);
	});
	EXPECT_EQ(lua.getStackSize(), 0);
	EXPECT_EQ(lua.loadAndExecuteScript("assert(t.ok == 1)"), Status::Ok);
}

// Host lookups of globals are raw: a script's metatable on _G is not run
// (its __index / __newindex would raise outside any pcall).
TEST(HostSafetyTest, GlobalsWithAMetatableDoNotRunScriptCode) {
	State lua(State::LibBase);
	lua.diagnostics.setLogger(nullptr);
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "function f() return 7 end "
	              "local trap = function(_, k) error('trap ' .. tostring(k)) end "
	              "setmetatable(_G, { __index = trap, __newindex = trap })"),
	          Status::Ok);
	EXPECT_EQ(lua.executeFunction("missing"), Status::FunctionNotFound);
	EXPECT_EQ(lua.variables.read<int>("missing"), std::nullopt);
	lua.variables.write("y", 5);
	lua.createTable("tbl", [](Table&) {});
	lua.registerMethod("g", [](State&) { return 0; });
	lua.registerNativeFunction("h", [](lua_State*) { return 0; });
	EXPECT_EQ(lua.executeFunction("f"), Status::Ok);
	EXPECT_EQ(lua.variables.read<int>("y"), 5);
	EXPECT_EQ(lua.getStackSize(), 0);

	// _G itself replaced by a non-table.
	ASSERT_EQ(lua.loadAndExecuteScript("rawset(_G, '_G', 5)"), Status::Ok);
	lua.overrideLuaFunction("print", [](lua_State*) { return 0; });
	EXPECT_EQ(lua.getStackSize(), 0);
}

// Table reads are raw: a script table's __index is not run by the host.
TEST(HostSafetyTest, TableReadsDoNotRunMetamethods) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "cfg = setmetatable({ n = 3 }, { __index = function() error('trap') end })"),
	          Status::Ok);
	bool nestedCalled = false;
	lua.variables.withTableDo("cfg", [&nestedCalled](Table& table) {
		int value = 0;
		EXPECT_FALSE(table.readValue("missing", value));
		EXPECT_TRUE(table.readValue("n", value));
		EXPECT_EQ(value, 3);
		table.withTableDo("missing", [&nestedCalled](Table&) { nestedCalled = true; });
	}, false);
	EXPECT_FALSE(nestedCalled);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// A callback that throws leaves the stack as it was before the call.
TEST(HostSafetyTest, ThrowingTableCallbacksKeepTheStackBalanced) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript("outer = { inner = {} }"), Status::Ok);
	lua.pushGlobalToStack("outer");
	const auto throwing = [](Table&) { throw std::runtime_error("from the callback"); };
	EXPECT_THROW(lua.variables.withTableDo(-1, [&throwing](Table& table) {
		table.withTableDo("inner", throwing);
	}), std::runtime_error);
	EXPECT_EQ(lua.getStackSize(), 1);
	lua.popStack(1);

	// Nested in a guarded call: no debug assertion while unwinding.
	EXPECT_THROW(lua.variables.withTableDo("outer", [&throwing](Table& table) {
		table.withTableDo("inner", throwing);
	}, false), std::runtime_error);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// A host call gets only LUA_MINSTACK free slots: arguments beyond that must
// grow the stack instead of writing past it.
TEST(HostSafetyTest, ManyHostCallArgumentsGrowTheStack) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "function sum(...) local t, s = { ... }, 0 for i = 1, #t do s = s + t[i] end return s end"),
	          Status::Ok);
	for (const std::size_t count : {std::size_t{100}, std::size_t{1000}}) {
		std::vector<std::int64_t> args(count);
		std::iota(args.begin(), args.end(), std::int64_t{1});
		const auto expected = static_cast<std::int64_t>(count * (count + 1) / 2);
		EXPECT_EQ(lua.executeFunctionWithArgsArrayReturning("sum", args.data(), args.size()), expected);
		EXPECT_EQ(lua.getStackSize(), 0);
	}

	// More than the stack can ever hold: reported, nothing pushed.
	auto& log = lua.diagnostics.installLogger<MemoryLogger>();
	const std::vector<int> tooMany(1100000, 1);
	EXPECT_EQ(lua.executeFunctionWithArgsArray("sum", tooMany.data(), tooMany.size()),
	          Status::StackOverflow);
	ASSERT_FALSE(log.entries().empty());
	EXPECT_EQ(log.entries().back().status, Status::StackOverflow);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// Room for many results is reserved too.
TEST(HostSafetyTest, ManyHostCallResultsGrowTheStack) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "function many() return 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, "
	              "16, 17, 18, 19, 20, 21, 22, 23, 24, 25 end"),
	          Status::Ok);
	using Many = std::tuple<int, int, int, int, int, int, int, int, int, int, int, int, int,
	                        int, int, int, int, int, int, int, int, int, int, int, int>;
	const auto result = lua.executeFunctionReturning<Many>("many");
	ASSERT_TRUE(result.has_value());
	EXPECT_EQ(std::get<0>(*result), 1);
	EXPECT_EQ(std::get<24>(*result), 25);
	EXPECT_EQ(lua.getStackSize(), 0);
}

// An argument push that throws takes the function and earlier arguments with it.
TEST(HostSafetyTest, ThrowingArgumentPushKeepsTheStackBalanced) {
	State lua(State::LibBase);
	ASSERT_EQ(lua.loadAndExecuteScript("function f() end"), Status::Ok);
	lua.pushGlobalToStack("f"); // unrelated value below the call
	const std::map<Generic, Generic> nanKey{{Generic(std::nan("")), Generic(1)}};
	EXPECT_THROW(lua.executeFunction("f", 1, 2, Generic(nanKey)), std::invalid_argument);
	EXPECT_EQ(lua.getStackSize(), 1);
	const Generic badArgs[] = {Generic(1), Generic(nanKey)};
	EXPECT_THROW(lua.executeFunctionWithArgsArray("f", badArgs, 2), std::invalid_argument);
	EXPECT_EQ(lua.getStackSize(), 1);
	lua.popStack(1);
}

struct MBase { int v = 1; };
struct MOther { int w = 2; };
struct MDerived : MBase, MOther {};

// Bookkeeping in a class metatable is reachable by scripts; a later binding
// from the host must not trust it, nor run a metatable the script attached.
TEST(HostSafetyTest, ScriptEditedClassMetatablesDoNotBreakLaterBindings) {
	State lua(State::LibBase | State::LibDebug);
	Metatable<MBase>::registerMetatable(lua);
	Metatable<MOther>::registerMetatable(lua);
	Metatable<MDerived>::registerMetatable(lua);
	lua.binding.base<MDerived, MBase>();
	lua.binding.constructor<MBase>("MBase");
	lua.binding.constructor<MDerived>("MDerived");
	ASSERT_EQ(lua.loadAndExecuteScript(
	              "local trap = function() error('trap') end "
	              "local mt = debug.getmetatable(MBase()) "
	              "mt.__luaembed_derived = mt.__luaembed_derived or {} "
	              "mt.__luaembed_derived[{}] = true "
	              "mt.__luaembed_derived[1] = true "
	              "setmetatable(mt.__getters, { __newindex = trap }) "
	              "setmetatable(mt, { __index = trap, __newindex = trap }) "
	              "debug.getmetatable(MDerived()).__luaembed_baseorder = { 'nope', {} }"),
	          Status::Ok);
	lua.binding.property<MBase, &MBase::v>("v");
	lua.binding.base<MDerived, MOther>();
	lua.binding.property<MOther, &MOther::w>("w");
	EXPECT_EQ(lua.loadAndExecuteScript("local d = MDerived() assert(d.v == 1 and d.w == 2)"),
	          Status::Ok);
	EXPECT_EQ(lua.getStackSize(), 0);
}

} // namespace
} // namespace Lua
