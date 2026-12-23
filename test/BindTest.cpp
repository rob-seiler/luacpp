#include <gtest/gtest.h>

#include <luaembed/State.hpp>
#include <luaembed/Table.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/LuaRef.hpp>

#include "TestSupport.hpp"

#include <cmath>
#include <optional>

namespace Lua {


// ============================================================================
// Test Types
// ============================================================================
// Wrapped in an anonymous namespace so these test-local types do not collide
// with same-named types in other test TUs (e.g. TypeSafetyTest.cpp also
// defines `Point` and `Counter`). Without this, both would resolve to
// `Lua::Point` / `Lua::Counter` and the differing definitions would violate
// the ODR.
namespace {

struct Point {
    Point(float x_, float y_) : x(x_), y(y_) {}
    Point operator+(const Point& rhs) const { return Point(x + rhs.x, y + rhs.y); }
    float x, y;
};

struct Resource {
    explicit Resource(int id_) : id(id_), moveCount(0) {}

    Resource(const Resource&) = delete;
    Resource& operator=(const Resource&) = delete;

    Resource(Resource&& other) noexcept : id(other.id), moveCount(other.moveCount + 1) {
        other.id = -1;
    }

    Resource& operator=(Resource&& other) noexcept {
        if (this != &other) {
            id = other.id;
            moveCount = other.moveCount + 1;
            other.id = -1;
        }
        return *this;
    }

    int id;
    int moveCount;
};

struct Line {
    Line(Point start_, Point end_) : start(start_), end(end_) {}
    Point start;
    Point end;
};

struct Counter {
    explicit Counter(int value_) : value(value_) {}
    Counter operator+(const Counter& rhs) const { return Counter(value + rhs.value); }
    int value;
};

struct Vec {
    float x, y;
    Vec(float ax = 0, float ay = 0) : x(ax), y(ay) {}
    Vec operator+(const Vec& rhs) const { return Vec(x + rhs.x, y + rhs.y); }

    float length() const { return std::sqrt(x * x + y * y); }
    Vec scaled(float s) const { return Vec(x * s, y * s); }
    float dot(const Vec& o) const { return x * o.x + y * o.y; }
    void reset() { x = 0; y = 0; }
    int count(int a, int b, int c) const { return a + b + c; }
};

struct Other {
    int value;
    explicit Other(int v = 0) : value(v) {}
    int doubled() const { return value * 2; }
};

struct Stringable {
    int value;
    explicit Stringable(int v) : value(v) {}
    std::string toString() const { return "Stringable(" + std::to_string(value) + ")"; }
};

struct Comparable {
    int value;
    explicit Comparable(int v) : value(v) {}
    bool operator<(const Comparable& rhs) const { return value < rhs.value; }
    bool operator<=(const Comparable& rhs) const { return value <= rhs.value; }
    bool operator==(const Comparable& rhs) const { return value == rhs.value; }
};

struct Particle {
    float x, y;
    int health;
    std::string name;
    Vec velocity;

    Particle(float ax, float ay, int h)
        : x(ax), y(ay), health(h), name("particle"), velocity(0, 0) {}
};

} // namespace (test types)

// ============================================================================
// Constructor Binding Tests
// ============================================================================

TEST(BindConstructorTest, BasicConstructor) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = "p = Point(3.5, 4.5)";
    lua.loadAndExecuteScript(src);

    Point* p = readVar<Point*>(lua,"p");
    ASSERT_NE(p, nullptr);
    EXPECT_FLOAT_EQ(p->x, 3.5f);
    EXPECT_FLOAT_EQ(p->y, 4.5f);
}

// void* (and other non-class pointer types) is opaque to our type system —
// there's no metatable name we can verify against. Only light userdata is
// accepted; full userdata is refused so the optional<T> "wrong type →
// nullopt" contract holds for raw pointers.
TEST(BindConstructorTest, ReadVariableVoidPtrRejectsFullUserdata) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    lua.loadAndExecuteScript("p = Point(1.0, 2.0)");

    // p is a full userdata. void* must refuse — no metatable check possible.
    auto asVoid = lua.variables.read<void*>("p");
    EXPECT_FALSE(asVoid.has_value())
        << "void* must not accept full userdata blindly";

    // The typed read still works.
    auto asPoint = lua.variables.read<Point*>("p");
    EXPECT_TRUE(asPoint.has_value());
}

TEST(BindConstructorTest, ReadVariableVoidPtrAcceptsLightUserdata) {
    State lua(State::LibNone);
    int sentinel = 42;
    lua.variables.write<void*>("ptr", &sentinel);   // pushes light userdata
    auto p = lua.variables.read<void*>("ptr");
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, &sentinel);
}

// executeFunctionReturning<T*> for a bound type must surface a non-null
// optional: bound objects are full userdata with their metatable, and the
// read routes through Stack<T>::tryGet (the same path readVariable<T*>
// uses) which has the correct metatable check for full userdata.
TEST(BindConstructorTest, executeFunctionReturningClassPointer) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");
    lua.loadAndExecuteScript("function make() return Point(3, 4) end");

    auto p = lua.executeFunctionReturning<Point*>("make");
    ASSERT_TRUE(p.has_value())
        << "class-pointer return values must come back through tryGet's "
           "metatable check, not the broken getTypeFor gate";
    ASSERT_NE(*p, nullptr);
    EXPECT_FLOAT_EQ((*p)->x, 3.0f);
    EXPECT_FLOAT_EQ((*p)->y, 4.0f);
}

// Bound ctors, methods, properties and metamethods construct a transient
// `State L(lvm)` in their C trampolines. Inside a coroutine, lvm is the
// coroutine's lua_State (not the registered main thread). The registry
// must resolve sub-thread wrappers to their main thread's context via
// LUA_RIDX_MAINTHREAD — otherwise the transient wrapper would adopt the
// coroutine as a fresh VM and lua_close it on scope exit.
TEST(BindConstructorTest, boundCtorSurvivesCoroutineInvocation) {
    State lua(State::LibBase | State::LibCoroutine);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    // Construct Point INSIDE a coroutine — invokeConstructor's `State L(lvm)`
    // receives the coroutine thread. The wrapper must NOT close it on scope
    // exit.
    lua.loadAndExecuteScript(R"(
        co = coroutine.create(function()
            return Point(7, 11)
        end)
        ok, p = coroutine.resume(co)
    )");

    auto ok = lua.variables.read<bool>("ok");
    ASSERT_TRUE(ok.has_value());
    EXPECT_TRUE(*ok) << "coroutine.resume failed; bound ctor in coroutine is broken";
    auto p = lua.variables.read<Point*>("p");
    ASSERT_TRUE(p.has_value());
    ASSERT_NE(*p, nullptr);
    EXPECT_FLOAT_EQ((*p)->x, 7.0f);
    EXPECT_FLOAT_EQ((*p)->y, 11.0f);
}

// readVariable<T*> on a userdata carrying a DIFFERENT metatable must return
// nullopt, not raise a Lua error. The read happens at the host boundary
// (no enclosing pcall), so an erroring luaL_checkudata would kill the
// program — tryGet uses luaL_testudata which returns nullptr on mismatch.
TEST(BindConstructorTest, ReadVariableWrongUserdataType_ReturnsNullopt) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    Metatable<Counter>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");
    lua.binding.constructor<Counter, int>("Counter");

    lua.loadAndExecuteScript("c = Counter(42)");

    // c is a Counter userdata; asking for a Point* must NOT crash.
    auto asPoint = lua.variables.read<Point*>("c");
    EXPECT_FALSE(asPoint.has_value());

    // The correct type still resolves.
    auto asCounter = lua.variables.read<Counter*>("c");
    ASSERT_TRUE(asCounter.has_value());
    EXPECT_EQ((*asCounter)->value, 42);

    // A missing global is likewise nullopt, not a crash.
    EXPECT_FALSE(lua.variables.read<Point*>("doesNotExist").has_value());
}

TEST(BindConstructorTest, SingleArgumentConstructor) {
    State lua(State::LibBase);
    Metatable<Counter>::registerMetatable(lua);
    lua.binding.constructor<Counter, int>("Counter");

    const char* src = "c = Counter(42)";
    lua.loadAndExecuteScript(src);

    Counter* c = readVar<Counter*>(lua,"c");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->value, 42);
}

TEST(BindConstructorTest, ConstructorWithOperators) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = "p1 = Point(1, 2); p2 = Point(3, 4); result = p1 + p2";
    lua.loadAndExecuteScript(src);

    Point* result = readVar<Point*>(lua,"result");
    ASSERT_NE(result, nullptr);
    EXPECT_FLOAT_EQ(result->x, 4.0f);
    EXPECT_FLOAT_EQ(result->y, 6.0f);
}

TEST(BindConstructorTest, MultipleConstructors) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    Metatable<Counter>::registerMetatable(lua);

    lua.binding.constructor<Point, float, float>("Point");
    lua.binding.constructor<Counter, int>("Counter");

    const char* src = "p = Point(1.5, 2.5); c = Counter(42)";
    lua.loadAndExecuteScript(src);

    Point* p = readVar<Point*>(lua,"p");
    ASSERT_NE(p, nullptr);
    EXPECT_FLOAT_EQ(p->x, 1.5f);
    EXPECT_FLOAT_EQ(p->y, 2.5f);

    Counter* c = readVar<Counter*>(lua,"c");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->value, 42);
}

TEST(BindConstructorTest, ConstructorWithUserdataArgs) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    Metatable<Line>::registerMetatable(lua);

    lua.binding.constructor<Point, float, float>("Point");
    lua.binding.constructor<Line, Point, Point>("Line");

    const char* src = "start = Point(0, 0); finish = Point(10, 20); line = Line(start, finish)";
    lua.loadAndExecuteScript(src);

    Line* line = readVar<Line*>(lua,"line");
    ASSERT_NE(line, nullptr);
    EXPECT_FLOAT_EQ(line->start.x, 0.0f);
    EXPECT_FLOAT_EQ(line->start.y, 0.0f);
    EXPECT_FLOAT_EQ(line->end.x, 10.0f);
    EXPECT_FLOAT_EQ(line->end.y, 20.0f);
}

TEST(BindConstructorTest, ConstructorWithInlineUserdataArgs) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    Metatable<Line>::registerMetatable(lua);

    lua.binding.constructor<Point, float, float>("Point");
    lua.binding.constructor<Line, Point, Point>("Line");

    const char* src = "line = Line(Point(1, 2), Point(3, 4))";
    lua.loadAndExecuteScript(src);

    Line* line = readVar<Line*>(lua,"line");
    ASSERT_NE(line, nullptr);
    EXPECT_FLOAT_EQ(line->start.x, 1.0f);
    EXPECT_FLOAT_EQ(line->start.y, 2.0f);
    EXPECT_FLOAT_EQ(line->end.x, 3.0f);
    EXPECT_FLOAT_EQ(line->end.y, 4.0f);
}

TEST(BindConstructorTest, NonCopyableType) {
    State lua(State::LibBase);
    Metatable<Resource>::registerMetatable(lua);
    lua.binding.constructor<Resource, int>("Resource");

    lua.registerNativeFunction("getId", [](lua_State* lvm) -> int {
        State L(lvm);
        Resource* res = L.getArgument<Resource*>(1);
        L.pushToStack(res->id);
        return 1;
    });

    const char* src = "r = Resource(123); id = getId(r)";
    lua.loadAndExecuteScript(src);

    int id = readVar<int>(lua,"id");
    EXPECT_EQ(id, 123);

    Resource* r = readVar<Resource*>(lua,"r");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->id, 123);
    EXPECT_EQ(r->moveCount, 0); // constructed in place, never moved
}

TEST(BindConstructorTest, MultipleNonCopyableInstances) {
    State lua(State::LibBase);
    Metatable<Resource>::registerMetatable(lua);
    lua.binding.constructor<Resource, int>("Resource");

    const char* src = R"(
        r1 = Resource(100)
        r2 = Resource(200)
        r3 = Resource(300)
    )";
    lua.loadAndExecuteScript(src);

    Resource* r1 = readVar<Resource*>(lua,"r1");
    Resource* r2 = readVar<Resource*>(lua,"r2");
    Resource* r3 = readVar<Resource*>(lua,"r3");

    ASSERT_NE(r1, nullptr);
    ASSERT_NE(r2, nullptr);
    ASSERT_NE(r3, nullptr);

    EXPECT_EQ(r1->id, 100);
    EXPECT_EQ(r2->id, 200);
    EXPECT_EQ(r3->id, 300);

    EXPECT_EQ(r1->moveCount, 0);
    EXPECT_EQ(r2->moveCount, 0);
    EXPECT_EQ(r3->moveCount, 0);
}

TEST(BindConstructorTest, ConstructorCallSemantics) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = R"(
        p1 = Point(1, 2)
        local p2 = Point(3, 4)
        function makePoint()
            return Point(5, 6)
        end
        p3 = makePoint()
    )";
    lua.loadAndExecuteScript(src);

    Point* p1 = readVar<Point*>(lua,"p1");
    ASSERT_NE(p1, nullptr);
    EXPECT_FLOAT_EQ(p1->x, 1.0f);
    EXPECT_FLOAT_EQ(p1->y, 2.0f);

    Point* p3 = readVar<Point*>(lua,"p3");
    ASSERT_NE(p3, nullptr);
    EXPECT_FLOAT_EQ(p3->x, 5.0f);
    EXPECT_FLOAT_EQ(p3->y, 6.0f);
}

TEST(BindConstructorTest, ComplexExpression) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = "result = Point(1, 2) + Point(3, 4) + Point(5, 6)";
    lua.loadAndExecuteScript(src);

    Point* result = readVar<Point*>(lua,"result");
    ASSERT_NE(result, nullptr);
    EXPECT_FLOAT_EQ(result->x, 9.0f);
    EXPECT_FLOAT_EQ(result->y, 12.0f);
}

TEST(BindConstructorTest, ConstructorInTable) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = R"(
        points = {
            Point(1, 2),
            Point(3, 4),
            Point(5, 6)
        }
    )";
    lua.loadAndExecuteScript(src);

    lua.loadAndExecuteScript("first = points[1]");
    Point* first = readVar<Point*>(lua,"first");
    ASSERT_NE(first, nullptr);
    EXPECT_FLOAT_EQ(first->x, 1.0f);
    EXPECT_FLOAT_EQ(first->y, 2.0f);
}

TEST(BindConstructorTest, ConstructorInLoop) {
    State lua(State::LibBase);
    Metatable<Counter>::registerMetatable(lua);
    lua.binding.constructor<Counter, int>("Counter");

    const char* src = R"(
        sum = Counter(0)
        for i = 1, 5 do
            sum = sum + Counter(i)
        end
    )";
    lua.loadAndExecuteScript(src);

    Counter* sum = readVar<Counter*>(lua,"sum");
    ASSERT_NE(sum, nullptr);
    EXPECT_EQ(sum->value, 15);
}

TEST(BindConstructorTest, ErrorHandling_WrongArgCount) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    // A missing number is an error (std::optional<float> for optional ones).
    lua.diagnostics.setLogger(nullptr);
    EXPECT_EQ(lua.loadAndExecuteScript("p = Point(1)"), LuaError::Status::RuntimeError);

    const char* src2 = "p = Point(1, 2, 3, 4)";
    lua.loadAndExecuteScript(src2);

    Point* p2 = readVar<Point*>(lua,"p");
    ASSERT_NE(p2, nullptr);
    EXPECT_FLOAT_EQ(p2->x, 1.0f);
    EXPECT_FLOAT_EQ(p2->y, 2.0f);
}

// A missing trailing argument reads as nil, not as the metatable the
// constructor pushes before reading its arguments.
struct OptionalCtorArg {
    int a;
    int b;
    OptionalCtorArg(int x, std::optional<int> y) : a(x), b(y.value_or(-1)) {}
};

struct RefCtorArg {
    bool wasNil;
    explicit RefCtorArg(LuaRef r) : wasNil(r.isNil()) {}
};

TEST(BindConstructorTest, MissingArgumentsReadAsNil) {
    State lua(State::LibBase);
    Metatable<OptionalCtorArg>::registerMetatable(lua);
    Metatable<RefCtorArg>::registerMetatable(lua);
    lua.binding.constructor<OptionalCtorArg, int, std::optional<int>>("OptionalCtorArg");
    lua.binding.constructor<RefCtorArg, LuaRef>("RefCtorArg");

    ASSERT_EQ(lua.loadAndExecuteScript(
        "o = OptionalCtorArg(1); p = OptionalCtorArg(1, 2); r = RefCtorArg()"),
        LuaError::Status::Ok);
    auto* o = readVar<OptionalCtorArg*>(lua, "o");
    auto* p = readVar<OptionalCtorArg*>(lua, "p");
    auto* r = readVar<RefCtorArg*>(lua, "r");
    ASSERT_NE(o, nullptr);
    ASSERT_NE(p, nullptr);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(o->b, -1);
    EXPECT_EQ(p->b, 2);
    EXPECT_TRUE(r->wasNil);
}

TEST(BindConstructorTest, ErrorHandling_WrongUserdataType) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    Metatable<Line>::registerMetatable(lua);
    Metatable<Counter>::registerMetatable(lua);

    lua.binding.constructor<Point, float, float>("Point");
    lua.binding.constructor<Line, Point, Point>("Line");
    lua.binding.constructor<Counter, int>("Counter");

    const char* src = "c = Counter(5); line = Line(c, c)";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

TEST(BindConstructorTest, ErrorHandling_NilArgument) {
    State lua(State::LibBase);
    Metatable<Point>::registerMetatable(lua);
    lua.binding.constructor<Point, float, float>("Point");

    const char* src = "p = Point(nil, 2)";
    lua.loadAndExecuteScript(src);
    // Just verify it doesn't crash; behavior depends on getArgument implementation
}

TEST(BindConstructorTest, ZeroSizedType) {
    struct Empty {
        Empty() = default;
    };

    State lua(State::LibBase);
    Metatable<Empty>::registerMetatable(lua);
    lua.binding.constructor<Empty>("Empty");

    const char* src = "e = Empty()";
    lua.loadAndExecuteScript(src);

    Empty* e = readVar<Empty*>(lua,"e");
    EXPECT_NE(e, nullptr);
}

TEST(BindConstructorTest, LargeType) {
    struct Large {
        Large(int val) {
            for (int i = 0; i < 1000; ++i) {
                data[i] = val;
            }
        }
        int data[1000];
    };

    State lua(State::LibBase);
    Metatable<Large>::registerMetatable(lua);
    lua.binding.constructor<Large, int>("Large");

    const char* src = "big = Large(42)";
    lua.loadAndExecuteScript(src);

    Large* big = readVar<Large*>(lua,"big");
    ASSERT_NE(big, nullptr);
    EXPECT_EQ(big->data[0], 42);
    EXPECT_EQ(big->data[999], 42);
}

// ============================================================================
// Method Binding Tests
// ============================================================================

TEST(BindMethodTest, PrimitiveReturn) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::length>("length");

    const char* src = "v = Vec(3, 4); result = v:length()";
    lua.loadAndExecuteScript(src);

    float result = static_cast<float>(readVar<double>(lua,"result"));
    EXPECT_FLOAT_EQ(result, 5.0f);
}

TEST(BindMethodTest, UserdataReturn) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::scaled>("scaled");

    const char* src = "v = Vec(2, 3); result = v:scaled(2.5)";
    lua.loadAndExecuteScript(src);

    Vec* result = readVar<Vec*>(lua,"result");
    ASSERT_NE(result, nullptr);
    EXPECT_FLOAT_EQ(result->x, 5.0f);
    EXPECT_FLOAT_EQ(result->y, 7.5f);
}

TEST(BindMethodTest, UserdataArg) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::dot>("dot");

    const char* src = "v1 = Vec(3, 4); v2 = Vec(1, 2); result = v1:dot(v2)";
    lua.loadAndExecuteScript(src);

    float result = static_cast<float>(readVar<double>(lua,"result"));
    EXPECT_FLOAT_EQ(result, 11.0f);
}

TEST(BindMethodTest, VoidReturn) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::reset>("reset");

    const char* src = "v = Vec(7, 8); v:reset()";
    lua.loadAndExecuteScript(src);

    Vec* v = readVar<Vec*>(lua,"v");
    ASSERT_NE(v, nullptr);
    EXPECT_FLOAT_EQ(v->x, 0.0f);
    EXPECT_FLOAT_EQ(v->y, 0.0f);
}

TEST(BindMethodTest, MultipleArgs) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::count>("count");

    const char* src = "v = Vec(0, 0); result = v:count(1, 2, 3)";
    lua.loadAndExecuteScript(src);

    int result = readVar<int>(lua,"result");
    EXPECT_EQ(result, 6);
}

TEST(BindMethodTest, WrongSelfType_Errors) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<Other>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.constructor<Other, int>("Other");
    lua.binding.method<Vec, &Vec::length>("length");

    const char* src = "o = Other(42); result = Vec.length(o)";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

TEST(BindMethodTest, WrongArgType_Errors) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::dot>("dot");

    const char* src = "v = Vec(1, 2); result = v:dot(42)";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

TEST(BindMethodTest, MethodAndOperatorsCoexist) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::length>("length");

    const char* src = "v1 = Vec(3, 0); v2 = Vec(0, 4); result = (v1 + v2):length()";
    lua.loadAndExecuteScript(src);

    float result = static_cast<float>(readVar<double>(lua,"result"));
    EXPECT_FLOAT_EQ(result, 5.0f);
}

TEST(BindMethodTest, MultipleMethods) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.method<Vec, &Vec::length>("length");
    lua.binding.method<Vec, &Vec::scaled>("scaled");
    lua.binding.method<Vec, &Vec::dot>("dot");

    const char* src =
        "v1 = Vec(3, 4);"
        "v2 = Vec(1, 0);"
        "len = v1:length();"
        "sc = v1:scaled(0.5);"
        "d = v1:dot(v2)";
    lua.loadAndExecuteScript(src);

    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"len")), 5.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"d")), 3.0f);

    Vec* sc = readVar<Vec*>(lua,"sc");
    ASSERT_NE(sc, nullptr);
    EXPECT_FLOAT_EQ(sc->x, 1.5f);
    EXPECT_FLOAT_EQ(sc->y, 2.0f);
}

TEST(BindMethodTest, MethodOnDifferentTypes) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<Other>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.constructor<Other, int>("Other");
    lua.binding.method<Vec, &Vec::length>("length");
    lua.binding.method<Other, &Other::doubled>("doubled");

    const char* src =
        "v = Vec(3, 4);"
        "o = Other(21);"
        "vLen = v:length();"
        "oDbl = o:doubled()";
    lua.loadAndExecuteScript(src);

    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"vLen")), 5.0f);
    EXPECT_EQ(readVar<int>(lua,"oDbl"), 42);
}

// ============================================================================
// __tostring Tests
// ============================================================================

TEST(BindToStringTest, AutoRegisteredForTypesWithToString) {
    State lua(State::LibBase);
    Metatable<Stringable>::registerMetatable(lua);
    lua.binding.constructor<Stringable, int>("Stringable");

    const char* src = "s = Stringable(42); result = tostring(s)";
    lua.loadAndExecuteScript(src);

    std::string result = readVar<std::string>(lua,"result");
    EXPECT_EQ(result, "Stringable(42)");
}

TEST(BindToStringTest, NotRegisteredForTypesWithoutToString) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");

    const char* src = "v = Vec(1, 2); result = tostring(v)";
    lua.loadAndExecuteScript(src);

    // Without toString(), Lua falls back to the default "<__name>: <address>" format
    // (luaL_newmetatable auto-sets __name to the registered metatable name,
    // which defaults to "luaembed." + the qualified type name).
    std::string result = readVar<std::string>(lua,"result");
    EXPECT_FALSE(result.empty());
    EXPECT_NE(result.find(": "), std::string::npos);
    EXPECT_EQ(result.rfind("luaembed.", 0), 0u) << result;
}

TEST(BindToStringTest, UsedByLuaConcatenation) {
    State lua(State::LibBase);
    Metatable<Stringable>::registerMetatable(lua);
    lua.binding.constructor<Stringable, int>("Stringable");

    const char* src = "s = Stringable(7); result = '' .. tostring(s)";
    lua.loadAndExecuteScript(src);

    std::string result = readVar<std::string>(lua,"result");
    EXPECT_EQ(result, "Stringable(7)");
}

// ============================================================================
// Comparison Operator Auto-Registration Tests (__lt, __le)
// ============================================================================

TEST(BindComparisonTest, LessThan) {
    State lua(State::LibBase);
    Metatable<Comparable>::registerMetatable(lua);
    lua.binding.constructor<Comparable, int>("Cmp");

    const char* src = R"(
        a = Cmp(3); b = Cmp(5)
        ltTrue  = a < b
        ltFalse = b < a
        ltSelf  = a < a
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"ltTrue"));
    EXPECT_FALSE(readVar<bool>(lua,"ltFalse"));
    EXPECT_FALSE(readVar<bool>(lua,"ltSelf"));
}

TEST(BindComparisonTest, LessEqual) {
    State lua(State::LibBase);
    Metatable<Comparable>::registerMetatable(lua);
    lua.binding.constructor<Comparable, int>("Cmp");

    const char* src = R"(
        a = Cmp(3); b = Cmp(5); c = Cmp(3)
        leLess  = a <= b
        leEqual = a <= c
        leMore  = b <= a
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"leLess"));
    EXPECT_TRUE(readVar<bool>(lua,"leEqual"));
    EXPECT_FALSE(readVar<bool>(lua,"leMore"));
}

// ============================================================================
// Mixed-Type Operator Tests
// ============================================================================

namespace {

struct ScalarVec {
    float x, y;
    explicit ScalarVec(float ax = 0, float ay = 0) : x(ax), y(ay) {}
    ScalarVec operator+(const ScalarVec& rhs) const { return ScalarVec(x + rhs.x, y + rhs.y); }
    ScalarVec operator-(const ScalarVec& rhs) const { return ScalarVec(x - rhs.x, y - rhs.y); }
    ScalarVec operator*(double s) const { return ScalarVec(static_cast<float>(x * s), static_cast<float>(y * s)); }
    ScalarVec operator/(double s) const { return ScalarVec(static_cast<float>(x / s), static_cast<float>(y / s)); }
};

inline ScalarVec operator*(double s, const ScalarVec& v) {
    return ScalarVec(static_cast<float>(s * v.x), static_cast<float>(s * v.y));
}

} // namespace

TEST(BindMixedOpTest, VecMulScalar) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");

    const char* src = "v = Vec(2, 3); result = v * 2.5";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 5.0f);
    EXPECT_FLOAT_EQ(r->y, 7.5f);
}

TEST(BindMixedOpTest, ScalarMulVec) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");

    const char* src = "v = Vec(2, 3); result = 2.5 * v";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 5.0f);
    EXPECT_FLOAT_EQ(r->y, 7.5f);
}

TEST(BindMixedOpTest, VecDivScalar) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");

    const char* src = "v = Vec(10, 20); result = v / 4";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 2.5f);
    EXPECT_FLOAT_EQ(r->y, 5.0f);
}

TEST(BindMixedOpTest, SameTypeStillWorks) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");

    const char* src = "a = Vec(1, 2); b = Vec(3, 4); result = a + b";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 4.0f);
    EXPECT_FLOAT_EQ(r->y, 6.0f);
}

TEST(BindMixedOpTest, UnsupportedScalarErrors) {
    // ScalarVec has no operator+(double) — only T+T. Mixed should error.
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");

    const char* src = "v = Vec(1, 2); result = v + 5";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);  // Vec has no operator+(double)
}

// A type with the full set of mixed-type arithmetic operators, used to
// exercise the AddOp T+double / double+T and DivOp double/T paths that
// ScalarVec does not cover.
namespace {

struct ArithVec {
    float v;
    explicit ArithVec(float val = 0) : v(val) {}
    ArithVec operator+(double s) const { return ArithVec(static_cast<float>(v + s)); }
    ArithVec operator/(double s) const { return ArithVec(static_cast<float>(v / s)); }
};

inline ArithVec operator+(double s, const ArithVec& a) {
    return ArithVec(static_cast<float>(s + a.v));
}
inline ArithVec operator/(double s, const ArithVec& a) {
    return ArithVec(static_cast<float>(s / a.v));
}

} // namespace

TEST(BindMixedOpTest, VecPlusScalar) {
    State lua(State::LibBase);
    Metatable<ArithVec>::registerMetatable(lua);
    lua.binding.constructor<ArithVec, float>("Vec");

    const char* src = "v = Vec(10); result = v + 5";
    lua.loadAndExecuteScript(src);
    ArithVec* r = readVar<ArithVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->v, 15.0f);
}

TEST(BindMixedOpTest, ScalarPlusVec) {
    State lua(State::LibBase);
    Metatable<ArithVec>::registerMetatable(lua);
    lua.binding.constructor<ArithVec, float>("Vec");

    const char* src = "v = Vec(10); result = 5 + v";
    lua.loadAndExecuteScript(src);
    ArithVec* r = readVar<ArithVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->v, 15.0f);
}

TEST(BindMixedOpTest, ScalarDivVec) {
    State lua(State::LibBase);
    Metatable<ArithVec>::registerMetatable(lua);
    lua.binding.constructor<ArithVec, float>("Vec");

    const char* src = "v = Vec(2); result = 10 / v";
    lua.loadAndExecuteScript(src);
    ArithVec* r = readVar<ArithVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->v, 5.0f);
}

TEST(BindMixedOpTest, UnaryMinusNotRegisteredForTypesWithoutIt) {
    // Vec has no operator-() (unary). Lua's __unm should be omitted,
    // and `-v` should error rather than silently succeed.
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");

    const char* src = "v = Vec(1, 2); result = -v";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

// ============================================================================
// Static Field / Static Function Tests
// ============================================================================

namespace {
ScalarVec makeUnitX() { return ScalarVec(1, 0); }
ScalarVec makeFromAngle(double radians) {
    return ScalarVec(static_cast<float>(std::cos(radians)),
                     static_cast<float>(std::sin(radians)));
}
int addThree(int a, int b, int c) { return a + b + c; }
}

TEST(BindStaticTest, StaticNumberField) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");
    Bind::staticField(lua, "Vec", "EPSILON", 0.001);

    const char* src = "result = Vec.EPSILON";
    lua.loadAndExecuteScript(src);
    EXPECT_DOUBLE_EQ(readVar<double>(lua,"result"), 0.001);
}

TEST(BindStaticTest, StaticStringField) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");
    Bind::staticField(lua, "Vec", "TYPENAME", "ScalarVec");

    const char* src = "result = Vec.TYPENAME";
    lua.loadAndExecuteScript(src);
    EXPECT_EQ(readVar<std::string>(lua,"result"), "ScalarVec");
}

TEST(BindStaticTest, StaticFunctionNoArgs) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");
    Bind::staticFunction<&makeUnitX>(lua, "Vec", "unitX");

    const char* src = "result = Vec.unitX()";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 1.0f);
    EXPECT_FLOAT_EQ(r->y, 0.0f);
}

TEST(BindStaticTest, StaticFunctionWithArgs) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");
    Bind::staticFunction<&makeFromAngle>(lua, "Vec", "fromAngle");

    const char* src = "result = Vec.fromAngle(0)";
    lua.loadAndExecuteScript(src);
    ScalarVec* r = readVar<ScalarVec*>(lua,"result");
    ASSERT_NE(r, nullptr);
    EXPECT_FLOAT_EQ(r->x, 1.0f);
    EXPECT_FLOAT_EQ(r->y, 0.0f);
}

TEST(BindStaticTest, StaticFunctionPrimitiveReturn) {
    State lua(State::LibBase);
    Metatable<ScalarVec>::registerMetatable(lua);
    lua.binding.constructor<ScalarVec, float, float>("Vec");
    Bind::staticFunction<&addThree>(lua, "Vec", "sum");

    const char* src = "result = Vec.sum(1, 2, 3)";
    lua.loadAndExecuteScript(src);
    EXPECT_EQ(readVar<int>(lua,"result"), 6);
}

TEST(BindComparisonTest, GreaterDerivesFromLessThan) {
    State lua(State::LibBase);
    Metatable<Comparable>::registerMetatable(lua);
    lua.binding.constructor<Comparable, int>("Cmp");

    // Lua maps a > b to b < a, so __lt is sufficient for >
    const char* src = "a = Cmp(7); b = Cmp(3); result = a > b";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"result"));
}

TEST(BindComparisonTest, NotRegisteredForTypesWithoutComparison) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");

    // Vec has no operator< / operator<= -- Lua should error on comparison
    const char* src = "a = Vec(1, 2); b = Vec(3, 4); result = a < b";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

TEST(BindComparisonTest, EqualNotRegisteredForTypesWithoutOp) {
    // Vec has no operator==. Without __eq, Lua falls back to raw identity
    // comparison: two distinct userdata objects compare unequal even when
    // their contents match.
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");

    const char* src =
        "a = Vec(1, 2); b = Vec(1, 2);"
        " sameRef = (a == a); diffRef = (a == b)";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"sameRef"));   // identity → equal
    EXPECT_FALSE(readVar<bool>(lua,"diffRef"));  // distinct objects → unequal
}

// ============================================================================
// Property Binding Tests
// ============================================================================

TEST(BindPropertyTest, ReadPrimitiveField) {
    State lua(State::LibBase);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::x>("x");
    lua.binding.property<Particle, &Particle::y>("y");
    lua.binding.property<Particle, &Particle::health>("health");

    const char* src = R"(
        p = Particle(3, 4, 100)
        rx = p.x; ry = p.y; rh = p.health
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"rx")), 3.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"ry")), 4.0f);
    EXPECT_EQ(readVar<int>(lua,"rh"), 100);
}

TEST(BindPropertyTest, WritePrimitiveField) {
    State lua(State::LibBase);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::x>("x");
    lua.binding.property<Particle, &Particle::health>("health");

    const char* src = R"(
        p = Particle(1, 1, 50)
        p.x = 99.5
        p.health = 25
    )";
    lua.loadAndExecuteScript(src);

    Particle* p = readVar<Particle*>(lua,"p");
    ASSERT_NE(p, nullptr);
    EXPECT_FLOAT_EQ(p->x, 99.5f);
    EXPECT_EQ(p->health, 25);
}

TEST(BindPropertyTest, ReadStringField) {
    State lua(State::LibBase);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::name>("name");

    const char* src = "p = Particle(0, 0, 1); n = p.name";
    lua.loadAndExecuteScript(src);
    EXPECT_EQ(readVar<std::string>(lua,"n"), "particle");
}

TEST(BindPropertyTest, ReadUserdataField) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::velocity>("velocity");

    const char* src = "p = Particle(0, 0, 1); v = p.velocity";
    lua.loadAndExecuteScript(src);

    Vec* v = readVar<Vec*>(lua,"v");
    ASSERT_NE(v, nullptr);
    EXPECT_FLOAT_EQ(v->x, 0.0f);
    EXPECT_FLOAT_EQ(v->y, 0.0f);
}

TEST(BindPropertyTest, WriteUserdataField) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::velocity>("velocity");

    const char* src = "p = Particle(0, 0, 1); p.velocity = Vec(7, 8)";
    lua.loadAndExecuteScript(src);

    Particle* p = readVar<Particle*>(lua,"p");
    ASSERT_NE(p, nullptr);
    EXPECT_FLOAT_EQ(p->velocity.x, 7.0f);
    EXPECT_FLOAT_EQ(p->velocity.y, 8.0f);
}

TEST(BindPropertyTest, UnknownPropertyRead_ReturnsNil) {
    State lua(State::LibBase);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::x>("x");

    const char* src = "p = Particle(1, 2, 3); result = (p.nonExistent == nil)";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"result"));
}

TEST(BindPropertyTest, UnknownPropertyWrite_Errors) {
    State lua(State::LibBase);
    Metatable<Particle>::registerMetatable(lua);
    lua.binding.constructor<Particle, float, float, int>("Particle");
    lua.binding.property<Particle, &Particle::x>("x");

    const char* src = "p = Particle(1, 2, 3); p.nonExistent = 5";
    lua.diagnostics.setLogger(nullptr); // we expect this to throw — don't spam stderr
    lua.diagnostics.installErrorHandler<ThrowHandler>();
    EXPECT_THROW(lua.loadAndExecuteScript(src), LuaException);
}

TEST(BindPropertyTest, PropertyAndMethodCoexist) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    lua.binding.constructor<Vec, float, float>("Vec");
    lua.binding.property<Vec, &Vec::x>("x");
    lua.binding.property<Vec, &Vec::y>("y");
    lua.binding.method<Vec, &Vec::length>("length");

    const char* src = R"(
        v = Vec(3, 4)
        readX = v.x
        readY = v.y
        len = v:length()
        v.x = 6
        afterX = v.x
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"readX")), 3.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"readY")), 4.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"len")), 5.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"afterX")), 6.0f);
}

// ============================================================================
// Prerequisite-violation tests: misuse must throw, not silently no-op.
// ============================================================================

TEST(BindPrerequisiteTest, MethodWithoutMetatable_Throws) {
    State lua(State::LibBase);
    // Intentionally skip Metatable<Point>::registerMetatable.
    EXPECT_THROW(
        (lua.binding.method<Point, &Point::operator+>("plus")),
        std::runtime_error);
}

TEST(BindPrerequisiteTest, PropertyWithoutMetatable_Throws) {
    State lua(State::LibBase);
    // Intentionally skip Metatable<Point>::registerMetatable.
    EXPECT_THROW(
        (lua.binding.property<Point, &Point::x>("x")),
        std::runtime_error);
}

TEST(BindPrerequisiteTest, StaticFieldWithoutConstructor_Throws) {
    State lua(State::LibBase);
    // No bindConstructor → "Point" is not a global table.
    EXPECT_THROW(
        lua.binding.staticField("Point", "EPSILON", 0.001f),
        std::runtime_error);
}

static int prereqAnswerFn() { return 42; }

TEST(BindPrerequisiteTest, StaticFunctionWithoutConstructor_Throws) {
    State lua(State::LibBase);
    EXPECT_THROW(
        lua.binding.staticFunction<&prereqAnswerFn>("Point", "answer"),
        std::runtime_error);
}

// ============================================================================
// Return-Type Handling: T*, T&, null pointers
// ============================================================================
// Methods/functions that return T* or T& must yield a Lua userdata with the
// proper metatable (not a raw lightuserdata), and must not destructively move
// from aliased C++ objects. Methods alias (reference anchored to self), free
// functions copy — see ReferenceSemanticsTest.cpp for the reference details.

namespace {

struct MovableTracker {
    int value;
    bool wasMovedFrom;
    explicit MovableTracker(int v) : value(v), wasMovedFrom(false) {}
    MovableTracker(const MovableTracker& o)
        : value(o.value), wasMovedFrom(false) {}
    MovableTracker(MovableTracker&& o) noexcept
        : value(o.value), wasMovedFrom(false) {
        o.wasMovedFrom = true;
        o.value = -999;
    }
    MovableTracker& operator=(const MovableTracker&) = default;
    int getValue() const { return value; }
};

struct ReturnSource {
    Vec stored;
    MovableTracker tracker;
    ReturnSource() : stored(1.5f, 2.5f), tracker(42) {}

    Vec* getVecPtr() { return &stored; }
    Vec* getNullVec() { return nullptr; }
    Vec& getVecRef() { return stored; }
    const Vec& getVecConstRef() const { return stored; }

    MovableTracker& getTrackerRef() { return tracker; }
    bool trackerWasMoved() const { return tracker.wasMovedFrom; }
    int trackerValue() const { return tracker.value; }

    float storedX() const { return stored.x; }
};

} // namespace

TEST(BindReturnTest, PointerReturn_WrapsAsUserdataWithMetatable) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    lua.binding.method<ReturnSource, &ReturnSource::getVecPtr>("getVecPtr");
    lua.binding.method<Vec, &Vec::length>("length");

    // If getVecPtr returned raw lightuserdata, v:length() would fail because
    // lightuserdata has no metatable. Wrapping as userdata makes it work.
    const char* src = "s = Source(); v = s:getVecPtr(); len = v:length()";
    lua.loadAndExecuteScript(src);
    double len = readVar<double>(lua,"len");
    EXPECT_NEAR(len, std::sqrt(1.5 * 1.5 + 2.5 * 2.5), 1e-5);
}

TEST(BindReturnTest, NullPointerReturn_BecomesNil) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    lua.binding.method<ReturnSource, &ReturnSource::getNullVec>("getNullVec");

    const char* src = "s = Source(); v = s:getNullVec(); isNil = (v == nil)";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"isNil"));
}

TEST(BindReturnTest, PointerReturn_IsReference_MutationPropagates) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    lua.binding.method<ReturnSource, &ReturnSource::getVecPtr>("getVecPtr");
    lua.binding.method<ReturnSource, &ReturnSource::storedX>("storedX");
    lua.binding.property<Vec, &Vec::x>("x");

    // Reference semantics: a method returning T* hands out a reference
    // anchored to `self`, so mutating it reaches the C++ object.
    const char* src = R"(
        s = Source()
        v = s:getVecPtr()
        v.x = 99
        refX = v.x
        origX = s:storedX()
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"refX")), 99.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(readVar<double>(lua,"origX")), 99.0f);
}

TEST(BindReturnTest, ReferenceReturn_DoesNotMoveFromAliased) {
    State lua(State::LibBase);
    Metatable<MovableTracker>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    lua.binding.method<ReturnSource, &ReturnSource::getTrackerRef>("getTrackerRef");
    lua.binding.method<ReturnSource, &ReturnSource::trackerWasMoved>("wasMoved");
    lua.binding.method<ReturnSource, &ReturnSource::trackerValue>("trackerValue");

    // Previously the dispatcher did std::move(result) where result was a
    // reference, leaving the source's tracker in moved-from state. References
    // are now aliased (neither copied nor moved).
    const char* src = R"(
        s = Source()
        t = s:getTrackerRef()
        movedAfter = s:wasMoved()
        valueAfter = s:trackerValue()
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_FALSE(readVar<bool>(lua,"movedAfter"));
    EXPECT_EQ(readVar<int>(lua,"valueAfter"), 42);
}

TEST(BindReturnTest, ConstReferenceReturn_RepeatedCallsStayValid) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    lua.binding.method<ReturnSource, &ReturnSource::getVecConstRef>("getVecConstRef");
    lua.binding.method<Vec, &Vec::length>("length");

    // Two successive const-ref returns should both yield valid Vecs with the
    // same content — proving the source's Vec wasn't destroyed by the first
    // call (which the old std::move-from-reference code would have done).
    const char* src = R"(
        s = Source()
        v1 = s:getVecConstRef()
        v2 = s:getVecConstRef()
        len1 = v1:length()
        len2 = v2:length()
    )";
    lua.loadAndExecuteScript(src);
    EXPECT_DOUBLE_EQ(readVar<double>(lua,"len1"),
                     readVar<double>(lua,"len2"));
    EXPECT_NEAR(readVar<double>(lua,"len1"),
                std::sqrt(1.5 * 1.5 + 2.5 * 2.5), 1e-5);
}

namespace {
static Vec* freeFuncReturnsVecPtr() {
    static Vec s(7.0f, 24.0f);
    return &s;
}
static Vec* freeFuncReturnsNullVec() { return nullptr; }
}

TEST(BindReturnTest, FreeFunction_PointerReturn_WrapsAsUserdata) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    Bind::staticFunction<&freeFuncReturnsVecPtr>(lua, "Source", "globalVec");
    lua.binding.method<Vec, &Vec::length>("length");

    const char* src = "v = Source.globalVec(); len = v:length()";
    lua.loadAndExecuteScript(src);
    EXPECT_NEAR(readVar<double>(lua,"len"), 25.0, 1e-5);
}

TEST(BindReturnTest, FreeFunction_NullPointerReturn_BecomesNil) {
    State lua(State::LibBase);
    Metatable<Vec>::registerMetatable(lua);
    Metatable<ReturnSource>::registerMetatable(lua);
    lua.binding.constructor<ReturnSource>("Source");
    Bind::staticFunction<&freeFuncReturnsNullVec>(lua, "Source", "noVec");

    const char* src = "v = Source.noVec(); isNil = (v == nil)";
    lua.loadAndExecuteScript(src);
    EXPECT_TRUE(readVar<bool>(lua,"isNil"));
}

} // namespace Lua
