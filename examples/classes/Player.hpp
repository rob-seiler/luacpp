#ifndef LUAEMBED_EXAMPLES_CLASSES_PLAYER_HPP
#define LUAEMBED_EXAMPLES_CLASSES_PLAYER_HPP

#include "Entity.hpp"

#include <luaembed/Describe.hpp>

#include <string>

class Player : public Entity {
public:
	using Entity::Entity;

	void damage(int amount);
	int health() const { return m_health; }
	std::string describe() const override;

private:
	int m_health = 10;
};

template <>
struct Lua::Describe<Player> {
	static constexpr const char* name = "Player";
	using Bases = Lua::Bases<Entity>;
	static void members(Lua::Metatable<Player>& mt);
};

#endif // LUAEMBED_EXAMPLES_CLASSES_PLAYER_HPP
