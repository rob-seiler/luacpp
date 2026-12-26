#ifndef LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP
#define LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP

// What scripts see of the types in World.hpp: one Lua::Describe each, used by
// lua.binding.add<...>(). Operators, toString() and the destructor need no line.

#include "World.hpp"

#include <luaembed/Bind.hpp>
#include <luaembed/Function.hpp> // std::function parameters

#include <memory>
#include <string>
#include <utility>

template <>
struct Lua::Describe<Vec2> {
	static constexpr const char* name = "Vec2";

	static void members(Lua::Metatable<Vec2>& mt) {
		mt.constructor<double, double>();
		mt.property<&Vec2::x>("x");
		mt.property<&Vec2::y>("y");
		mt.method<&Vec2::length>("length");
		mt.method<&Vec2::normalized>("normalized");
	}
};

template <>
struct Lua::Describe<Mood> {
	static constexpr const char* name = "Mood";
	static constexpr std::pair<const char*, Mood> values[] = {
	    {"Idle", Mood::Idle}, {"Chasing", Mood::Chasing}};
};

// Its members work on Player and Enemy as well.
template <>
struct Lua::Describe<Entity> {
	static constexpr const char* name = "Entity";

	static void members(Lua::Metatable<Entity>& mt) {
		mt.property<&Entity::name>("name"); // const: read-only
		mt.property<&Entity::pos>("pos");
		mt.property<&Entity::velocity>("velocity");
		mt.method<&Entity::describe>("describe"); // a virtual call
	}
};

template <>
struct Lua::Describe<Player> {
	static constexpr const char* name = "Player";
	using Bases = Lua::Bases<Entity>;

	static void members(Lua::Metatable<Player>& mt) {
		// Objects made in Lua are std::shared_ptr, so the world can keep them.
		mt.sharedConstructor<std::string, Vec2>();
		mt.method<&Player::damage>("damage");
		mt.property<&Player::health>("health"); // only a getter: read-only
	}
};

template <>
struct Lua::Describe<Enemy> {
	static constexpr const char* name = "Enemy";
	using Bases = Lua::Bases<Entity>;

	static void members(Lua::Metatable<Enemy>& mt) {
		mt.sharedConstructor<std::string, Vec2, int>();
		mt.property<&Enemy::strength>("strength");
		mt.property<&Enemy::mood>("mood");
	}
};

template <>
struct Lua::Describe<World> {
	static constexpr const char* name = "World";

	static void members(Lua::Metatable<World>& mt) {
		// Two C++ overloads under one name.
		mt.method<Lua::resolve<void(std::shared_ptr<Player>)>(&World::add),
		          Lua::resolve<void(std::shared_ptr<Enemy>)>(&World::add)>("add");
		mt.method<&World::findEnemy>("findEnemy");
		mt.method<&World::onThink>("onThink");
		mt.method<&World::onCollision>("onCollision");
	}
};

#endif // LUAEMBED_EXAMPLES_CLASSES_BINDINGS_HPP
