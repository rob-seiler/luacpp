#ifndef LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP
#define LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP

// What scripts see of the classes in World.hpp: one binding class each,
// registered with lua.binding.add<...>(). DefaultMetatable brings the
// operators, toString and the destructor.

#include "World.hpp"

#include <luaembed/Bind.hpp>
#include <luaembed/Function.hpp> // std::function parameters
#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

#include <memory>
#include <string>

struct Vec2Binding : Lua::DefaultMetatable<Vec2> {
	static void registerMetatable(Lua::State& lua) {
		DefaultMetatable::registerMetatable(lua);
		lua.binding.constructor<Vec2, double, double>("Vec2");
		lua.binding.property<Vec2, &Vec2::x>("x");
		lua.binding.property<Vec2, &Vec2::y>("y");
		lua.binding.method<Vec2, &Vec2::length>("length");
		lua.binding.method<Vec2, &Vec2::normalized>("normalized");
	}
};

// Its members work on Player and Enemy as well.
struct EntityBinding : Lua::DefaultMetatable<Entity> {
	static void registerMetatable(Lua::State& lua) {
		DefaultMetatable::registerMetatable(lua);
		lua.binding.property<Entity, &Entity::name>("name"); // const: read-only
		lua.binding.property<Entity, &Entity::pos>("pos");
		lua.binding.property<Entity, &Entity::velocity>("velocity");
		lua.binding.method<Entity, &Entity::describe>("describe"); // a virtual call
	}
};

struct PlayerBinding : Lua::DefaultMetatable<Player> {
	static void registerMetatable(Lua::State& lua) {
		DefaultMetatable::registerMetatable(lua);
		lua.binding.base<Player, Entity>();
		// Objects made in Lua are std::shared_ptr, so the world can keep them.
		lua.binding.sharedConstructor<Player, std::string, Vec2>("Player");
		lua.binding.method<Player, &Player::damage>("damage");
		lua.binding.property<Player, &Player::health>("health"); // only a getter: read-only
	}
};

struct EnemyBinding : Lua::DefaultMetatable<Enemy> {
	static void registerMetatable(Lua::State& lua) {
		DefaultMetatable::registerMetatable(lua);
		lua.binding.base<Enemy, Entity>();
		lua.binding.enumeration<Mood>("Mood", {{"Idle", Mood::Idle}, {"Chasing", Mood::Chasing}});
		lua.binding.sharedConstructor<Enemy, std::string, Vec2, int>("Enemy");
		lua.binding.property<Enemy, &Enemy::strength>("strength");
		lua.binding.property<Enemy, &Enemy::mood>("mood");
	}
};

struct WorldBinding : Lua::DefaultMetatable<World> {
	static void registerMetatable(Lua::State& lua) {
		DefaultMetatable::registerMetatable(lua);
		// Two C++ overloads under one name.
		lua.binding.method<World, Lua::resolve<void(std::shared_ptr<Player>)>(&World::add),
		                   Lua::resolve<void(std::shared_ptr<Enemy>)>(&World::add)>("add");
		lua.binding.method<World, &World::findEnemy>("findEnemy");
		lua.binding.method<World, &World::onThink>("onThink");
		lua.binding.method<World, &World::onCollision>("onCollision");
	}
};

#endif // LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP
