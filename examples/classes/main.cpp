// Binding classes: a small game world in C++ (World.hpp) whose rules are
// written in Lua (game.lua). Bindings.hpp describes the classes to Lua.
//
// Shows operators, properties, inheritance, an enum, overloads, objects
// shared between C++ and Lua, and Lua functions as event handlers.

#include "Bindings.hpp"
#include "World.hpp"

#include <luaembed/File.hpp>
#include <luaembed/State.hpp>

#include <functional>
#include <iostream>
#include <memory>

int main(int, char** argv) {
	World world; // before the State: scripts refer to it
	Lua::State lua(Lua::State::LibBase);
	lua.binding.add<Vec2Binding, EntityBinding, PlayerBinding, EnemyBinding, WorldBinding>();
	lua.variables.write("world", std::ref(world)); // a reference, C++ keeps the object

	// The build copies the script next to the executable. An error, a missing
	// file included, is logged to std::cerr.
	const Lua::File script = Lua::File(argv[0]).parent_path() / "game.lua";
	if (lua.loadAndExecuteScript(script) != Lua::LuaError::Status::Ok) return 1;

	// The object the script made, not a copy.
	const auto hero = lua.variables.read<std::shared_ptr<Player>>("hero");
	const std::shared_ptr<Enemy> wolf = world.findEnemy("Wolf");
	if (!hero || !wolf) return 1;

	try {
		for (int turn = 1; turn <= 6; ++turn) {
			std::cout << "Turn " << turn << std::endl;
			world.step(); // calls the script's handlers
			std::cout << "  " << (*hero)->describe() << "\n  " << wolf->describe() << std::endl;
		}
	} catch (const Lua::LuaException& e) {
		// A handler called from C++ reports its error as an exception.
		std::cerr << e.what() << '\n';
		return 1;
	}
	return (*hero)->health() == 7 ? 0 : 1; // bitten once
}
