#include <gtest/gtest.h>

#include <luacpp/Metatable.hpp>
#include <luacpp/State.hpp>

#include <stdexcept>

namespace AnonymousNameTest {
void registerOtherItem(Lua::State& state); // defined in AnonymousNameTestOther.cpp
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
