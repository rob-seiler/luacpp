#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/Validity.hpp>

#include "TestSupport.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Collections with dynamic lookup: Bind::indexer / newIndexer / keys /
// length, and Lua::Validity (#104).

namespace Lua {
namespace {

using Status = LuaError::Status;

struct Module {
	std::string id;
	int address = 0;
};

// station.modules: by id or by address, pairs by id only.
struct Modules {
	std::vector<Module> list{{"press-1", 0x12}, {"feeder", 0x20}};
	int lookups = 0;

	std::optional<Module> byId(const std::string& id) {
		++lookups;
		for (const Module& m : list) {
			if (m.id == id) return m;
		}
		return std::nullopt;
	}
	std::optional<Module> byAddress(std::int64_t address) {
		for (const Module& m : list) {
			if (m.address == address) return m;
		}
		return std::nullopt;
	}
	std::vector<std::string> ids() const {
		std::vector<std::string> result;
		for (const Module& m : list) result.push_back(m.id);
		return result;
	}
	std::size_t count() const { return list.size(); }
	std::string describe() const { return "modules"; }
};

// station.variables: read and written by name, any other key through Generic.
struct Variables {
	std::map<std::string, double> values{{"speed", 1.5}};
	std::string lastOther;

	std::optional<double> get(std::string_view name) const {
		auto it = values.find(std::string(name));
		return it == values.end() ? std::nullopt : std::optional<double>(it->second);
	}
	void set(const std::string& name, double value) { values[name] = value; }
	std::optional<std::string> other(const Generic& key) {
		lastOther = key.toString();
		return "other:" + lastOther;
	}
};

struct Program {
	std::string name = "main";
	bool loaded = true;
	int step = 3;

	int run() const { return step; }
	std::optional<int> current(std::int64_t i) const {
		if (i < 1 || i > size()) return std::nullopt;
		return static_cast<int>(i) * step;
	}
	int size() const { return 2; }
	std::vector<std::int64_t> steps() const { return {1, 2}; }
};

struct Base {
	std::optional<std::string> lookup(const std::string& key) const { return "base:" + key; }
};
struct Derived : Base {};

} // namespace

template <>
struct Validity<Program> {
	static void check(const Program& p) {
		if (!p.loaded) throw ScriptError("program '" + p.name + "' is no longer loaded");
	}
};

namespace {

struct CollectionBindingTest : ::testing::Test {
	State lua{State::LibBase | State::LibTable};
	MemoryLogger& log = lua.diagnostics.installLogger<MemoryLogger>();

	std::string lastMessage() {
		return log.entries().empty() ? std::string{} : log.entries().back().message.raw();
	}
	void run(const char* src) { ASSERT_EQ(lua.loadAndExecuteScript(src), Status::Ok) << lastMessage(); }

	void bindModules(Modules& modules) {
		Metatable<Module>::registerMetatable(lua);
		lua.binding.property<Module, &Module::id>("id");
		lua.binding.property<Module, &Module::address>("address");
		Metatable<Modules>::registerMetatable(lua);
		lua.binding.method<Modules, &Modules::describe>("describe");
		lua.binding.indexer<Modules, &Modules::byId>();
		lua.binding.indexer<Modules, &Modules::byAddress>();
		lua.binding.keys<Modules, &Modules::ids>();
		lua.binding.length<Modules, &Modules::count>();
		lua.variables.write("modules", std::ref(modules));
	}
};

TEST_F(CollectionBindingTest, StringAndIntegerKeysPickTheirIndexer) {
	Modules modules;
	bindModules(modules);
	run(R"(
		assert(modules["press-1"].address == 0x12)
		assert(modules[0x20].id == "feeder")
		assert(modules[32.0].id == "feeder")    -- integer value
		assert(modules["missing"] == nil)
		assert(modules[99] == nil)
		assert(modules[1.5] == nil)              -- no integer, no Generic indexer
		assert(modules[true] == nil)
	)");
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(CollectionBindingTest, MembersComeBeforeKeys) {
	Modules modules;
	bindModules(modules);
	modules.list.push_back({"describe", 1});
	run(R"(
		assert(modules:describe() == "modules")
		assert(type(modules.describe) == "function")   -- the method, not the module
	)");
	EXPECT_EQ(modules.lookups, 0);
}

TEST_F(CollectionBindingTest, PairsIteratesTheKeyList) {
	Modules modules;
	bindModules(modules);
	run(R"(
		ids = {}
		for id, m in pairs(modules) do ids[#ids + 1] = id .. "=" .. m.address end
		assert(#ids == 2 and ids[1] == "press-1=18" and ids[2] == "feeder=32", table.concat(ids, ","))
	)");
}

TEST_F(CollectionBindingTest, PairsSkipsKeysGoneDuringTheLoop) {
	Modules modules;
	bindModules(modules);
	lua.registerMethod("removeFeeder", [&modules](State&) {
		modules.list.pop_back();
		return 0;
	});
	run(R"(
		seen = 0
		for id in pairs(modules) do
			seen = seen + 1
			removeFeeder()
		end
		assert(seen == 1)
	)");
}

TEST_F(CollectionBindingTest, LengthAndIpairs) {
	Modules modules;
	bindModules(modules);
	Metatable<Program>::registerMetatable(lua);
	lua.binding.indexer<Program, &Program::current>();
	lua.binding.length<Program, &Program::size>();
	Program program;
	lua.variables.write("program", std::ref(program));
	run(R"(
		assert(#modules == 2)
		assert(#program == 2)
		local sum = 0
		for i, v in ipairs(program) do sum = sum + v end   -- 3 + 6, stops at program[3] == nil
		assert(sum == 9)
	)");
}

TEST_F(CollectionBindingTest, NewIndexerAndGenericFallback) {
	Metatable<Variables>::registerMetatable(lua);
	lua.binding.indexer<Variables, &Variables::get>();
	lua.binding.indexer<Variables, &Variables::other>();
	lua.binding.newIndexer<Variables, &Variables::set>();
	Variables vars;
	lua.variables.write("vars", std::ref(vars));
	run(R"(
		assert(vars.speed == 1.5)
		vars.speed = 2.5
		vars["force"] = 10
		assert(vars.speed == 2.5 and vars.force == 10)
		assert(vars.missing == nil)                  -- string key: the string indexer only
		assert(vars[7] == "other:7")                 -- no integer indexer: Generic
		assert(vars[true] == "other:true")
	)");
	EXPECT_DOUBLE_EQ(vars.values["force"], 10.0);

	EXPECT_EQ(lua.loadAndExecuteScript("vars.speed = 'fast'"), Status::RuntimeError);
	EXPECT_EQ(lua.loadAndExecuteScript("vars[1] = 2"), Status::RuntimeError); // no assigner for integers
	EXPECT_NE(lastMessage().find("unknown property"), std::string::npos) << lastMessage();
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(CollectionBindingTest, IndexerIsInherited) {
	Metatable<Base>::registerMetatable(lua);
	Metatable<Derived>::registerMetatable(lua);
	lua.binding.base<Derived, Base>();
	lua.binding.indexer<Base, &Base::lookup>();
	Derived d;
	lua.variables.write("d", std::ref(d));
	run(R"(assert(d.anything == "base:anything"))");
}

TEST_F(CollectionBindingTest, InvalidObjectRefusesEveryAccessWithTheHostMessage) {
	Metatable<Program>::registerMetatable(lua);
	lua.binding.method<Program, &Program::run>("run");
	lua.binding.property<Program, &Program::step>("step");
	lua.binding.indexer<Program, &Program::current>();
	lua.binding.keys<Program, &Program::steps>();
	lua.binding.length<Program, &Program::size>();
	Program program;
	lua.variables.write("loadedProgram", std::ref(program));
	run("assert(loadedProgram:run() == 3 and loadedProgram.step == 3 and loadedProgram[2] == 6)");

	program.loaded = false;
	const char* accesses[] = {
		"\nloadedProgram:run()",
		"\nlocal s = loadedProgram.step",
		"\nloadedProgram.step = 4",
		"\nlocal v = loadedProgram[1]",
		"\nlocal n = #loadedProgram",
	};
	for (const char* access : accesses) {
		std::optional<LuaRef> chunk = lua.load(access, "=script");
		ASSERT_TRUE(chunk.has_value());
		EXPECT_EQ(lua.executeFunction(*chunk), Status::RuntimeError) << access;
		EXPECT_NE(lastMessage().find("script:2: program 'main' is no longer loaded"), std::string::npos)
		    << access << " -> " << lastMessage();
	}
	EXPECT_EQ(lua.loadAndExecuteScript("for k in pairs(loadedProgram) do end"), Status::RuntimeError);
	EXPECT_NE(lastMessage().find("no longer loaded"), std::string::npos) << lastMessage();
	EXPECT_EQ(program.step, 3);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(CollectionBindingTest, UnregisteredClassThrows) {
	EXPECT_THROW((lua.binding.indexer<Modules, &Modules::byId>()), std::runtime_error);
	EXPECT_THROW((lua.binding.length<Modules, &Modules::count>()), std::runtime_error);
}

} // namespace
} // namespace Lua
