#ifndef LUAEMBED_EXAMPLES_CLASSES_VEC2_HPP
#define LUAEMBED_EXAMPLES_CLASSES_VEC2_HPP

#include <luaembed/Describe.hpp>

#include <string>

struct Vec2 {
	double x = 0;
	double y = 0;

	Vec2() = default;
	Vec2(double ax, double ay) : x(ax), y(ay) {}

	Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
	Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
	Vec2 operator*(double f) const { return {x * f, y * f}; }
	bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }

	double length() const;
	Vec2 normalized() const;
	std::string toString() const;
};

template <>
struct Lua::Describe<Vec2> {
	static constexpr const char* name = "Vec2";
	static void members(Lua::Metatable<Vec2>& mt);
};

#endif // LUAEMBED_EXAMPLES_CLASSES_VEC2_HPP
