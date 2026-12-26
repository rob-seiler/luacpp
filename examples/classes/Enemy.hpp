#ifndef LUAEMBED_EXAMPLES_CLASSES_ENEMY_HPP
#define LUAEMBED_EXAMPLES_CLASSES_ENEMY_HPP

#include "Entity.hpp"

#include <luaembed/Describe.hpp>

#include <string>
#include <utility>

enum class Mood { Idle, Chasing };

template <>
struct Lua::Describe<Mood> {
	static constexpr const char* name = "Mood";
	static constexpr std::pair<const char*, Mood> values[] = {
	    {"Idle", Mood::Idle}, {"Chasing", Mood::Chasing}};
};

class Enemy : public Entity {
public:
	Enemy(std::string enemyName, Vec2 position, int hitStrength)
		: Entity(std::move(enemyName), position), strength(hitStrength) {}

	std::string describe() const override;

	const int strength;
	Mood mood = Mood::Idle;
};

template <>
struct Lua::Describe<Enemy> {
	static constexpr const char* name = "Enemy";
	using Bases = Lua::Bases<Entity>;
	static void members(Lua::Metatable<Enemy>& mt);
};

#endif // LUAEMBED_EXAMPLES_CLASSES_ENEMY_HPP
