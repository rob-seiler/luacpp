#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

// std::optional, multiple return values (std::tuple / std::pair) and string
// parameters across the binding layer and the C++ -> Lua call API.

namespace Lua {
namespace {

struct OVec {
	OVec() = default;
	OVec(float x_, float y_) : x(x_), y(y_) {}
	float x = 0.0f;
	float y = 0.0f;
};

struct Entity {
	std::string         name = "unnamed";
	std::optional<int>  hp;
	std::optional<OVec> target;
	OVec                pos;

	// strings as parameters
	void setName(const std::string& n) { name = n; }
	void setNameByValue(std::string n) { name = std::move(n); }
	int  nameLength(std::string_view n) const { return static_cast<int>(n.size()); }

	// optional parameters
	int addOptional(int a, std::optional<int> b) const { return a + b.value_or(0); }
	float targetXOr(const std::optional<OVec>& v, float fallback) const {
		return v ? v->x : fallback;
	}

	// optional returns
	std::optional<int>  findHp() const { return hp; }
	std::optional<OVec> optionalPos(bool engaged) const {
		return engaged ? std::optional<OVec>(pos) : std::nullopt;
	}

	// multiple returns
	std::tuple<int, std::string, bool>        info() const { return {42, name, true}; }
	std::pair<float, float>                   coords() const { return {pos.x, pos.y}; }
	std::tuple<bool, std::optional<std::string>> lookup(bool found) const {
		return found ? std::make_tuple(true, std::optional<std::string>(name))
		             : std::make_tuple(false, std::optional<std::string>());
	}
	std::tuple<OVec&, int> posAndTag() { return {pos, 7}; }
	std::tuple<OVec, int>  posCopyAndTag() const { return {pos, 8}; }
};

std::tuple<int, int> divmod(int a, int b) { return {a / b, a % b}; }

// Compile-time guards (the rejecting static_asserts themselves cannot be
// exercised without a failing build; pin the traits they rely on).
static_assert(detail::is_borrowed_string_v<std::string_view>);
static_assert(detail::is_borrowed_string_v<const char*>);
static_assert(detail::is_borrowed_string_v<std::optional<std::string_view>>);
static_assert(detail::is_borrowed_string_v<std::tuple<int, const char*>>);
static_assert(detail::is_borrowed_string_v<std::pair<std::string_view, int>>);
static_assert(!detail::is_borrowed_string_v<std::tuple<int, std::string>>);
static_assert(detail::contains_tuple<std::optional<std::tuple<int, int>>>::value);
static_assert(detail::contains_tuple<std::tuple<int, std::pair<int, int>>>::value);
static_assert(!detail::contains_tuple<std::tuple<int, std::optional<int>>>::value);

class OptionalMultiReturnTest : public ::testing::Test {
protected:
	static void bindAll(State& lua) {
		Metatable<OVec>::registerMetatable(lua);
		Metatable<Entity>::registerMetatable(lua);

		lua.binding.constructor<OVec, float, float>("Vec");
		lua.binding.property<OVec, &OVec::x>("x");
		lua.binding.property<OVec, &OVec::y>("y");

		lua.binding.constructor<Entity>("Entity");
		lua.binding.property<Entity, &Entity::name>("name");
		lua.binding.property<Entity, &Entity::hp>("hp");
		lua.binding.property<Entity, &Entity::target>("target");
		lua.binding.property<Entity, &Entity::pos>("pos");
		lua.binding.method<Entity, &Entity::setName>("setName");
		lua.binding.method<Entity, &Entity::setNameByValue>("setNameByValue");
		lua.binding.method<Entity, &Entity::nameLength>("nameLength");
		lua.binding.method<Entity, &Entity::addOptional>("addOptional");
		lua.binding.method<Entity, &Entity::targetXOr>("targetXOr");
		lua.binding.method<Entity, &Entity::findHp>("findHp");
		lua.binding.method<Entity, &Entity::optionalPos>("optionalPos");
		lua.binding.method<Entity, &Entity::info>("info");
		lua.binding.method<Entity, &Entity::coords>("coords");
		lua.binding.method<Entity, &Entity::lookup>("lookup");
		lua.binding.method<Entity, &Entity::posAndTag>("posAndTag");
		lua.binding.method<Entity, &Entity::posCopyAndTag>("posCopyAndTag");
		lua.binding.staticFunction<&divmod>("Entity", "divmod");
	}

	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
};

// ---------------------------------------------------------------------------
// String parameters (previously routed through the userdata path)
// ---------------------------------------------------------------------------

TEST_F(OptionalMultiReturnTest, StringParameters) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		e:setName("alpha");        a = e.name
		e:setNameByValue("beta");  b = e.name
		len = e:nameLength("gamma!")
	)");
	EXPECT_EQ(readVar<std::string>(lua, "a"), "alpha");
	EXPECT_EQ(readVar<std::string>(lua, "b"), "beta");
	EXPECT_EQ(readVar<int>(lua, "len"), 6);
}

TEST_F(OptionalMultiReturnTest, StringPropertyWrite) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		e.name = "delta"
		n = e.name
	)");
	EXPECT_EQ(readVar<std::string>(lua, "n"), "delta");
}

// ---------------------------------------------------------------------------
// std::optional
// ---------------------------------------------------------------------------

TEST_F(OptionalMultiReturnTest, OptionalParameter_AbsentNilOrValue) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		absent  = e:addOptional(1)
		nilArg  = e:addOptional(1, nil)
		present = e:addOptional(1, 2)
	)");
	EXPECT_EQ(readVar<int>(lua, "absent"), 1);
	EXPECT_EQ(readVar<int>(lua, "nilArg"), 1);
	EXPECT_EQ(readVar<int>(lua, "present"), 3);
}

TEST_F(OptionalMultiReturnTest, OptionalClassParameter) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		withVec = e:targetXOr(Vec(5, 6), -1)
		withNil = e:targetXOr(nil, -1)
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "withVec")), 5.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "withNil")), -1.0f);
}

TEST_F(OptionalMultiReturnTest, OptionalClassParameter_WrongTypeRaises) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		ok = pcall(function() return e:targetXOr("not a vec", -1) end)
	)");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
}

TEST_F(OptionalMultiReturnTest, OptionalReturn) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		before = e:findHp()
		e.hp = 12
		after = e:findHp()
		e.pos.x = 3
		some = e:optionalPos(true)
		none = e:optionalPos(false)
		someX = some.x
	)");
	EXPECT_EQ(lua.variables.read<int>("before"), std::nullopt);   // nil
	EXPECT_EQ(readVar<int>(lua, "after"), 12);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "someX")), 3.0f);
	auto noneType = lua.variables.read<std::optional<int>>("none");
	ASSERT_TRUE(noneType.has_value()) << "nil reads as an engaged outer optional";
	EXPECT_FALSE(noneType->has_value());
}

TEST_F(OptionalMultiReturnTest, OptionalProperty_ReadWriteNil) {
	State lua(State::LibBase);
	Entity* entity = nullptr;
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		initial = (e.hp == nil)
		e.hp = 30
		set = e.hp
		e.hp = nil
		cleared = (e.hp == nil)
	)");
	entity = *lua.variables.read<Entity*>("e");
	EXPECT_TRUE(readVar<bool>(lua, "initial"));
	EXPECT_EQ(readVar<int>(lua, "set"), 30);
	EXPECT_TRUE(readVar<bool>(lua, "cleared"));
	EXPECT_FALSE(entity->hp.has_value());
}

TEST_F(OptionalMultiReturnTest, OptionalClassProperty_ReadsCopyThatSurvivesReset) {
	State lua(State::LibBase);
	bindAll(lua);
	// The contents of an optional are copied, not referenced: `self` stays
	// alive through the anchor, but `e.target = nil` destroys the contained
	// value, which a reference would then point at.
	run(lua, R"(
		e = Entity()
		e.target = Vec(1, 2)
		t = e.target
		t.x = 9
		ownX = e.target.x
		e.target = nil
		copyX = t.x
	)");
	Entity* entity = *lua.variables.read<Entity*>("e");
	EXPECT_FALSE(entity->target.has_value());
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "ownX")), 1.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "copyX")), 9.0f);
}

TEST_F(OptionalMultiReturnTest, OptionalInNativeFunction) {
	State lua(State::LibBase);
	lua.registerNativeFunction("double", [](lua_State* lvm) -> int {
		State L(lvm);
		auto v = L.getArgument<std::optional<int>>(1);
		L.pushToStack(v ? std::optional<int>(*v * 2) : std::nullopt);
		return 1;
	});
	run(lua, "a = double(21); b = double(nil); c = (double() == nil)");
	EXPECT_EQ(readVar<int>(lua, "a"), 42);
	EXPECT_EQ(lua.variables.read<int>("b"), std::nullopt);
	EXPECT_TRUE(readVar<bool>(lua, "c"));
}

// ---------------------------------------------------------------------------
// Multiple return values from bound methods / functions
// ---------------------------------------------------------------------------

TEST_F(OptionalMultiReturnTest, TupleAndPairReturn) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity(); e.name = "zeta"; e.pos.x = 1.5; e.pos.y = 2.5
		n, s, b = e:info()
		x, y = e:coords()
		count = select("#", e:info())
		q, r = Entity.divmod(17, 5)
	)");
	EXPECT_EQ(readVar<int>(lua, "n"), 42);
	EXPECT_EQ(readVar<std::string>(lua, "s"), "zeta");
	EXPECT_TRUE(readVar<bool>(lua, "b"));
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "x")), 1.5f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "y")), 2.5f);
	EXPECT_EQ(readVar<int>(lua, "count"), 3);
	EXPECT_EQ(readVar<int>(lua, "q"), 3);
	EXPECT_EQ(readVar<int>(lua, "r"), 2);
}

TEST_F(OptionalMultiReturnTest, TupleWithOptionalElement) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity(); e.name = "eta"
		f1, v1 = e:lookup(true)
		f2, v2 = e:lookup(false)
		count = select("#", e:lookup(false))
	)");
	EXPECT_TRUE(readVar<bool>(lua, "f1"));
	EXPECT_EQ(readVar<std::string>(lua, "v1"), "eta");
	EXPECT_FALSE(readVar<bool>(lua, "f2"));
	EXPECT_EQ(lua.variables.read<std::string>("v2"), std::nullopt);
	EXPECT_EQ(readVar<int>(lua, "count"), 2) << "a disengaged element still occupies its slot";
}

TEST_F(OptionalMultiReturnTest, TupleElements_ReferenceAliasesValueCopies) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		e = Entity()
		ref, tag1 = e:posAndTag()
		ref.x = 4
		copy, tag2 = e:posCopyAndTag()
		copy.x = 100
		px = e.pos.x
	)");
	EXPECT_EQ(readVar<int>(lua, "tag1"), 7);
	EXPECT_EQ(readVar<int>(lua, "tag2"), 8);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "px")), 4.0f);
}

// ---------------------------------------------------------------------------
// Multiple return values from Lua into C++
// ---------------------------------------------------------------------------

TEST_F(OptionalMultiReturnTest, ExecuteFunctionReturning_Tuple) {
	State lua(State::LibBase);
	run(lua, R"(
		function three() return 1, "two", true end
		function pair(a) return a, a * 2 end
		function short() return 1 end
		function wrong() return "x", "y" end
	)");
	const int top = Basics::getStackTop(lua.getState());

	auto t = lua.executeFunctionReturning<std::tuple<int, std::string, bool>>("three");
	ASSERT_TRUE(t.has_value());
	EXPECT_EQ(std::get<0>(*t), 1);
	EXPECT_EQ(std::get<1>(*t), "two");
	EXPECT_TRUE(std::get<2>(*t));

	auto p = lua.executeFunctionReturning<std::pair<int, int>>("pair", 21);
	ASSERT_TRUE(p.has_value());
	EXPECT_EQ(p->first, 21);
	EXPECT_EQ(p->second, 42);

	// Missing trailing value: strict element fails, optional element is empty.
	EXPECT_FALSE((lua.executeFunctionReturning<std::tuple<int, std::string>>("short").has_value()));
	auto lenient = lua.executeFunctionReturning<std::tuple<int, std::optional<std::string>>>("short");
	ASSERT_TRUE(lenient.has_value());
	EXPECT_EQ(std::get<0>(*lenient), 1);
	EXPECT_FALSE(std::get<1>(*lenient).has_value());

	EXPECT_FALSE((lua.executeFunctionReturning<std::tuple<int, int>>("wrong").has_value()));

	EXPECT_EQ(Basics::getStackTop(lua.getState()), top) << "every return slot must be popped";
}

TEST_F(OptionalMultiReturnTest, ExecuteFunctionReturning_Optional) {
	State lua(State::LibBase);
	run(lua, R"(
		function maybe(x) if x then return x end return nil end
	)");
	auto some = lua.executeFunctionReturning<std::optional<int>>("maybe", 5);
	ASSERT_TRUE(some.has_value());
	EXPECT_EQ(*some, 5);
	auto none = lua.executeFunctionReturning<std::optional<int>>("maybe", false);
	ASSERT_TRUE(none.has_value()) << "nil is a valid optional<int>";
	EXPECT_FALSE(none->has_value());
}

} // namespace
} // namespace Lua
