#include "Player.hpp"

#include <luaembed/Bind.hpp>

#include <algorithm>

void Player::damage(int amount) { m_health = std::max(0, m_health - amount); }

std::string Player::describe() const {
	return Entity::describe() + ", health " + std::to_string(m_health);
}

void Lua::Describe<Player>::members(Lua::Metatable<Player>& mt) {
	// Objects made in Lua are std::shared_ptr, so the world can keep them.
	mt.sharedConstructor<std::string, Vec2>();
	mt.method<&Player::damage>("damage");
	mt.property<&Player::health>("health"); // only a getter: read-only
}
