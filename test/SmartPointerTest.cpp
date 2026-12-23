#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <memory>
#include <stdexcept>
#include <string>

// std::shared_ptr / std::unique_ptr / std::weak_ptr of bound classes.

namespace Lua {
namespace {

struct Enemy : std::enable_shared_from_this<Enemy> {
	inline static int alive = 0;
	std::string name;
	int hp = 10;
	explicit Enemy(std::string n = "enemy") : name(std::move(n)) { ++alive; }
	Enemy(const Enemy& o) : std::enable_shared_from_this<Enemy>(), name(o.name), hp(o.hp) { ++alive; }
	virtual ~Enemy() { --alive; }
	void hit(int d) { hp -= d; }
	std::shared_ptr<Enemy> self() { return shared_from_this(); }
};

struct Boss : Enemy {
	explicit Boss(std::string n = "boss") : Enemy(std::move(n)) {}
	int rage = 3;
};

struct Engine { int power = 5; };
struct Ship {
	std::unique_ptr<Engine> engine = std::make_unique<Engine>();
	std::shared_ptr<Enemy> target;
	const std::unique_ptr<Engine>& getEngine() const { return engine; }
};

// Host-side state the bound functions talk to.
std::shared_ptr<Enemy> g_kept;
std::weak_ptr<Enemy> g_watched;
long g_useCountInside = 0;
int g_deleted = 0;

std::shared_ptr<Enemy> spawn(std::string name) { return std::make_shared<Enemy>(std::move(name)); }
std::shared_ptr<Enemy> kept() { return g_kept; }
std::shared_ptr<Boss>  spawnBoss() { return std::make_shared<Boss>(); }
std::unique_ptr<Enemy> craft() { return std::make_unique<Enemy>("crafted"); }
void track(std::shared_ptr<Enemy> e) { g_kept = std::move(e); }
void inspect(const std::shared_ptr<Enemy>& e) { g_useCountInside = e.use_count(); }
void watch(std::weak_ptr<Enemy> e) { g_watched = std::move(e); }
bool isNull(std::shared_ptr<Enemy> e) { return e == nullptr; }

Enemy g_static{"static"};
std::shared_ptr<Enemy> nonOwning() { return std::shared_ptr<Enemy>(std::shared_ptr<void>(), &g_static); }

struct CountingDeleter {
	void operator()(Enemy* e) const { ++g_deleted; delete e; }
};
std::unique_ptr<Enemy, CountingDeleter> craftCounted() {
	return std::unique_ptr<Enemy, CountingDeleter>(new Enemy("counted"));
}

class SmartPointerTest : public ::testing::Test {
protected:
	void SetUp() override {
		Enemy::alive = 0;
		g_kept.reset();
		g_watched.reset();
		g_useCountInside = 0;
		g_deleted = 0;
	}
	void TearDown() override { g_kept.reset(); }

	static void bind(State& lua) {
		Metatable<Enemy>::registerMetatable(lua);
		Metatable<Boss>::registerMetatable(lua);
		Metatable<Engine>::registerMetatable(lua);
		Metatable<Ship>::registerMetatable(lua);
		lua.binding.base<Boss, Enemy>();

		lua.binding.sharedConstructor<Enemy, std::string>("Enemy");
		lua.binding.method<Enemy, &Enemy::hit>("hit");
		lua.binding.method<Enemy, &Enemy::self>("self");
		lua.binding.property<Enemy, &Enemy::hp>("hp");
		lua.binding.property<Enemy, &Enemy::name>("name");
		lua.binding.property<Boss, &Boss::rage>("rage");

		lua.binding.constructor<Engine>("Engine");
		lua.binding.property<Engine, &Engine::power>("power");
		lua.binding.constructor<Ship>("Ship");
		lua.binding.property<Ship, &Ship::engine>("engine");
		lua.binding.property<Ship, &Ship::target>("target");
		lua.binding.method<Ship, &Ship::getEngine>("getEngine");

		lua.binding.staticFunction<&spawn>("Enemy", "spawn");
		lua.binding.staticFunction<&kept>("Enemy", "kept");
		lua.binding.staticFunction<&spawnBoss>("Enemy", "spawnBoss");
		lua.binding.staticFunction<&craft>("Enemy", "craft");
		lua.binding.staticFunction<&craftCounted>("Enemy", "craftCounted");
		lua.binding.staticFunction<&track>("Enemy", "track");
		lua.binding.staticFunction<&inspect>("Enemy", "inspect");
		lua.binding.staticFunction<&watch>("Enemy", "watch");
		lua.binding.staticFunction<&isNull>("Enemy", "isNull");
		lua.binding.staticFunction<&nonOwning>("Enemy", "nonOwning");
	}
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
	static void collect(State& lua) { run(lua, "collectgarbage(); collectgarbage()"); }
};

TEST_F(SmartPointerTest, ReturnedSharedPtrIsSharedWithCpp) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "e = Enemy.spawn('orc'); e:hit(3); Enemy.track(e)");
	ASSERT_NE(g_kept, nullptr);
	EXPECT_EQ(g_kept->name, "orc");
	EXPECT_EQ(g_kept->hp, 7);

	// Lua lets go: C++ still owns it.
	run(lua, "e = nil");
	collect(lua);
	EXPECT_EQ(Enemy::alive, 1);
	EXPECT_EQ(g_kept.use_count(), 1);

	// C++ lets go: gone.
	g_kept.reset();
	EXPECT_EQ(Enemy::alive, 0);
}

TEST_F(SmartPointerTest, LuaKeepsTheObjectAliveAfterCppDropsIt) {
	State lua(State::LibBase);
	bind(lua);
	g_kept = std::make_shared<Enemy>("kept");
	run(lua, "e = Enemy.kept()");
	g_kept.reset();
	EXPECT_EQ(Enemy::alive, 1);
	run(lua, "n = e.name");
	EXPECT_EQ(readVar<std::string>(lua, "n"), "kept");
	run(lua, "e = nil");
	collect(lua);
	EXPECT_EQ(Enemy::alive, 0);
}

TEST_F(SmartPointerTest, ParameterSharesTheOriginalControlBlock) {
	State lua(State::LibBase);
	bind(lua);
	g_kept = std::make_shared<Enemy>("a");
	run(lua, "e = Enemy.kept(); Enemy.inspect(e)");
	// g_kept + Lua's share + the parameter.
	EXPECT_EQ(g_useCountInside, 3);
}

TEST_F(SmartPointerTest, SameObjectIsTheSameLuaValue) {
	State lua(State::LibBase);
	bind(lua);
	g_kept = std::make_shared<Enemy>("a");
	run(lua, R"(
		a, b = Enemy.kept(), Enemy.kept()
		same = rawequal(a, b)
		set = {}; set[a] = true
		found = set[b] == true
	)");
	EXPECT_TRUE(readVar<bool>(lua, "same"));
	EXPECT_TRUE(readVar<bool>(lua, "found"));
}

TEST_F(SmartPointerTest, SharedConstructorSupportsSharedFromThis) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		e = Enemy("made in lua")
		Enemy.track(e)
		same = rawequal(e:self(), e)   -- shared_from_this round-trips
	)");
	ASSERT_NE(g_kept, nullptr);
	EXPECT_EQ(g_kept->name, "made in lua");
	EXPECT_TRUE(readVar<bool>(lua, "same"));
}

TEST_F(SmartPointerTest, WrongTypeIsRejected) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "ok, err = pcall(Enemy.track, Ship())");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("expected"), std::string::npos)
		<< readVar<std::string>(lua, "err");
}

TEST_F(SmartPointerTest, OwnedObjectRaisesNotSharedOwned) {
	State lua(State::LibBase);
	Metatable<Enemy>::registerMetatable(lua);
	lua.binding.constructor<Enemy, std::string>("Enemy");
	lua.binding.staticFunction<&track>("Enemy", "track");
	run(lua, "ok, err = pcall(Enemy.track, Enemy('plain'))");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("not shared-owned"), std::string::npos)
		<< readVar<std::string>(lua, "err");
}

TEST_F(SmartPointerTest, NilIsAnEmptySharedPtr) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "a = Enemy.isNull(nil); b = Enemy.isNull(Enemy('x'))");
	EXPECT_TRUE(readVar<bool>(lua, "a"));
	EXPECT_FALSE(readVar<bool>(lua, "b"));
}

TEST_F(SmartPointerTest, UniquePtrResultIsOwnedByLua) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Enemy.craft(); n = c.name; Enemy.inspect(c)");
	EXPECT_EQ(readVar<std::string>(lua, "n"), "crafted");
	EXPECT_EQ(g_useCountInside, 2); // Lua + the parameter
	run(lua, "c = nil");
	collect(lua);
	EXPECT_EQ(Enemy::alive, 0);
}

TEST_F(SmartPointerTest, UniquePtrDeleterRuns) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "c = Enemy.craftCounted(); c = nil");
	collect(lua);
	EXPECT_EQ(g_deleted, 1);
	EXPECT_EQ(Enemy::alive, 0);
}

TEST_F(SmartPointerTest, UniquePtrMemberIsAReadOnlyReference) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		s = Ship()
		s.engine.power = 9                -- writes through to the member
		p = s:getEngine().power
		ok, err = pcall(function() s.engine = Engine() end)
	)");
	EXPECT_EQ(readVar<int>(lua, "p"), 9);
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("read-only"), std::string::npos);
}

TEST_F(SmartPointerTest, SharedPtrMemberIsReadWrite) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, R"(
		s = Ship()
		empty = s.target == nil
		e = Enemy('t')
		s.target = e
		same = rawequal(s.target, e)
		s.target = nil
	)");
	EXPECT_TRUE(readVar<bool>(lua, "empty"));
	EXPECT_TRUE(readVar<bool>(lua, "same"));
	EXPECT_EQ((*lua.variables.read<Ship*>("s"))->target, nullptr);
}

TEST_F(SmartPointerTest, WeakPtrParameterExpiresWhenLuaLetsGo) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "e = Enemy('w'); Enemy.watch(e)");
	EXPECT_FALSE(g_watched.expired());
	run(lua, "e = nil");
	collect(lua);
	EXPECT_TRUE(g_watched.expired());
}

TEST_F(SmartPointerTest, DerivedSharedPtrConvertsToBase) {
	State lua(State::LibBase);
	bind(lua);
	run(lua, "b = Enemy.spawnBoss(); r = b.rage; Enemy.track(b)");
	EXPECT_EQ(readVar<int>(lua, "r"), 3);
	ASSERT_NE(g_kept, nullptr);
	EXPECT_EQ(g_kept->name, "boss");
	EXPECT_NE(std::dynamic_pointer_cast<Boss>(g_kept), nullptr);
	EXPECT_EQ(g_kept.use_count(), 2); // g_kept + Lua, one control block
}

TEST_F(SmartPointerTest, VariablesReadAndWrite) {
	State lua(State::LibBase);
	bind(lua);
	auto boss = std::make_shared<Enemy>("Boss");
	lua.variables.write("boss", boss);
	lua.variables.write("loot", std::make_unique<Enemy>("loot"));
	run(lua, "boss:hit(4); n = loot.name");
	EXPECT_EQ(boss->hp, 6);
	EXPECT_EQ(readVar<std::string>(lua, "n"), "loot");

	auto back = lua.variables.read<std::shared_ptr<Enemy>>("boss");
	ASSERT_TRUE(back.has_value());
	EXPECT_EQ(back->get(), boss.get());

	run(lua, "plainShip = Ship()");
	EXPECT_EQ(lua.variables.read<std::shared_ptr<Enemy>>("plainShip"), std::nullopt);
	auto none = lua.variables.read<std::shared_ptr<Enemy>>("doesNotExist");
	ASSERT_TRUE(none.has_value());
	EXPECT_EQ(*none, nullptr);
}

TEST_F(SmartPointerTest, NonOwningSharedPtrIsRejected) {
	State lua(State::LibBase);
	bind(lua);
	const std::shared_ptr<Enemy> alias(std::shared_ptr<void>(), &g_static);
	EXPECT_THROW(lua.variables.write("e", alias), std::invalid_argument);
	EXPECT_EQ(lua.getStackSize(), 0);

	run(lua, "ok, err = pcall(Enemy.nonOwning)");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("does not own its object"), std::string::npos)
		<< readVar<std::string>(lua, "err");
}

TEST_F(SmartPointerTest, CppCopyOutlivesTheState) {
	{
		State lua(State::LibBase);
		bind(lua);
		run(lua, "Enemy.track(Enemy('survivor'))");
	}
	ASSERT_NE(g_kept, nullptr);
	EXPECT_EQ(g_kept->name, "survivor");
	EXPECT_EQ(g_kept.use_count(), 1);
	EXPECT_EQ(Enemy::alive, 1);
}

TEST_F(SmartPointerTest, StateCloseReleasesLuaShares) {
	{
		State lua(State::LibBase);
		bind(lua);
		run(lua, "a = Enemy('a'); b = Enemy.craft()");
		EXPECT_EQ(Enemy::alive, 2);
	}
	EXPECT_EQ(Enemy::alive, 0);
}

} // namespace
} // namespace Lua
