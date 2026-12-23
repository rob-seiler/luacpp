#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include "TestSupport.hpp"

// Reference semantics of class binding: class-typed properties and methods
// returning T& / T* hand out non-owning reference userdata that write through
// to the C++ object and keep their owner (`self`) alive. Free/static functions
// keep copy semantics — they have no Lua-side owner to anchor.

namespace Lua {
namespace {

struct RVec {
	RVec() = default;
	RVec(float x_, float y_) : x(x_), y(y_) {}
	RVec operator+(const RVec& o) const { return RVec(x + o.x, y + o.y); }
	float x = 0.0f;
	float y = 0.0f;
};
// On 64-bit, sizeof(RVec) == sizeof(void*) exercises the enlarged reference
// block (referenceBlockSize); Tracked (4 bytes) the plain one.

struct Tracked {
	inline static int alive = 0;
	int v = 0;
	Tracked() { ++alive; }
	Tracked(const Tracked& o) : v(o.v) { ++alive; }
	Tracked& operator=(const Tracked&) = default;
	~Tracked() { --alive; }
};

struct RBody {
	inline static int alive = 0;
	RVec    pos;
	Tracked tracked;

	RBody() { ++alive; }
	RBody(const RBody& o) : pos(o.pos), tracked(o.tracked) { ++alive; }
	RBody& operator=(const RBody&) = default;
	~RBody() { --alive; }

	RVec&       posRef() { return pos; }
	const RVec& posConstRef() const { return pos; }
	RVec*       posPtr() { return &pos; }
	RBody&      self() { return *this; }
	float       posX() const { return pos.x; }

	void setPosRef(const RVec& p) { pos = p; }
	void setPosPtr(RVec* p) { pos = *p; }
	void setPosVal(RVec p) { pos = p; }
};

struct ROuter {
	RBody body;
};

RVec g_freeVec;
RVec& freeVecRef() { return g_freeVec; }

class ReferenceSemanticsTest : public ::testing::Test {
protected:
	void SetUp() override {
		RBody::alive   = 0;
		Tracked::alive = 0;
		g_freeVec      = RVec{};
	}

	static void bindAll(State& lua) {
		Metatable<RVec>::registerMetatable(lua);
		Metatable<Tracked>::registerMetatable(lua);
		Metatable<RBody>::registerMetatable(lua);
		Metatable<ROuter>::registerMetatable(lua);

		lua.binding.constructor<RVec, float, float>("Vec");
		lua.binding.property<RVec, &RVec::x>("x");
		lua.binding.property<RVec, &RVec::y>("y");
		lua.binding.property<Tracked, &Tracked::v>("v");

		lua.binding.constructor<RBody>("Body");
		lua.binding.property<RBody, &RBody::pos>("pos");
		lua.binding.property<RBody, &RBody::tracked>("tracked");
		lua.binding.method<RBody, &RBody::posRef>("posRef");
		lua.binding.method<RBody, &RBody::posConstRef>("posConstRef");
		lua.binding.method<RBody, &RBody::posPtr>("posPtr");
		lua.binding.method<RBody, &RBody::self>("self");
		lua.binding.method<RBody, &RBody::posX>("posX");
		lua.binding.method<RBody, &RBody::setPosRef>("setPosRef");
		lua.binding.method<RBody, &RBody::setPosPtr>("setPosPtr");
		lua.binding.method<RBody, &RBody::setPosVal>("setPosVal");
		lua.binding.staticFunction<&freeVecRef>("Body", "freeVec");

		lua.binding.constructor<ROuter>("Outer");
		lua.binding.property<ROuter, &ROuter::body>("body");
	}
};

TEST_F(ReferenceSemanticsTest, ClassProperty_WritesThrough) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		b = Body()
		b.pos.x = 5
		px = b:posX()
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "px")), 5.0f);
}

TEST_F(ReferenceSemanticsTest, ClassProperty_NestedChainWritesThrough) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		o = Outer()
		o.body.pos.x = 7
		ox = o.body:posX()
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "ox")), 7.0f);
}

TEST_F(ReferenceSemanticsTest, ClassProperty_ReferenceKeepsOwnerAlive) {
	State lua(State::LibBase);
	bindAll(lua);
	// The Body itself is unreachable right away; only the reference to its
	// member survives. The anchor must keep the Body (and so `pos`) alive.
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		p = Body().pos
		collectgarbage(); collectgarbage()
		p.x = 3
		px = p.x
	)"), LuaError::Status::Ok);
	EXPECT_EQ(RBody::alive, 1);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "px")), 3.0f);

	ASSERT_EQ(lua.loadAndExecuteScript("p = nil; collectgarbage(); collectgarbage()"),
	          LuaError::Status::Ok);
	EXPECT_EQ(RBody::alive, 0);
}

TEST_F(ReferenceSemanticsTest, ReferenceCollection_DoesNotDestroyReferent) {
	{
		State lua(State::LibBase);
		bindAll(lua);
		ASSERT_EQ(lua.loadAndExecuteScript(R"(
			b = Body()
			for i = 1, 100 do local t = b.tracked; t.v = i end
			collectgarbage(); collectgarbage()
			v = b.tracked.v
		)"), LuaError::Status::Ok);
		EXPECT_EQ(Tracked::alive, 1) << "collected references must not run ~Tracked";
		EXPECT_EQ(readVar<int>(lua, "v"), 100);
	}
	EXPECT_EQ(Tracked::alive, 0);
	EXPECT_EQ(RBody::alive, 0);
}

TEST_F(ReferenceSemanticsTest, MethodReturns_AliasAndAnchorSelf) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		b = Body()
		b:posRef().x = 1
		r1 = b:posX()
		b:posConstRef().x = 2
		r2 = b:posX()
		b:posPtr().x = 3
		r3 = b:posX()

		dangling = Body():posRef()
		collectgarbage(); collectgarbage()
		dangling.y = 4
		r4 = dangling.y
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "r1")), 1.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "r2")), 2.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "r3")), 3.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "r4")), 4.0f);
	EXPECT_EQ(RBody::alive, 2) << "b plus the Body anchored by `dangling`";
}

TEST_F(ReferenceSemanticsTest, MethodReturningStarThis_IsSameObject) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		b = Body()
		b:self():self().pos.x = 9
		bx = b:posX()
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "bx")), 9.0f);
	EXPECT_EQ(RBody::alive, 1);
}

TEST_F(ReferenceSemanticsTest, ReferencesWorkAsArgumentsAndOperands) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		a = Body(); a.pos.x = 2
		b = Body()
		b:setPosRef(a.pos);  viaRef = b:posX()
		a.pos.x = 3
		b:setPosPtr(a.pos);  viaPtr = b:posX()
		a.pos.x = 4
		b:setPosVal(a.pos);  viaVal = b:posX()
		sum = (a.pos + b.pos).x
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaRef")), 2.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaPtr")), 3.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "viaVal")), 4.0f);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "sum")), 8.0f);
}

TEST_F(ReferenceSemanticsTest, HostReadsReferenceAsPointerToMember) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript("b = Body(); p = b.pos"), LuaError::Status::Ok);
	auto body = lua.variables.read<RBody*>("b");
	auto pos  = lua.variables.read<RVec*>("p");
	ASSERT_TRUE(body.has_value());
	ASSERT_TRUE(pos.has_value());
	EXPECT_EQ(*pos, &(*body)->pos);
}

TEST_F(ReferenceSemanticsTest, PropertySetter_CopiesFromReference) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		a = Body(); a.pos.x = 6
		b = Body()
		b.pos = a.pos
		a.pos.x = 0
		bx = b:posX()
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua, "bx")), 6.0f);
}

TEST_F(ReferenceSemanticsTest, FreeFunctionReturningReference_StillCopies) {
	State lua(State::LibBase);
	bindAll(lua);
	ASSERT_EQ(lua.loadAndExecuteScript(R"(
		v = Body.freeVec()
		v.x = 11
	)"), LuaError::Status::Ok);
	EXPECT_FLOAT_EQ(g_freeVec.x, 0.0f);
}

} // namespace
} // namespace Lua
