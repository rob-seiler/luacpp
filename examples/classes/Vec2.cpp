#include "Vec2.hpp"

#include <luaembed/Bind.hpp>

#include <cmath>
#include <sstream>

double Vec2::length() const { return std::hypot(x, y); }

Vec2 Vec2::normalized() const {
	const double l = length();
	return l > 0 ? Vec2(x / l, y / l) : Vec2();
}

std::string Vec2::toString() const {
	std::ostringstream out;
	out << '(' << x << ", " << y << ')';
	return out.str();
}

// What scripts see of it. Operators and toString() need no line.
void Lua::Describe<Vec2>::members(Lua::Metatable<Vec2>& mt) {
	mt.constructor<double, double>();
	mt.property<&Vec2::x>("x");
	mt.property<&Vec2::y>("y");
	mt.method<&Vec2::length>("length");
	mt.method<&Vec2::normalized>("normalized");
}
