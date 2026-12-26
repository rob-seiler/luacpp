#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <string>

// Read-only properties (const fields, readOnlyProperty) and computed
// properties (getter/setter member functions).

namespace Lua {
namespace {

struct Account {
	const int id = 7;
	int balance = 100;
	int audits = 0;
	std::string owner = "ann";

	int doubled() const { return balance * 2; }
	const std::string& getOwner() const { return owner; }
	void setOwner(const std::string& o) { owner = o; }
	int getBalance() const { return balance; }
	void setBalance(int b) { balance = b; ++audits; }
};

// Names unique among the test files: GCC 8 gives instantiations on a member
// pointer of an anonymous-namespace type (&Point::x) external linkage, and
// the linker then merges them with another file's Point.
struct Anchor { float x = 1, y = 2; };
struct Frame {
	Anchor origin;
	Anchor& getOrigin() { return origin; }
};

// A const char* member: readable through readOnlyProperty, written only
// through a setter that copies (a writable one does not compile, see
// test/compile_fail).
struct PropLabel {
	const char* text = "fixed";
	std::string stored;
	const std::string& getStored() const { return stored; }
	void setStored(const char* s) { stored = s; }
};

struct Base { int level = 1; };
struct Derived : Base {
	int fixedLevel() const { return 99; }
};

class PropertyTest : public ::testing::Test {
protected:
	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
	static std::string runError(State& lua, const char* src) {
		lua.loadAndExecuteScript((std::string("ok, err = pcall(function() ") + src + " end)").c_str());
		EXPECT_FALSE(readVar<bool>(lua, "ok")) << src;
		return readVar<std::string>(lua, "err");
	}

	static void bindAccount(State& lua) {
		auto mt = lua.binding.type<Account>("Account");
		mt.constructor();
		mt.property<&Account::id>("id");                 // const field
		mt.readOnlyProperty<&Account::audits>("audits"); // explicit
		mt.property<&Account::doubled>("doubled");       // computed, read-only
		mt.property<&Account::getOwner, &Account::setOwner>("owner");
		mt.property<&Account::getBalance, &Account::setBalance>("balance");
	}
};

TEST_F(PropertyTest, ConstFieldIsReadOnly) {
	State lua(State::LibBase);
	bindAccount(lua);
	run(lua, "a = Account(); v = a.id");
	EXPECT_EQ(readVar<int>(lua, "v"), 7);
	const std::string err = runError(lua, "a.id = 1");
	EXPECT_NE(err.find("property 'id' is read-only"), std::string::npos);
	EXPECT_NE(err.find(":1:"), std::string::npos) << "points at the Lua line: " << err;
}

TEST_F(PropertyTest, ReadOnlyPropertyRejectsWritesButSeesCppChanges) {
	State lua(State::LibBase);
	bindAccount(lua);
	run(lua, "a = Account(); before = a.audits");
	EXPECT_EQ(readVar<int>(lua, "before"), 0);
	EXPECT_NE(runError(lua, "a.audits = 5").find("property 'audits' is read-only"),
	          std::string::npos);

	Account* a = *lua.variables.read<Account*>("a");
	a->audits = 3;
	run(lua, "after = a.audits");
	EXPECT_EQ(readVar<int>(lua, "after"), 3);
}

TEST_F(PropertyTest, ComputedGetterAndSetter) {
	State lua(State::LibBase);
	bindAccount(lua);
	run(lua, R"(
		a = Account()
		d = a.doubled
		a.balance = 40        -- setBalance: also counts an audit
		b = a.balance
		d2 = a.doubled
		n = a.audits
		a.owner = "bob"
		o = a.owner
	)");
	EXPECT_EQ(readVar<int>(lua, "d"), 200);
	EXPECT_EQ(readVar<int>(lua, "b"), 40);
	EXPECT_EQ(readVar<int>(lua, "d2"), 80);
	EXPECT_EQ(readVar<int>(lua, "n"), 1);
	EXPECT_EQ(readVar<std::string>(lua, "o"), "bob");
	EXPECT_NE(runError(lua, "a.doubled = 1").find("property 'doubled' is read-only"),
	          std::string::npos);
}

TEST_F(PropertyTest, UnknownPropertyMessageIsUnchanged) {
	State lua(State::LibBase);
	bindAccount(lua);
	run(lua, "a = Account()");
	EXPECT_NE(runError(lua, "a.nope = 1").find("attempt to set unknown property 'nope'"),
	          std::string::npos);
}

TEST_F(PropertyTest, CharPointerMemberReadOnlyOrThroughCopyingSetter) {
	State lua(State::LibBase);
	auto mt = lua.binding.type<PropLabel>("PropLabel");
	mt.constructor();
	mt.readOnlyProperty<&PropLabel::text>("text");
	mt.property<&PropLabel::getStored, &PropLabel::setStored>("stored");
	run(lua, R"(
		l = PropLabel()
		t = l.text
		l.stored = "tmp" .. tostring(42)
		collectgarbage()
		s = l.stored
	)");
	EXPECT_EQ(readVar<std::string>(lua, "t"), "fixed");
	EXPECT_EQ(readVar<std::string>(lua, "s"), "tmp42");
	EXPECT_NE(runError(lua, "l.text = 'x'").find("property 'text' is read-only"), std::string::npos);
}

TEST_F(PropertyTest, UnknownNonStringKeyIsNamedByType) {
	State lua(State::LibBase);
	bindAccount(lua);
	run(lua, "a = Account()");
	EXPECT_NE(runError(lua, "a[{}] = 1").find("attempt to set unknown property 'table'"),
	          std::string::npos);
}

TEST_F(PropertyTest, ComputedGetterReturningAReferenceAliases) {
	State lua(State::LibBase);
	auto anchorMt = lua.binding.type<Anchor>("Anchor");
	auto frameMt = lua.binding.type<Frame>("Frame");
	anchorMt.property<&Anchor::x>("x");
	frameMt.constructor();
	frameMt.property<&Frame::getOrigin>("origin");
	run(lua, "s = Frame(); s.origin.x = 5; x = s.origin.x");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "x")), 5.0f);
	EXPECT_FLOAT_EQ((*lua.variables.read<Frame*>("s"))->origin.x, 5.0f);
}

TEST_F(PropertyTest, ReadOnlyOwnPropertyShadowsWritableBaseProperty) {
	State lua(State::LibBase);
	auto baseMt = lua.binding.type<Base>("Base");
	auto derivedMt = lua.binding.type<Derived>("Derived");
	derivedMt.base<Base>();
	baseMt.property<&Base::level>("level");
	derivedMt.property<&Derived::fixedLevel>("level");
	derivedMt.constructor();
	run(lua, "d = Derived(); v = d.level");
	EXPECT_EQ(readVar<int>(lua, "v"), 99);
	EXPECT_NE(runError(lua, "d.level = 1").find("read-only"), std::string::npos);
}

} // namespace
} // namespace Lua
