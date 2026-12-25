// Binding classes: a small game world in C++ (World.hpp) whose rules are
// written in Lua (game.lua).
//
// Shows operators, properties, inheritance, an enum, overloads, objects
// shared between C++ and Lua, and Lua functions as event handlers.

#include "World.hpp"

#include <luaembed/Bind.hpp>
#include <luaembed/File.hpp>
#include <luaembed/Function.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

#include <functional>
#include <iostream>
#include <memory>
#include <string>

namespace {

void bindGame(Lua::State& lua) {
	// A value type. Its operators and toString are found by themselves.
	Lua::Metatable<Vec2>::registerMetatable(lua);
	lua.binding.constructor<Vec2, double, double>("Vec2");
	lua.binding.property<Vec2, &Vec2::x>("x");
	lua.binding.property<Vec2, &Vec2::y>("y");
	lua.binding.method<Vec2, &Vec2::length>("length");
	lua.binding.method<Vec2, &Vec2::normalized>("normalized");

	// A hierarchy: what is bound on Entity works on Player and Enemy, and
	// describe() is a virtual call. const members are read-only in Lua.
	Lua::Metatable<Entity>::registerMetatable(lua);
	Lua::Metatable<Player>::registerMetatable(lua);
	Lua::Metatable<Enemy>::registerMetatable(lua);
	lua.binding.base<Player, Entity>();
	lua.binding.base<Enemy, Entity>();
	lua.binding.property<Entity, &Entity::name>("name");
	lua.binding.property<Entity, &Entity::pos>("pos");
	lua.binding.property<Entity, &Entity::velocity>("velocity");
	lua.binding.method<Entity, &Entity::describe>("describe");

	// sharedConstructor: objects made in Lua are std::shared_ptr, so the
	// world can keep them.
	lua.binding.sharedConstructor<Player, std::string, Vec2>("Player");
	lua.binding.method<Player, &Player::damage>("damage");
	lua.binding.property<Player, &Player::health>("health"); // a getter only: read-only

	lua.binding.enumeration<Mood>("Mood", {{"Idle", Mood::Idle}, {"Chasing", Mood::Chasing}});
	lua.binding.sharedConstructor<Enemy, std::string, Vec2, int>("Enemy");
	lua.binding.property<Enemy, &Enemy::strength>("strength");
	lua.binding.property<Enemy, &Enemy::mood>("mood");

	Lua::Metatable<World>::registerMetatable(lua);
	lua.binding.method<World, Lua::resolve<void(std::shared_ptr<Player>)>(&World::add),
	                   Lua::resolve<void(std::shared_ptr<Enemy>)>(&World::add)>("add");
	lua.binding.method<World, &World::findEnemy>("findEnemy");
	lua.binding.method<World, &World::onThink>("onThink");
	lua.binding.method<World, &World::onCollision>("onCollision");
}

} // namespace

int main(int, char** argv) {
	World world; // before the State: scripts refer to it
	Lua::State lua(Lua::State::LibBase);
	bindGame(lua);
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
