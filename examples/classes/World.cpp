#include "World.hpp"

#include <luaembed/Bind.hpp>
#include <luaembed/Function.hpp> // std::function parameters

std::shared_ptr<Enemy> World::findEnemy(const std::string& name) const {
	for (const auto& enemy : m_enemies) {
		if (enemy->name == name) return enemy;
	}
	return nullptr;
}

void World::step() {
	if (!m_player) return;
	m_player->pos = m_player->pos + m_player->velocity;
	const auto enemies = m_enemies; // a handler may add some
	for (const auto& enemy : enemies) {
		if (m_think) m_think(enemy, m_player);
		enemy->pos = enemy->pos + enemy->velocity;
		if (m_collision && (enemy->pos - m_player->pos).length() < 1.0) m_collision(enemy, m_player);
	}
}

void Lua::Describe<World>::members(Lua::Metatable<World>& mt) {
	// Two C++ overloads under one name.
	mt.method<Lua::resolve<void(std::shared_ptr<Player>)>(&World::add),
	          Lua::resolve<void(std::shared_ptr<Enemy>)>(&World::add)>("add");
	mt.method<&World::findEnemy>("findEnemy");
	mt.method<&World::onThink>("onThink");
	mt.method<&World::onCollision>("onCollision");
}
