// Compile-fail check (CMakeLists.txt, luaembed_compile_fail_*): mistakes in a
// Lua::Describe<T> must stop the build with a message that names them.
// LUAEMBED_CASE picks one; CONTROL has to compile.

#include <luaembed/Bind.hpp>

#define CONTROL 0
#define NO_DESCRIPTION 1
#define MISSPELLED_MEMBERS 2
#define MEMBER_OF_A_BASE 3

struct Entity {
	int health = 1;
};
struct Enemy : Entity {
	int strength = 1;
};

template <>
struct Lua::Describe<Entity> {
	static constexpr const char* name = "Entity";
	static void members(Lua::Metatable<Entity>& mt) { mt.property<&Entity::health>("health"); }
};

#if LUAEMBED_CASE != NO_DESCRIPTION
template <>
struct Lua::Describe<Enemy> {
	static constexpr const char* name = "Enemy";
	using Bases = Lua::Bases<Entity>;
#if LUAEMBED_CASE == MISSPELLED_MEMBERS
	static void member(Lua::Metatable<Enemy>&) {}
#else
	static void members(Lua::Metatable<Enemy>& mt) {
		mt.property<&Enemy::strength>("strength");
#if LUAEMBED_CASE == MEMBER_OF_A_BASE
		mt.property<&Enemy::health>("health");
#endif
	}
#endif
};
#endif

void addEnemy(Lua::State& lua) {
	lua.binding.add<Enemy>();
}
