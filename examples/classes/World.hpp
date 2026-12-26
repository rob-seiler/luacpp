#ifndef LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP
#define LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP

#include "Enemy.hpp"
#include "Player.hpp"

#include <luaembed/Describe.hpp>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class World {
public:
	using Handler = std::function<void(std::shared_ptr<Enemy>, std::shared_ptr<Player>)>;

	// Shares the object with whoever made it, here the script.
	void add(std::shared_ptr<Player> player) { m_player = std::move(player); }
	void add(std::shared_ptr<Enemy> enemy) { m_enemies.push_back(std::move(enemy)); }

	std::shared_ptr<Enemy> findEnemy(const std::string& name) const;

	// Called for every enemy before it moves, and when one reaches the player.
	void onThink(Handler handler) { m_think = std::move(handler); }
	void onCollision(Handler handler) { m_collision = std::move(handler); }

	void step();

private:
	std::shared_ptr<Player> m_player;
	std::vector<std::shared_ptr<Enemy>> m_enemies;
	Handler m_think;
	Handler m_collision;
};

template <>
struct Lua::Describe<World> {
	static constexpr const char* name = "World";
	static void members(Lua::Metatable<World>& mt);
};

#endif // LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP
