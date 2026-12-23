#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

// Bind::base<Derived, Base>: inherited methods/properties, derived objects
// accepted where a base is expected, transitive chains, multiple inheritance.

namespace Lua {
namespace {

struct Shape {
	inline static int alive = 0;
	std::string name = "shape";
	Shape() { ++alive; }
	Shape(const Shape& o) : name(o.name) { ++alive; }
	virtual ~Shape() { --alive; }
	virtual float area() const = 0;
	std::string describe() const { return name + ":" + std::to_string(static_cast<int>(area())); }
};

struct Circle : Shape {
	float radius;
	explicit Circle(float r) : radius(r) {}
	float area() const override { return 3.0f * radius * radius; }
	float diameter() const { return 2.0f * radius; }
};

struct Ring : Circle {
	float inner;
	Ring(float r, float i) : Circle(r), inner(i) {}
	float area() const override { return Circle::area() - 3.0f * inner * inner; }
};

struct Square : Shape {
	float side;
	explicit Square(float s) : side(s) {}
	float area() const override { return side * side; }
	std::string describe() const { return "square"; } // hides Shape::describe
};

// Multiple inheritance: Tagged sits behind Padding, so Widget* -> Tagged*
// needs a pointer adjustment.
struct Padding { double filler[4] = {1, 2, 3, 4}; };
struct Tagged {
	int tag = 0;
	int getTag() const { return tag; }
};
struct Widget : Padding, Tagged {
	Widget() { tag = 77; }
};

struct Unrelated { int v = 0; };

// Own property vs. inherited method of the same name.
struct Sized { int size() const { return 1; } };
struct SizedBox : Sized { int boxSize = 42; };

// Non-virtual diamond: two distinct A subobjects in D.
struct DA { int a = 1; int getA() const { return a; } };
struct DB1 : DA { int b1 = 2; };
struct DB2 : DA { int b2 = 3; };
struct DD : DB1, DB2 {};
int readB1(const DB1& b) { return b.b1; }

// Virtual diamond: one shared VA subobject.
struct VA { int a = 5; int getA() const { return a; } };
struct VB1 : virtual VA {};
struct VB2 : virtual VA {};
struct VD : VB1, VB2 {};

struct Holder { Circle circle{2.0f}; };

// Live inheritance chains (#34): late (re)binding on the base side.
struct LBase {
	int value = 3;
	int one() const { return 1; }
	int two() const { return 2; }
};
struct LDerived : LBase {
	int own = 9;
};
struct LGrand : LDerived {};

// Multiple inheritance lookup order: first declared base wins.
struct MFirst  { int who() const { return 1; } };
struct MSecond { int who() const { return 2; } int only() const { return 22; } };
struct MBoth : MFirst, MSecond {};

// A plain Shape* parameter rejects nil (raises); std::optional<Shape*> is the
// nullable spelling.
float totalArea(const Shape& a, std::optional<Shape*> b) {
	return a.area() + (b ? (*b)->area() : 0.0f);
}
float areaOf(Shape* s) { return s->area(); }
float areaOfConst(const Shape* s) { return s->area(); }
int   readTag(const Tagged& t) { return t.tag; }
float circleDiameter(const Circle& c) { return c.diameter(); }

class InheritanceTest : public ::testing::Test {
protected:
	void SetUp() override { Shape::alive = 0; }

	static void bindAll(State& lua) {
		Metatable<Shape>::registerMetatable(lua);
		Metatable<Circle>::registerMetatable(lua);
		Metatable<Ring>::registerMetatable(lua);
		Metatable<Square>::registerMetatable(lua);
		Metatable<Tagged>::registerMetatable(lua);
		Metatable<Widget>::registerMetatable(lua);
		Metatable<Unrelated>::registerMetatable(lua);
		Metatable<Holder>::registerMetatable(lua);

		lua.binding.base<Circle, Shape>();
		lua.binding.base<Ring, Circle>();
		lua.binding.base<Square, Shape>();
		lua.binding.base<Widget, Tagged>();

		// Members bound on the base AFTER the derived classes declared it.
		lua.binding.method<Shape, &Shape::area>("area");
		lua.binding.method<Shape, &Shape::describe>("describe");
		lua.binding.property<Shape, &Shape::name>("name");

		lua.binding.constructor<Circle, float>("Circle");
		lua.binding.property<Circle, &Circle::radius>("radius");
		lua.binding.method<Circle, &Circle::diameter>("diameter");
		lua.binding.staticFunction<&totalArea>("Circle", "totalArea");
		lua.binding.staticFunction<&areaOf>("Circle", "areaOf");
		lua.binding.staticFunction<&areaOfConst>("Circle", "areaOfConst");
		lua.binding.staticFunction<&circleDiameter>("Circle", "diameterOf");

		lua.binding.constructor<Ring, float, float>("Ring");

		lua.binding.constructor<Square, float>("Square");
		lua.binding.method<Square, &Square::describe>("describe");

		lua.binding.constructor<Widget>("Widget");
		lua.binding.method<Tagged, &Tagged::getTag>("getTag");
		lua.binding.property<Tagged, &Tagged::tag>("tag");
		lua.binding.staticFunction<&readTag>("Widget", "readTag");

		lua.binding.constructor<Unrelated>("Unrelated");
		lua.binding.constructor<Holder>("Holder");
		lua.binding.property<Holder, &Holder::circle>("circle");
	}

	static void run(State& lua, const char* src) {
		ASSERT_EQ(lua.loadAndExecuteScript(src), LuaError::Status::Ok) << src;
	}
};

TEST_F(InheritanceTest, InheritedMethodsAndPropertiesDispatchVirtually) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		c = Circle(2)
		a = c:area()            -- bound on Shape, overridden in Circle
		c.name = "disc"         -- Shape property, set through Circle
		n = c.name
		d = c:describe()
		r = c.radius            -- Circle's own property still works
		again = c:area()        -- second lookup, same result
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "a")), 12.0f);
	EXPECT_EQ(readVar<std::string>(lua, "n"), "disc");
	EXPECT_EQ(readVar<std::string>(lua, "d"), "disc:12");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "r")), 2.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "again")), 12.0f);
}

TEST_F(InheritanceTest, DerivedAcceptedAsPointerToConstBase) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		viaCircle = Circle.areaOfConst(Circle(1))
		viaRing = Circle.areaOfConst(Ring(2, 1))
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaCircle")), 3.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaRing")), 9.0f);
}

TEST_F(InheritanceTest, TransitiveChain) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		g = Ring(3, 1)
		a = g:area()            -- Shape binding, Ring override
		d = g:diameter()        -- Circle binding
		g.name = "ring"; n = g.name
		viaBase = Circle.diameterOf(g)
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "a")), 24.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "d")), 6.0f);
	EXPECT_EQ(readVar<std::string>(lua, "n"), "ring");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaBase")), 6.0f);
}

TEST_F(InheritanceTest, DerivedAcceptedWhereBaseIsExpected) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		total = Circle.totalArea(Circle(1), Square(2))   -- const Shape&, optional<Shape*>
		onlyOne = Circle.totalArea(Ring(2, 1), nil)
		viaPtr = Circle.areaOf(Square(3))                -- Shape*
		okNil = pcall(function() return Circle.areaOf(nil) end)
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "total")), 7.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "onlyOne")), 9.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaPtr")), 9.0f);
	EXPECT_FALSE(readVar<bool>(lua, "okNil")) << "plain Shape* still rejects nil";

	run(lua, "c = Circle(1)");
	auto asShape = lua.variables.read<Shape*>("c");
	auto asCircle = lua.variables.read<Circle*>("c");
	ASSERT_TRUE(asShape.has_value());
	ASSERT_TRUE(asCircle.has_value());
	EXPECT_EQ(*asShape, static_cast<Shape*>(*asCircle));
}

TEST_F(InheritanceTest, MultipleInheritanceAdjustsPointer) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		w = Widget()
		t1 = w:getTag()
		w.tag = 5
		t2 = w.tag
		t3 = Widget.readTag(w)
	)");
	EXPECT_EQ(readVar<int>(lua, "t1"), 77);
	EXPECT_EQ(readVar<int>(lua, "t2"), 5);
	EXPECT_EQ(readVar<int>(lua, "t3"), 5);

	Widget* widget = *lua.variables.read<Widget*>("w");
	auto asTagged = lua.variables.read<Tagged*>("w");
	ASSERT_TRUE(asTagged.has_value());
	EXPECT_EQ(*asTagged, static_cast<Tagged*>(widget));
	EXPECT_NE(static_cast<void*>(*asTagged), static_cast<void*>(widget))
		<< "test setup: Tagged must sit at a non-zero offset";
}

TEST_F(InheritanceTest, OwnBindingHidesInherited) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, "d = Square(3):describe()");
	EXPECT_EQ(readVar<std::string>(lua, "d"), "square");
}

TEST_F(InheritanceTest, ReferenceToDerivedMemberActsAsBase) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		h = Holder()
		h.circle.name = "held"
		n = h.circle.name
		total = Circle.totalArea(h.circle, nil)
	)");
	EXPECT_EQ(readVar<std::string>(lua, "n"), "held");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "total")), 12.0f);
}

TEST_F(InheritanceTest, NoDowncastAndUnrelatedRejected) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		okUnrelated = pcall(function() return Circle.totalArea(Unrelated(), nil) end)
		okSibling   = pcall(function() return Circle.diameterOf(Square(1)) end)
		okNumber    = pcall(function() return Circle.totalArea(5, nil) end)
	)");
	EXPECT_FALSE(readVar<bool>(lua, "okUnrelated"));
	EXPECT_FALSE(readVar<bool>(lua, "okSibling")) << "Square is a Shape, not a Circle";
	EXPECT_FALSE(readVar<bool>(lua, "okNumber"));
	EXPECT_EQ(lua.variables.read<Circle*>("nonexistent"), std::nullopt);
}

TEST_F(InheritanceTest, DerivedObjectsAreDestroyedAsDerived) {
	{
		State lua(State::LibBase);
		bindAll(lua);
		run(lua, "for i = 1, 10 do local c = Ring(2, 1); c:area() end; collectgarbage(); collectgarbage()");
		EXPECT_EQ(Shape::alive, 0);
		run(lua, "keep = Circle(1)");
		EXPECT_EQ(Shape::alive, 1);
	}
	EXPECT_EQ(Shape::alive, 0);
}

TEST_F(InheritanceTest, OwnPropertyBeatsInheritedMethodOfSameName) {
	State lua(State::LibBase);
	Metatable<Sized>::registerMetatable(lua);
	Metatable<SizedBox>::registerMetatable(lua);
	lua.binding.base<SizedBox, Sized>();
	lua.binding.method<Sized, &Sized::size>("size");
	lua.binding.property<SizedBox, &SizedBox::boxSize>("size");
	lua.binding.constructor<SizedBox>("SizedBox");
	run(lua, "b = SizedBox(); t = type(b.size); v = b.size; t2 = type(b.size)");
	EXPECT_EQ(readVar<std::string>(lua, "t"), "number");
	EXPECT_EQ(readVar<int>(lua, "v"), 42);
	EXPECT_EQ(readVar<std::string>(lua, "t2"), "number");
}

TEST_F(InheritanceTest, NonVirtualDiamondIsRejectedAsAmbiguous) {
	State lua(State::LibBase);
	Metatable<DA>::registerMetatable(lua);
	Metatable<DB1>::registerMetatable(lua);
	Metatable<DB2>::registerMetatable(lua);
	Metatable<DD>::registerMetatable(lua);
	lua.binding.base<DB1, DA>();
	lua.binding.base<DB2, DA>();
	lua.binding.base<DD, DB1>();
	lua.binding.base<DD, DB2>();
	lua.binding.method<DA, &DA::getA>("getA");
	lua.binding.constructor<DD>("DD");
	lua.binding.staticFunction<&readB1>("DD", "readB1");
	run(lua, R"(
		d = DD()
		ok, err = pcall(function() return d:getA() end)
		viaB1 = DD.readB1(d)          -- unambiguous base still works
	)");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("ambiguous"), std::string::npos)
		<< readVar<std::string>(lua, "err");
	EXPECT_EQ(readVar<int>(lua, "viaB1"), 2);
	EXPECT_EQ(lua.variables.read<DA*>("d"), std::nullopt) << "host read is ambiguous too";
}

TEST_F(InheritanceTest, CachedCastIsDroppedWhenALaterBaseMakesItAmbiguous) {
	State lua(State::LibBase);
	Metatable<DA>::registerMetatable(lua);
	Metatable<DB1>::registerMetatable(lua);
	Metatable<DB2>::registerMetatable(lua);
	Metatable<DD>::registerMetatable(lua);
	lua.binding.base<DB1, DA>();
	lua.binding.base<DD, DB1>();
	lua.binding.base<DD, DB2>();
	lua.binding.method<DA, &DA::getA>("getA");
	lua.binding.constructor<DD>("DD");
	run(lua, "d = DD(); a = d:getA(); a = d:getA()"); // DD -> DB1 -> DA cached
	EXPECT_EQ(readVar<int>(lua, "a"), 1);

	// DB2 : DA adds a second DA subobject reachable from DD.
	lua.binding.base<DB2, DA>();
	run(lua, "ok, err = pcall(function() return d:getA() end)");
	EXPECT_FALSE(readVar<bool>(lua, "ok"));
	EXPECT_NE(readVar<std::string>(lua, "err").find("ambiguous"), std::string::npos);
}

TEST_F(InheritanceTest, CachedCastsFollowEveryPathStep) {
	State lua(State::LibBase);
	bindAll(lua);
	run(lua, R"(
		g = Ring(3, 1)
		for i = 1, 3 do d = Circle.diameterOf(g); a = g:area() end
		w = Widget()
		for i = 1, 3 do t = Widget.readTag(w); u = w:getTag() end
	)");
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "d")), 6.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "a")), 24.0f);
	EXPECT_EQ(readVar<int>(lua, "t"), 77);
	EXPECT_EQ(readVar<int>(lua, "u"), 77);
}

template <int N>
struct Part {
	int v = N;
};
struct ManyParts : Part<0>, Part<1>, Part<2>, Part<3>, Part<4>,
                   Part<5>, Part<6>, Part<7>, Part<8>, Part<9> {};

template <int... N>
void bindParts(State& lua, std::integer_sequence<int, N...>) {
	(Metatable<Part<N>>::registerMetatable(lua), ...);
	Metatable<ManyParts>::registerMetatable(lua);
	(lua.binding.base<ManyParts, Part<N>>(), ...);
}

template <int... N>
bool partsCastCorrectly(State& lua, ManyParts* many, std::integer_sequence<int, N...>) {
	return ((lua.variables.read<Part<N>*>("m") == std::optional<Part<N>*>(static_cast<Part<N>*>(many))) && ...);
}

TEST_F(InheritanceTest, MoreCastTargetsThanCacheSlots) {
	// Ten targets for one class: the cast cache (eight slots) replaces
	// entries, and every cast still lands on the right subobject.
	State lua(State::LibBase);
	bindParts(lua, std::make_integer_sequence<int, 10>{});
	lua.binding.constructor<ManyParts>("ManyParts");
	run(lua, "m = ManyParts()");
	ManyParts* many = *lua.variables.read<ManyParts*>("m");
	for (int round = 0; round < 3; ++round) {
		EXPECT_TRUE(partsCastCorrectly(lua, many, std::make_integer_sequence<int, 10>{})) << round;
	}
}

TEST_F(InheritanceTest, VirtualDiamondIsAccepted) {
	State lua(State::LibBase);
	Metatable<VA>::registerMetatable(lua);
	Metatable<VB1>::registerMetatable(lua);
	Metatable<VB2>::registerMetatable(lua);
	Metatable<VD>::registerMetatable(lua);
	lua.binding.base<VB1, VA>();
	lua.binding.base<VB2, VA>();
	lua.binding.base<VD, VB1>();
	lua.binding.base<VD, VB2>();
	lua.binding.method<VA, &VA::getA>("getA");
	lua.binding.constructor<VD>("VD");
	run(lua, "v = VD(); a = v:getA()");
	EXPECT_EQ(readVar<int>(lua, "a"), 5);
	VD* vd = *lua.variables.read<VD*>("v");
	EXPECT_EQ(lua.variables.read<VA*>("v"), std::optional<VA*>(static_cast<VA*>(vd)));
}

TEST_F(InheritanceTest, BaseRequiresRegisteredMetatables) {
	State lua(State::LibBase);
	Metatable<Shape>::registerMetatable(lua);
	EXPECT_THROW((lua.binding.base<Circle, Shape>()), std::runtime_error);

	State other(State::LibBase);
	Metatable<Circle>::registerMetatable(other);
	EXPECT_THROW((other.binding.base<Circle, Shape>()), std::runtime_error);
}

class LiveChainTest : public InheritanceTest {
protected:
	static void bindChain(State& lua) {
		Metatable<LBase>::registerMetatable(lua);
		Metatable<LDerived>::registerMetatable(lua);
		Metatable<LGrand>::registerMetatable(lua);
		lua.binding.base<LDerived, LBase>();
		lua.binding.base<LGrand, LDerived>();
		lua.binding.constructor<LDerived>("LDerived");
		lua.binding.constructor<LGrand>("LGrand");
	}
	static bool indexIsTable(State& lua, const char* expr) {
		lua.openLibrary(State::LibDebug); // class metatables are hidden from getmetatable
		const std::string src = std::string("isTable = type(debug.getmetatable(") + expr +
		                        ").__index) == 'table'";
		EXPECT_EQ(lua.loadAndExecuteScript(src.c_str()), LuaError::Status::Ok);
		return readVar<bool>(lua, "isTable");
	}
};

TEST_F(LiveChainTest, MethodsOnlyClassesUseTheTableFastPath) {
	State lua(State::LibBase);
	bindChain(lua);
	lua.binding.method<LBase, &LBase::one>("m");
	run(lua, "d = LDerived(); g = LGrand(); a = d:m(); b = g:m()");
	EXPECT_EQ(readVar<int>(lua, "a"), 1);
	EXPECT_EQ(readVar<int>(lua, "b"), 1);
	EXPECT_TRUE(indexIsTable(lua, "d"));
	EXPECT_TRUE(indexIsTable(lua, "g"));
}

TEST_F(LiveChainTest, RebindingABaseMethodAfterUseIsVisibleInDerived) {
	State lua(State::LibBase);
	bindChain(lua);
	lua.binding.method<LBase, &LBase::one>("m");
	run(lua, "d = LDerived(); g = LGrand(); a = d:m(); b = g:m()");
	lua.binding.method<LBase, &LBase::two>("m");
	run(lua, "a = d:m(); b = g:m()");
	EXPECT_EQ(readVar<int>(lua, "a"), 2);
	EXPECT_EQ(readVar<int>(lua, "b"), 2);
}

TEST_F(LiveChainTest, OwnPropertyBoundAfterInheritedLookupTakesPrecedence) {
	State lua(State::LibBase);
	bindChain(lua);
	lua.binding.method<LBase, &LBase::one>("own");
	run(lua, "d = LDerived(); before = type(d.own)");
	EXPECT_EQ(readVar<std::string>(lua, "before"), "function");

	lua.binding.property<LDerived, &LDerived::own>("own");
	run(lua, "after = d.own; d.own = 5; written = d.own");
	EXPECT_EQ(readVar<int>(lua, "after"), 9);
	EXPECT_EQ(readVar<int>(lua, "written"), 5);
}

TEST_F(LiveChainTest, PropertyAddedToBaseSwitchesDerivedOffTheFastPath) {
	State lua(State::LibBase);
	bindChain(lua);
	lua.binding.method<LBase, &LBase::one>("m");
	run(lua, "g = LGrand(); a = g:m()");
	ASSERT_TRUE(indexIsTable(lua, "g"));

	lua.binding.property<LBase, &LBase::value>("value");
	run(lua, "v = g.value; g.value = 8; w = g.value; a = g:m()");
	EXPECT_FALSE(indexIsTable(lua, "g"));
	EXPECT_EQ(readVar<int>(lua, "v"), 3);
	EXPECT_EQ(readVar<int>(lua, "w"), 8);
	EXPECT_EQ(readVar<int>(lua, "a"), 1);
}

TEST_F(LiveChainTest, BaseWithPropertiesDeclaredLaterSwitchesDerived) {
	State lua(State::LibBase);
	Metatable<LBase>::registerMetatable(lua);
	Metatable<LDerived>::registerMetatable(lua);
	lua.binding.property<LBase, &LBase::value>("value");
	lua.binding.constructor<LDerived>("LDerived");
	lua.binding.base<LDerived, LBase>();
	run(lua, "d = LDerived(); v = d.value");
	EXPECT_EQ(readVar<int>(lua, "v"), 3);
}

TEST_F(LiveChainTest, UnknownKeysReadNilAndRejectWrites) {
	State lua(State::LibBase);
	bindChain(lua);
	lua.binding.method<LBase, &LBase::one>("m");
	run(lua, "d = LDerived(); missing = d.nothing == nil");
	EXPECT_TRUE(readVar<bool>(lua, "missing"));
	EXPECT_NE(lua.loadAndExecuteScript("d.nothing = 1"), LuaError::Status::Ok);
}

TEST_F(LiveChainTest, MultipleBasesResolveInDeclarationOrder) {
	State lua(State::LibBase);
	Metatable<MFirst>::registerMetatable(lua);
	Metatable<MSecond>::registerMetatable(lua);
	Metatable<MBoth>::registerMetatable(lua);
	lua.binding.base<MBoth, MFirst>();
	lua.binding.base<MBoth, MSecond>();
	lua.binding.base<MBoth, MFirst>(); // re-declaring keeps the order
	lua.binding.method<MFirst, &MFirst::who>("who");
	lua.binding.method<MSecond, &MSecond::who>("who");
	lua.binding.method<MSecond, &MSecond::only>("only");
	lua.binding.constructor<MBoth>("MBoth");
	run(lua, "b = MBoth(); w = b:who(); o = b:only()");
	EXPECT_EQ(readVar<int>(lua, "w"), 1);
	EXPECT_EQ(readVar<int>(lua, "o"), 22);
}

} // namespace
} // namespace Lua
