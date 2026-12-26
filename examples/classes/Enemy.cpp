#include "Enemy.hpp"

#include <luaembed/Bind.hpp>

std::string Enemy::describe() const {
	return Entity::describe() + (mood == Mood::Chasing ? ", chasing" : ", idle");
}

void Lua::Describe<Enemy>::members(Lua::Metatable<Enemy>& mt) {
	mt.sharedConstructor<std::string, Vec2, int>();
	mt.property<&Enemy::strength>("strength");
	mt.property<&Enemy::mood>("mood");
}
