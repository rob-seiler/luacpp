#include "Entity.hpp"

#include <luaembed/Bind.hpp>

std::string Entity::describe() const { return name + " at " + pos.toString(); }

// These members work on Player and Enemy as well.
void Lua::Describe<Entity>::members(Lua::Metatable<Entity>& mt) {
	mt.property<&Entity::name>("name"); // const: read-only
	mt.property<&Entity::pos>("pos");
	mt.property<&Entity::velocity>("velocity");
	mt.method<&Entity::describe>("describe"); // a virtual call
}
