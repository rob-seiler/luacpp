#include <gtest/gtest.h>

#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

#include <stdexcept>

namespace AnonymousNameTest {
void registerOtherItem(Lua::State& state);   // defined in AnonymousNameTestOther.cpp
bool otherItemAcceptsTop(Lua::State& state); // ditto: is the top value that TU's Item?
}

namespace {
struct Item { int v = 1; };
}

TEST(AnonymousNameTest, secondAnonymousTypeWithSameNameIsRejected) {
	Lua::State state;
	Lua::Metatable<Item>::registerMetatable(state);
	Lua::Metatable<Item>::registerMetatable(state); // same type again is fine
	EXPECT_THROW(AnonymousNameTest::registerOtherItem(state), std::logic_error);
}

TEST(AnonymousNameTest, unregisteredAnonymousTypeDoesNotAdoptAnotherTypesMetatable) {
	// Only this TU's Item is registered; the other TU's Item has the same
	// name but was never registered and must not accept this one's objects.
	Lua::State state;
	Lua::Metatable<Item>::registerMetatable(state);
	Lua::Metatable<Item>::create(state);
	EXPECT_FALSE(AnonymousNameTest::otherItemAcceptsTop(state));
	EXPECT_FALSE(AnonymousNameTest::otherItemAcceptsTop(state)); // not cached either
	state.popStack(1);
}

TEST(AnonymousNameTest, onlyAnonymousNamespaceSpellingsCount) {
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace(Lua::Metatable<Item>::metatableName()));
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace("luaembed.(anonymous namespace)::Item"));
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace("luaembed.{anonymous}::Item"));
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace("luaembed.`anonymous namespace'::Item"));
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace("luaembed.`anonymous-namespace'::Item"));
	EXPECT_TRUE(Lua::detail::namesAnonymousNamespace("luaembed.N12_GLOBAL__N_14ItemE"));
	EXPECT_FALSE(Lua::detail::namesAnonymousNamespace("luaembed.ns::anonymous_id"));
	EXPECT_FALSE(Lua::detail::namesAnonymousNamespace("luaembed.anonymous::Item"));
}
