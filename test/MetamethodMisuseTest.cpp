#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/ArrayView.hpp>

#include "TestSupport.hpp"

#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Scripts can reach every C function luaembed installs (getmetatable, and with
// the debug library the registry) and call it with anything. Whatever they
// pass, the worst outcome must be a Lua error: no crash, no double
// destruction, no use-after-free (the sanitizer CI job runs this too).

namespace {

struct Victim {
	inline static int alive = 0;
	std::recursive_mutex m;
	int value = 0;
	Victim() { ++alive; }
	Victim(const Victim& other) : value(other.value) { ++alive; }
	~Victim() { --alive; }
	Victim operator+(const Victim& rhs) const {
		Victim r;
		r.value = value + rhs.value;
		return r;
	}
	bool operator==(const Victim& rhs) const { return value == rhs.value; }
	void inc() { ++value; }
	int get() const { return value; }
};

struct Heir : Victim {
	int extra = 7;
	int getExtra() const { return extra; }
};

enum class Mode { A = 1, B = 2 };

Victim g_static;
std::reference_wrapper<Victim> staticRef() { return std::ref(g_static); }
int modeValue(Mode m) { return static_cast<int>(m); }

} // namespace

template <>
struct Lua::Synchronize<Victim> {
	static std::recursive_mutex& mutex(Victim& v) { return v.m; }
};

namespace Lua {
namespace {

using Status = LuaError::Status;

std::string lastMessage(MemoryLogger& log) {
	return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
}

// The call about to be made, reported if the test fails: gtest turns a
// Windows access violation into a failure, so a crash names its call.
std::string g_lastCall;
int traceCall(lua_State* L) {
	g_lastCall = luaL_optstring(L, 1, "?");
	return 0;
}

class MetamethodMisuseTest : public ::testing::Test {
protected:
	void SetUp() override {
		Victim::alive = 0;
		g_lastCall.clear();
	}
	void TearDown() override {
		if (HasFailure()) std::fprintf(stderr, "last call: %s\n", g_lastCall.c_str());
	}

	static void bind(State& lua) {
		Metatable<Victim>::registerMetatable(lua);
		Metatable<Heir>::registerMetatable(lua);
		lua.binding.base<Heir, Victim>();
		lua.binding.constructor<Victim>("Victim");
		lua.binding.method<Victim, &Victim::inc>("inc");
		lua.binding.method<Victim, &Victim::get>("get");
		lua.binding.property<Victim, &Victim::value>("value");
		lua.binding.lockGuard<Victim>("locked");
		lua.binding.staticFunction<&staticRef>("Victim", "ref");
		lua.binding.constructor<Heir>("Heir");
		lua.binding.method<Heir, &Heir::getExtra>("getExtra");
		lua.binding.property<Heir, &Heir::extra>("extra");
		lua.binding.enumeration<Mode>("Mode", {{"A", Mode::A}, {"B", Mode::B}});
		lua.binding.staticFunction<&modeValue>("Mode", "value");
	}
};

// Calls every C function reachable from the registry and the bound objects'
// metatables with hostile arguments, then uses the objects normally.
TEST_F(MetamethodMisuseTest, EveryReachableFunctionSurvivesHostileArguments) {
	{
		State lua(State::LibBase | State::LibTable | State::LibString | State::LibMath | State::LibDebug);
		MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
		bind(lua);
		lua.registerNativeFunction("trace", traceCall);
		// One value of each kind luaembed hands to scripts.
		std::vector<int> buffer{1, 2, 3};
		const std::vector<double> constBuffer{1.5, 2.5};
		ArrayView<int> view(buffer);
		ArrayView<const double> constView(constBuffer);
		lua.variables.write("view", view);
		lua.variables.write("constView", constView);
		lua.variables.write("shared", std::make_shared<Victim>());
		std::string longText(100, 'x');
#if LUAEMBED_HAS_EXTERNAL_STRINGS
		lua.pushExternalString(longText);
		lua.transferOwnership(std::move(longText));
		lua.popStack(1);
#else
		lua.transferOwnership(std::move(longText));
#endif

		const char* src = R"(
			local objects = {
				Victim(), Heir(), Victim.ref(), shared, view, constView,
				Victim():locked(), Mode.A,
			}
			local args = { 0, 1.5, "s", {}, true, print, coroutine and coroutine.running() or nil }
			for _, o in ipairs(objects) do args[#args + 1] = o end

			-- Collect C functions: registry (minus _G and loaded libraries),
			-- the objects' metatables and the bound class/enum tables.
			local reg = debug.getregistry()
			local skip = { [_G] = true, [reg._LOADED or 0] = true }
			local functions, seen, where = {}, {}, {}
			local function collect(v, depth, path)
				if v == nil or seen[v] then return end
				seen[v] = true
				if type(v) == "function" then
					if debug.getinfo(v, "S").what == "C" then
						functions[#functions + 1] = v
						where[v] = path
					end
				elseif type(v) == "table" and not skip[v] and depth < 4 then
					for k, x in next, v do collect(x, depth + 1, path .. "." .. tostring(k)) end
					collect(debug.getmetatable(v), depth + 1, path .. "<mt>")
				end
			end
			collect(reg, 0, "reg")
			for i, o in ipairs(objects) do collect(debug.getmetatable(o), 1, "obj" .. i .. "<mt>") end
			for _, name in ipairs({ "Victim", "Heir", "Mode" }) do collect(_G[name], 1, name) end

			local calls = 0
			for _, f in ipairs(functions) do
				local w = where[f]
				trace(w .. " []")
				pcall(f)
				pcall(f, nil)
				for i, a in ipairs(args) do
					trace(w .. " [" .. i .. "]")
					pcall(f, a)
					pcall(f, a, a)
					for j, b in ipairs(args) do
						trace(w .. " [" .. i .. ", " .. j .. "]")
						pcall(f, a, b)
					end
					trace(w .. " [" .. i .. ", 'value', 5 / 1, 5]")
					pcall(f, a, "value", 5)
					pcall(f, a, 1, 5)
					calls = calls + 1
				end
			end
			assert(calls > 0 and #functions > 10, "found only " .. #functions .. " functions")

			-- Everything still works.
			local v = Victim()
			v:inc()
			assert(v:get() == 1 and (v + v).value == 2)
			local h = Heir()
			assert(h:getExtra() == 7 and h:get() == 0)
			-- (the calls above may legitimately have written view[1])
			assert(math.type(view[1]) == "integer" and constView[2] == 2.5 and #view == 3)
			assert(Mode.value(Mode.B) == 2)
			do local g <close> = v:locked(); v:inc() end
			assert(v.value == 2)
			collectgarbage()
			collectgarbage()
		)";
		ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log);
	}
	EXPECT_EQ(Victim::alive, 0);
}

TEST_F(MetamethodMisuseTest, ManualGcCallsDoNotDestroy) {
	{
		State lua(State::LibBase | State::LibDebug);
		MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
		bind(lua);
		std::vector<int> buffer{4, 5};
		ArrayView<int> view(buffer);
		lua.variables.write("view", view);
		const char* src = R"(
			local v = Victim()
			v:inc()
			local gc = debug.getmetatable(v).__gc
			gc(v); gc(v)
			assert(v:get() == 1, "object destroyed by a manual __gc call")

			local h = Heir()
			debug.getmetatable(h).__gc(h)
			assert(h:getExtra() == 7)

			local s = shared
			debug.getmetatable(s).__gc(s)
			assert(s:get() == 0)

			local vgc = debug.getmetatable(view).__gc
			vgc(view)
			assert(view[2] == 5)

			-- A stolen __gc on another value is a no-op when that value is
			-- finalized.
			setmetatable({}, { __gc = gc })
			setmetatable({}, { __gc = vgc })
			collectgarbage()
			assert(v:get() == 1 and h:getExtra() == 7 and view[1] == 4)
		)";
		lua.variables.write("shared", std::make_shared<Victim>());
		ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log);
		EXPECT_EQ(Victim::alive, 3);
	}
	EXPECT_EQ(Victim::alive, 0);
}

// A bound class's metatable is reachable (debug.getmetatable), so it must not
// hold anything luaembed calls through: no function pointers, no raw byte blocks.
TEST_F(MetamethodMisuseTest, ClassMetatablesHoldNoRawPointers) {
	State lua(State::LibBase | State::LibDebug);
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();
	bind(lua);
	const char* src = R"(
		local h = Heir()
		assert(h:get() == 0) -- base method through the cast path (fills the cast cache)
		local seen = {}
		local function scan(t, path)
			if seen[t] then return end
			seen[t] = true
			for k, v in next, t do
				local where = path .. "." .. tostring(k)
				assert(type(v) ~= "userdata", "raw pointer or block at " .. where)
				if type(v) == "table" then scan(v, where) end
			end
			local mt = debug.getmetatable(t)
			if type(mt) == "table" then scan(mt, path .. "<mt>") end
		end
		scan(debug.getmetatable(h), "Heir")
		scan(debug.getmetatable(Victim()), "Victim")

		-- Replacing what is reachable changes behaviour at most.
		local mt = debug.getmetatable(h)
		for k in pairs(mt) do if k ~= "__gc" then mt[k] = nil end end
		assert(not pcall(function() return h:get() end))
	)";
	ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(log);
}

TEST_F(MetamethodMisuseTest, FinalizersStillRunDuringAHook) {
	{
		State lua(State::LibBase | State::LibDebug);
		bind(lua);
		// Finalizers that run while a hook is active must still destroy.
		const char* src = R"(
			debug.sethook(function() collectgarbage() end, "", 1)
			for i = 1, 20 do Victim() end
			debug.sethook()
			collectgarbage()
		)";
		ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok);
		EXPECT_EQ(Victim::alive, 0);
	}
	EXPECT_EQ(Victim::alive, 0);
}

} // namespace
} // namespace Lua
