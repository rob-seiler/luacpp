#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <functional>
#include <optional>
#include <string>

// std::reference_wrapper<T>: explicit non-owning references to bound objects.

namespace Lua {
namespace {

struct Config {
	inline static int alive = 0;
	int volume = 3;
	std::string name = "cfg";
	Config() { ++alive; }
	Config(const Config& o) : volume(o.volume), name(o.name) { ++alive; }
	~Config() { --alive; }
};

struct Special : Config { int extra = 1; };

Config g_config;
Special g_special;

Config&                         configCopy()  { return g_config; }          // copied (free function)
std::reference_wrapper<Config>  configRef()   { return std::ref(g_config); }
std::reference_wrapper<const Config> configConstRef() { return std::cref(g_config); }
std::optional<std::reference_wrapper<Config>> maybeConfig(bool give) {
	if (give) return std::ref(g_config);
	return std::nullopt;
}
int volumeOf(std::reference_wrapper<const Config> c) { return c.get().volume; }
void bump(std::reference_wrapper<Config> c) { ++c.get().volume; }

struct Settings {
	Config audio;
	std::reference_wrapper<Config> audioRef() { return std::ref(audio); }
	std::optional<std::reference_wrapper<Config>> maybeAudio() { return std::ref(audio); }
};

class ReferenceWrapperTest : public ::testing::Test {
protected:
	void SetUp() override {
		g_config.volume = 3;
		g_special.volume = 7;
	}
	static void bind(State& lua) {
		Metatable<Config>::registerMetatable(lua);
		Metatable<Special>::registerMetatable(lua);
		Metatable<Settings>::registerMetatable(lua);
		lua.binding.base<Special, Config>();
		lua.binding.constructor<Config>("Config");
		lua.binding.property<Config, &Config::volume>("volume");
		lua.binding.property<Config, &Config::name>("name");
		lua.binding.staticFunction<&configCopy>("Config", "copy");
		lua.binding.staticFunction<&configRef>("Config", "ref");
		lua.binding.staticFunction<&configConstRef>("Config", "cref");
		lua.binding.staticFunction<&maybeConfig>("Config", "maybe");
		lua.binding.staticFunction<&volumeOf>("Config", "volumeOf");
		lua.binding.staticFunction<&bump>("Config", "bump");
		lua.binding.constructor<Settings>("Settings");
		lua.binding.method<Settings, &Settings::audioRef>("audioRef");
		lua.binding.method<Settings, &Settings::maybeAudio>("maybeAudio");
	}
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
	static void collect(State& lua) { run(lua, "collectgarbage(); collectgarbage()"); }
};

TEST_F(ReferenceWrapperTest, FreeFunctionResultIsAReferenceNotACopy) {
	State lua(State::LibBase);
	bind(lua);
	const int before = Config::alive;
	run(lua, R"(
		Config.copy().volume = 10     -- T& from a free function: a copy
		Config.ref().volume = 5       -- reference_wrapper: the real object
		Config.cref().name = "lua"    -- Lua has no const
	)");
	EXPECT_EQ(g_config.volume, 5);
	EXPECT_EQ(g_config.name, "lua");
	collect(lua);
	EXPECT_EQ(Config::alive, before) << "collecting a reference never destroys the object";
}

TEST_F(ReferenceWrapperTest, VariablesWrite) {
	State lua(State::LibBase);
	bind(lua);
	lua.variables.write("cfg", std::ref(g_config));
	run(lua, "cfg.volume = 9; v = cfg.volume");
	EXPECT_EQ(g_config.volume, 9);
	EXPECT_EQ(readVar<int>(lua, "v"), 9);

	auto back = lua.variables.read<std::reference_wrapper<Config>>("cfg");
	ASSERT_TRUE(back.has_value());
	EXPECT_EQ(&back->get(), &g_config);
	EXPECT_EQ(lua.variables.read<Config*>("cfg"), std::optional<Config*>(&g_config));
}

TEST_F(ReferenceWrapperTest, OptionalReferenceIsNullable) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "a = Config.maybe(true); b = Config.maybe(false); a.volume = 4; isNil = b == nil");
	EXPECT_EQ(g_config.volume, 4);
	EXPECT_TRUE(readVar<bool>(lua, "isNil"));
}

TEST_F(ReferenceWrapperTest, ParametersReferToTheLuaObject) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		c = Config()
		Config.bump(c); Config.bump(c)
		v = Config.volumeOf(c)
		Config.bump(Config.ref())
	)");
	EXPECT_EQ(readVar<int>(lua, "v"), 5);
	EXPECT_EQ(g_config.volume, 4);
}

TEST_F(ReferenceWrapperTest, DerivedObjectsConvert) {
	State lua(State::LibBase);
	bind(lua);
	lua.variables.write("s", std::ref(g_special));
	run(lua, "Config.bump(s); v = Config.volumeOf(s)");
	EXPECT_EQ(g_special.volume, 8);
	EXPECT_EQ(readVar<int>(lua, "v"), 8);
}

TEST_F(ReferenceWrapperTest, MethodResultIsAnchoredToSelf) {
	State lua(State::LibBase);
	bind(lua);
	const int before = Config::alive;
	run(lua, R"(
		a = Settings():audioRef()   -- the Settings is only reachable through a
		collectgarbage(); collectgarbage()
		a.volume = 11               -- still valid: the reference anchors it
		v = a.volume
	)");
	EXPECT_EQ(readVar<int>(lua, "v"), 11);
	EXPECT_EQ(Config::alive, before + 1); // Settings::audio alive
	run(lua, "a = nil");
	collect(lua);
	EXPECT_EQ(Config::alive, before);
}

TEST_F(ReferenceWrapperTest, OptionalMethodResultIsAnchoredToSelf) {
	State lua(State::LibBase);
	bind(lua);
	const int before = Config::alive;
	run(lua, R"(
		a = Settings():maybeAudio()
		collectgarbage(); collectgarbage()
		a.volume = 12
		v = a.volume
	)");
	EXPECT_EQ(readVar<int>(lua, "v"), 12);
	EXPECT_EQ(Config::alive, before + 1);
}

TEST_F(ReferenceWrapperTest, WrongTypeIsRejected) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "ok = pcall(Config.bump, Settings())");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	run(lua, "notCfg = Settings()");
	EXPECT_EQ(lua.variables.read<std::reference_wrapper<Config>>("notCfg"), std::nullopt);
}

} // namespace
} // namespace Lua
