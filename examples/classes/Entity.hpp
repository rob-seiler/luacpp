#ifndef LUAEMBED_EXAMPLES_CLASSES_ENTITY_HPP
#define LUAEMBED_EXAMPLES_CLASSES_ENTITY_HPP

#include "Vec2.hpp"

#include <luaembed/Describe.hpp>

#include <string>
#include <utility>

class Entity {
public:
	Entity(std::string entityName, Vec2 position) : name(std::move(entityName)), pos(position) {}
	virtual ~Entity() = default;
	Entity(const Entity&) = delete;
	Entity& operator=(const Entity&) = delete;

	virtual std::string describe() const;

	const std::string name;
	Vec2 pos;
	Vec2 velocity;
};

template <>
struct Lua::Describe<Entity> {
	static constexpr const char* name = "Entity";
	static void members(Lua::Metatable<Entity>& mt);
};

#endif // LUAEMBED_EXAMPLES_CLASSES_ENTITY_HPP
