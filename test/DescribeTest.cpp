#include <gtest/gtest.h>

#include <luaembed/Bind.hpp>
#include <luaembed/State.hpp>

#include "TestSupport.hpp"

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

// Lua::Describe<T> and binding.add: classes and enums registered by their
// description.
namespace LuaDescribeTest {

enum class Mood { Idle, Chasing };
enum class Flag : unsigned { A = 1, B = 2 };

struct Vec {
	double x = 0;
	double y = 0;
	Vec() = default;
	Vec(double ax, double ay) : x(ax), y(ay) {}
	Vec operator+(const Vec& o) const { return {x + o.x, y + o.y}; }
};

struct Entity {
	virtual ~Entity() = default;
	std::string name = "?";
	Vec pos;
	virtual std::string describe() const { return "entity " + name; }
};

struct Enemy : Entity {
	Enemy(std::string n, int s) : strength(s) { name = std::move(n); }
	std::string describe() const override { return "enemy " + name; }
	void hit(int damage) { strength -= damage; }
	int strength;
	Mood mood = Mood::Idle;
	Flag flags = Flag::A;
};
struct Boss : Enemy {
	Boss() : Enemy("Boss", 50) {}
};

int enemyRuns = 0;
int entityRuns = 0;
int failuresLeft = 0;

struct Fragile {
	int value() const { return 3; }
};

int limit() { return 9; }
std::string moodName(Mood mood) { return mood == Mood::Idle ? "idle" : "chasing"; }

} // namespace LuaDescribeTest

template <>
struct Lua::Describe<LuaDescribeTest::Mood> {
	static constexpr const char* name = "Mood";
	static constexpr std::pair<const char*, LuaDescribeTest::Mood> values[] = {
	    {"Idle", LuaDescribeTest::Mood::Idle}, {"Chasing", LuaDescribeTest::Mood::Chasing}};
};

template <>
struct Lua::Describe<LuaDescribeTest::Flag> {
	static constexpr const char* name = "Flag";
	static constexpr std::pair<const char*, LuaDescribeTest::Flag> values[] = {
	    {"A", LuaDescribeTest::Flag::A}, {"B", LuaDescribeTest::Flag::B}};
	static constexpr Lua::EnumCheck check = Lua::EnumCheck::None;
};

template <>
struct Lua::Describe<LuaDescribeTest::Vec> {
	using Vec = LuaDescribeTest::Vec;
	static constexpr const char* name = "Vec";
	static void members(Lua::Metatable<Vec>& mt) {
		mt.constructor<Lua::Args<>, Lua::Args<double, double>>();
		mt.property<&Vec::x>("x");
		mt.property<&Vec::y>("y");
	}
};

template <>
struct Lua::Describe<LuaDescribeTest::Entity> {
	using Entity = LuaDescribeTest::Entity;
	static constexpr const char* name = "Entity";
	static void members(Lua::Metatable<Entity>& mt) {
		++LuaDescribeTest::entityRuns;
		mt.property<&Entity::name>("name");
		mt.property<&Entity::pos>("pos");
		mt.method<&Entity::describe>("describe");
	}
};

template <>
struct Lua::Describe<LuaDescribeTest::Enemy> {
	using Enemy = LuaDescribeTest::Enemy;
	static constexpr const char* name = "Enemy";
	using Bases = Lua::Bases<LuaDescribeTest::Entity>;
	static void members(Lua::Metatable<Enemy>& mt) {
		++LuaDescribeTest::enemyRuns;
		mt.staticFunction<&LuaDescribeTest::limit>("limit"); // before the constructor
		mt.constructor<std::string, int>();
		mt.property<&Enemy::strength>("strength");
		mt.property<&Enemy::mood>("mood");
		mt.property<&Enemy::flags>("flags");
		mt.method<&Enemy::hit>("hit");
	}
};

template <>
struct Lua::Describe<LuaDescribeTest::Boss> {
	static constexpr const char* name = "Boss";
	using Bases = Lua::Bases<LuaDescribeTest::Enemy>;
	static void members(Lua::Metatable<LuaDescribeTest::Boss>& mt) { mt.constructor(); }
};

template <>
struct Lua::Describe<LuaDescribeTest::Fragile> {
	static constexpr const char* name = "Fragile";
	static void members(Lua::Metatable<LuaDescribeTest::Fragile>& mt) {
		mt.constructor();
		if (LuaDescribeTest::failuresLeft-- > 0) throw std::runtime_error("not yet");
		mt.method<&LuaDescribeTest::Fragile::value>("value");
	}
};

namespace Lua {
namespace {

using namespace LuaDescribeTest;

class DescribeTest : public ::testing::Test {
protected:
	void SetUp() override { enemyRuns = entityRuns = failuresLeft = 0; }
	void run(const char* source) {
		ASSERT_EQ(lua.loadAndExecuteScript(source), LuaError::Status::Ok) << source;
	}
	std::string error(const char* source) {
		run((std::string("ok, err = pcall(function() ") + source + " end)").c_str());
		EXPECT_FALSE(readVar<bool>(lua, "ok")) << source;
		return readVar<std::string>(lua, "err");
	}
	State lua{State::LibBase};
};

TEST_F(DescribeTest, AddRegistersAClassWithItsBases) {
	lua.binding.add<Vec, Enemy, Mood, Flag>(); // Entity comes along
	run(R"(
		wolf = Enemy("Wolf", 10)
		wolf:hit(3)
		wolf.pos = Vec(1, 2) + Vec(3, 4)
		wolf.mood = Mood.Chasing
		strength, name, text, x = wolf.strength, wolf.name, wolf:describe(), wolf.pos.x
	)");
	EXPECT_EQ(readVar<int>(lua, "strength"), 7);
	EXPECT_EQ(readVar<std::string>(lua, "name"), "Wolf");
	EXPECT_EQ(readVar<std::string>(lua, "text"), "enemy Wolf");
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "x"), 4.0);
	EXPECT_EQ(readVar<Entity*>(lua, "wolf")->name, "Wolf"); // a base conversion
	EXPECT_EQ(readVar<Enemy*>(lua, "wolf")->mood, Mood::Chasing);
	EXPECT_EQ(lua.getStackSize(), 0);
}

TEST_F(DescribeTest, BasesAreAddedRecursivelyAndOnce) {
	lua.binding.add<Boss, Vec, Enemy, Entity>();
	lua.binding.add<Boss>();
	EXPECT_EQ(enemyRuns, 1);
	EXPECT_EQ(entityRuns, 1);
	run("b = Boss() text, s = b:describe(), b.strength");
	EXPECT_EQ(readVar<std::string>(lua, "text"), "enemy Boss");
	EXPECT_EQ(readVar<int>(lua, "s"), 50);
	run("noTable = Entity == nil"); // no constructor, no statics
	EXPECT_TRUE(readVar<bool>(lua, "noTable"));
}

TEST_F(DescribeTest, EveryStateIsItsOwn) {
	lua.binding.add<Enemy>();
	State other(State::LibBase);
	other.binding.add<Enemy>();
	EXPECT_EQ(enemyRuns, 2);
	EXPECT_EQ(other.loadAndExecuteScript("e = Enemy('a', 1)"), LuaError::Status::Ok);
	State wrapper(lua.getState()); // the same VM
	wrapper.binding.add<Enemy>();
	EXPECT_EQ(enemyRuns, 2);
}

TEST_F(DescribeTest, AddingAgainKeepsWhatScriptsAndHostAdded) {
	lua.binding.add<Enemy, Mood>();
	lua.binding.function<&moodName>("Mood", "text");
	run("Enemy.extra = 5");
	lua.binding.add<Enemy, Mood>();
	run("extra, limit, text = Enemy.extra, Enemy.limit(), Mood.text(Mood.Chasing)");
	EXPECT_EQ(readVar<int>(lua, "extra"), 5);
	EXPECT_EQ(readVar<int>(lua, "limit"), 9);
	EXPECT_EQ(readVar<std::string>(lua, "text"), "chasing");
}

TEST_F(DescribeTest, AFailedDescriptionCanBeAddedAgain) {
	failuresLeft = 1;
	EXPECT_THROW(lua.binding.add<Fragile>(), std::runtime_error);
	EXPECT_EQ(lua.getStackSize(), 0);
	lua.binding.add<Fragile>();
	run("v = Fragile():value()");
	EXPECT_EQ(readVar<int>(lua, "v"), 3);
}

TEST_F(DescribeTest, EnumValuesAreCheckedUnlessSwitchedOff) {
	lua.binding.add<Enemy, Mood, Flag>();
	run("e = Enemy('a', 1) e.flags = Flag.A | Flag.B");
	EXPECT_EQ(static_cast<unsigned>(readVar<Enemy*>(lua, "e")->flags), 3u);
	EXPECT_NE(error("e.mood = 7").find("Mood"), std::string::npos);
}

TEST_F(DescribeTest, TypeAndAddCombine) {
	auto mt = lua.binding.type<Vec>("Vec");
	mt.staticField("Dimensions", 2);
	lua.binding.add<Vec>();
	run("d, x = Vec.Dimensions, Vec(3, 4).x");
	EXPECT_EQ(readVar<int>(lua, "d"), 2);
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "x"), 3.0);
}

// A type a member uses is not added along: using it names what is missing.
TEST_F(DescribeTest, AMissingPropertyTypeIsNamed) {
	lua.binding.add<Enemy>();
	run("e = Enemy('a', 1)");
	const std::string message = error("local p = e.pos");
	EXPECT_NE(message.find("Vec' is not registered; call lua.binding.add<"), std::string::npos) << message;
	EXPECT_EQ(message.find("luaembed.LuaDescribeTest"), std::string::npos) << message;

	lua.binding.add<Vec>(); // later is fine
	run("x = e.pos.x");
	EXPECT_DOUBLE_EQ(readVar<double>(lua, "x"), 0.0);
}

TEST_F(DescribeTest, HostWritesOfAnUnregisteredClassThrow) {
	Vec vec;
	EXPECT_THROW(lua.variables.write("v", std::ref(vec)), std::logic_error);
	auto shared = std::make_shared<Vec>();
	EXPECT_THROW(lua.variables.write("v", shared), std::logic_error);
	EXPECT_EQ(shared.use_count(), 1);
	EXPECT_EQ(lua.getStackSize(), 0);

	lua.binding.add<Vec>();
	lua.variables.write("v", shared);
	run("v.x = 6");
	EXPECT_DOUBLE_EQ(shared->x, 6.0);
}

TEST_F(DescribeTest, CreateObjectLeavesTheObjectOnTheStack) {
	lua.binding.add<Vec>();
	Vec* created = lua.createObject<Vec>(1.0, 2.0);
	EXPECT_EQ(lua.getStackSize(), 1);
	EXPECT_EQ(lua.getStackValue<Vec*>(-1), created);
	lua.popStack(1);
}

} // namespace
} // namespace Lua
