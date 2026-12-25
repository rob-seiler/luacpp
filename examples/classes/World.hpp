#ifndef LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP
#define LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP

// The game's C++ side. Plain C++: nothing in here knows about Lua.

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

struct Vec2 {
	double x = 0;
	double y = 0;

	Vec2() = default;
	Vec2(double ax, double ay) : x(ax), y(ay) {}

	Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
	Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
	Vec2 operator*(double f) const { return {x * f, y * f}; }
	bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }

	double length() const { return std::hypot(x, y); }
	Vec2 normalized() const {
		const double l = length();
		return l > 0 ? Vec2(x / l, y / l) : Vec2();
	}
	std::string toString() const {
		std::ostringstream out;
		out << '(' << x << ", " << y << ')';
		return out.str();
	}
};

class Entity {
public:
	Entity(std::string entityName, Vec2 position) : name(std::move(entityName)), pos(position) {}
	virtual ~Entity() = default;
	Entity(const Entity&) = delete;
	Entity& operator=(const Entity&) = delete;

	virtual std::string describe() const { return name + " at " + pos.toString(); }

	const std::string name;
	Vec2 pos;
	Vec2 velocity;
};

class Player : public Entity {
public:
	using Entity::Entity;

	void damage(int amount) { m_health = std::max(0, m_health - amount); }
	int health() const { return m_health; }
	std::string describe() const override {
		return Entity::describe() + ", health " + std::to_string(m_health);
	}

private:
	int m_health = 10;
};

enum class Mood { Idle, Chasing };

class Enemy : public Entity {
public:
	Enemy(std::string enemyName, Vec2 position, int hitStrength)
		: Entity(std::move(enemyName), position), strength(hitStrength) {}

	std::string describe() const override {
		return Entity::describe() + (mood == Mood::Chasing ? ", chasing" : ", idle");
	}

	const int strength;
	Mood mood = Mood::Idle;
};

class World {
public:
	using Handler = std::function<void(std::shared_ptr<Enemy>, std::shared_ptr<Player>)>;

	// Shares the object with whoever made it, here the script.
	void add(std::shared_ptr<Player> player) { m_player = std::move(player); }
	void add(std::shared_ptr<Enemy> enemy) { m_enemies.push_back(std::move(enemy)); }

	std::shared_ptr<Enemy> findEnemy(const std::string& name) const {
		for (const auto& enemy : m_enemies) {
			if (enemy->name == name) return enemy;
		}
		return nullptr;
	}

	// Called for every enemy before it moves, and when one reaches the player.
	void onThink(Handler handler) { m_think = std::move(handler); }
	void onCollision(Handler handler) { m_collision = std::move(handler); }

	void step() {
		if (!m_player) return;
		m_player->pos = m_player->pos + m_player->velocity;
		const auto enemies = m_enemies; // a handler may add some
		for (const auto& enemy : enemies) {
			if (m_think) m_think(enemy, m_player);
			enemy->pos = enemy->pos + enemy->velocity;
			if (m_collision && (enemy->pos - m_player->pos).length() < 1.0) m_collision(enemy, m_player);
		}
	}

private:
	std::shared_ptr<Player> m_player;
	std::vector<std::shared_ptr<Enemy>> m_enemies;
	Handler m_think;
	Handler m_collision;
};

#endif // LUAEMBED_EXAMPLES_CLASSES_WORLD_HPP
