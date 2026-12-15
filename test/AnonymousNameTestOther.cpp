#include <luacpp/Metatable.hpp>
#include <luacpp/State.hpp>

namespace {
struct Item { double d = 2.0; };
}

namespace AnonymousNameTest {
void registerOtherItem(Lua::State& state) {
	Lua::Metatable<Item>::registerMetatable(state);
}
}
