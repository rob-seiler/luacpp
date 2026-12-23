#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

namespace {
struct Item { double d = 2.0; };
}

namespace AnonymousNameTest {
void registerOtherItem(Lua::State& state) {
	Lua::Metatable<Item>::registerMetatable(state);
}

bool otherItemAcceptsTop(Lua::State& state) {
	return Lua::detail::testUserDataKeyed(state.getState(), -1, Lua::detail::typeKey<Item>(),
	                                      Lua::Metatable<Item>::metatableName()) != nullptr;
}
}
