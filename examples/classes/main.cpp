// Binding classes: a small game world in C++ whose rules are written in Lua
// (game.lua). Each class has its own files: the header declares its
// Lua::Describe, the .cpp lists what scripts see. Only code that binds includes
// <luaembed/Bind.hpp>.
//
// Shows operators, properties, inheritance, an enum, overloads, objects
// shared between C++ and Lua, and Lua functions as event handlers.

#include "Enemy.hpp"
#include "Player.hpp"
#include "Vec2.hpp"
#include "World.hpp"

#include <luaembed/Bind.hpp>
#include <luaembed/File.hpp>
#include <luaembed/State.hpp>

#include <functional>
#include <iostream>
#include <memory>

int main(int, char** argv) {
	World world; // before the State: scripts refer to it
	Lua::State lua(Lua::State::LibBase);
	lua.binding.add<Vec2, Mood, Player, Enemy, World>(); // Entity comes along as a base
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
