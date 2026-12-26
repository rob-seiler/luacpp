# Binding C++ classes to Lua

A C++ class becomes a Lua class in two steps: a `Lua::Describe<T>` says what scripts see of it, and `lua.binding.add<T>()` registers it in a `State`. The operators of `T` need no line in the description: `+`, `-`, `*`, `/`, unary `-`, the bitwise operators `&`, `|`, `^` (Lua `~`), `~`, `<<`, `>>`, `==`, `<`, `<=` and a `toString()` method are detected at compile time, and Lua's garbage collector calls the destructor.

## Minimal binding

Class binding lives in its own header — include `<luaembed/Bind.hpp>` (it pulls in `<luaembed/State.hpp>` for you) in any translation unit that calls `lua.binding.*`:

```c++
#include <luaembed/Bind.hpp>

struct Vector {
    Vector(float ax = 0, float ay = 0) : x(ax), y(ay) {}
    Vector operator+(const Vector& rhs) const { return Vector(x + rhs.x, y + rhs.y); }
    Vector operator-() const { return Vector(-x, -y); }
    bool operator==(const Vector& rhs) const { return x == rhs.x && y == rhs.y; }
    float x;
    float y;
};

template <>
struct Lua::Describe<Vector> {
    static constexpr const char* name = "Vector"; // in Lua

    static void members(Lua::Metatable<Vector>& mt) {
        mt.constructor<float, float>();
        mt.property<&Vector::x>("x");
        mt.property<&Vector::y>("y");
    }
};

int main() {
    Lua::State lua(Lua::State::LibBase);
    lua.binding.add<Vector>();

    lua.loadAndExecuteScript("v = Vector(1, 2) + Vector(3, 4)");
    auto v = lua.variables.read<Vector*>("v"); // std::optional<Vector*>
    if (v) {
        // (*v)->x == 4, (*v)->y == 6
    }
    return 0;
}
```

`constructor` creates a callable Lua table so `Vector(1, 2)` in Lua constructs the object directly into Lua-owned userdata — no extra copy, no factory function required.

A C++ exception thrown by a bound constructor, method, property or operator becomes a Lua error (catchable with `pcall`): `C++ exception: <what()>` for a `std::exception`, `C++ exception: unknown` for anything else.

## Describing a class

`Describe<T>` is written once per class, next to the class (see [Where the description goes](#where-the-description-goes)). It has

- `name`: the name scripts use,
- `members`: a function that adds constructors, methods and properties to the class's metatable, `Lua::Metatable<T>`,
- `Bases`, optional: `using Bases = Lua::Bases<Entity>;`, see [Inheritance](#inheritance).

Enums are described as well, see [Enums](#enums).

```c++
struct Mode { bool fast = false; };
struct Motor { Mode mode; };

template <>
struct Lua::Describe<Mode> {
    static constexpr const char* name = "Mode";
    static void members(Lua::Metatable<Mode>& mt) { mt.property<&Mode::fast>("fast"); }
};

template <>
struct Lua::Describe<Motor> {
    static constexpr const char* name = "Motor";
    static void members(Lua::Metatable<Motor>& mt) { mt.property<&Motor::mode>("mode"); }
};

lua.binding.add<Motor, Mode>();
```

- Only the file that calls `add` needs the description; without it, `add` does not compile. All other files can pass the class to and from Lua: they find its metatable through the VM.
- `add` registers the class and its bases, not the types its members use: `Mode` above is listed. The order does not matter. If a script reaches a type that was forgotten, the error names it: `class 'Mode' is not registered; call lua.binding.add<Mode>() first`.
- A class already added to this `State` is skipped. If `members` throws, the class counts as not added.
- Inside `struct Lua::Describe<...>` names are looked up in the namespace `Lua` first. A class of yours called `Table` or `State` is spelled `::Table` there.

**Without a description**, `lua.binding.type<T>("Name")` registers the class and returns the same `Lua::Metatable<T>`. The shorter examples below use it:

<!-- snippet-prelude
struct Lamp { bool on = false; void toggle() { on = !on; } };
-->
```c++
auto mt = lua.binding.type<Lamp>("Lamp");
mt.constructor();
mt.method<&Lamp::toggle>("toggle");
```

`Lua::Metatable<T>` is a short-lived handle and must not outlive the `State`. The metatable in Lua exists once per class and `State`; every object of the class uses it. Scripts do not get it: `getmetatable(obj)` returns `false`, so no script can change a class's methods for the scripts after it (`debug.getmetatable` still reaches it).

### Where the description goes

Declare it in the header of the class and define `members` in the .cpp file.
The header includes only the light `<luaembed/Describe.hpp>`:

```c++
// Motor.hpp
#include <luaembed/Describe.hpp>

class Motor {
public:
    void start();
};

template <>
struct Lua::Describe<Motor> {
    static constexpr const char* name = "Motor";
    static void members(Lua::Metatable<Motor>& mt);
};
```

<!-- snippet-prelude
class Motor {
public:
    void start();
};
template <>
struct Lua::Describe<Motor> {
    static constexpr const char* name = "Motor";
    static void members(Lua::Metatable<Motor>& mt);
};
-->
```c++
// Motor.cpp
#include <luaembed/Bind.hpp>

void Lua::Describe<Motor>::members(Lua::Metatable<Motor>& mt) {
    mt.constructor();
    mt.method<&Motor::start>("start");
}
```

The binding is then compiled once. Every other file that includes `Motor.hpp`
compiles as fast as without Lua (measured with GCC: 150 ms, against 660 ms with
`members` in the header). [`examples/classes/`](../examples/classes/) is laid
out this way. With everything in the header, as in the short examples of this
page, each file that includes it also compiles the binding: fine for a small
program. An enum's description is data only and stays in the header.

## Member functions and data members

You can also expose member functions and data members:

```c++
struct Vec {
    float x, y;
    Vec(float ax, float ay) : x(ax), y(ay) {}
    float length() const { return std::sqrt(x * x + y * y); }
    Vec scaled(float s) const { return Vec(x * s, y * s); }
};

auto mt = lua.binding.type<Vec>("Vec");
mt.constructor<float, float>();
mt.method<&Vec::length>("length");
mt.method<&Vec::scaled>("scaled");
mt.property<&Vec::x>("x");
mt.property<&Vec::y>("y");
```

In Lua you can then do:
```lua
v = Vec(3, 4)
print(v:length())       -- method call via colon syntax
v2 = v:scaled(2)
v.x = 10                -- property write
print(v.x)              -- property read
```

### Read-only and computed properties

A `const` data member is bound read-only automatically. `readOnlyProperty`
exposes a writable member read-only to scripts. A property can also be
computed from a getter (no parameters) and an optional setter (one
parameter); without a setter it is read-only:

```c++
struct Account {
    const int id;
    int balance;
    int audits = 0;
    int getBalance() const { return balance; }
    void setBalance(int b) { balance = b; ++audits; }
    int doubled() const { return balance * 2; }
};

auto mt = lua.binding.type<Account>("Account");
mt.property<&Account::id>("id");                  // read-only (const)
mt.readOnlyProperty<&Account::audits>("audits");  // read-only
mt.property<&Account::getBalance, &Account::setBalance>("balance");
mt.property<&Account::doubled>("doubled");        // computed, read-only
```

Writing a read-only property raises `property 'id' is read-only`; writing an
unknown key raises `attempt to set unknown property`. A value of the wrong
type raises `bad value for property 'balance' (number expected, got string)`,
each with the script's line. A getter returning a
class reference aliases like a class-typed field (see
[Ownership and references](#ownership-and-references)).

A writable `const char*` or `std::string_view` member does not compile: a
value assigned from Lua would point into a Lua string, which the garbage
collector frees. Use `std::string`, `readOnlyProperty`, or a setter that
copies. A writable `T*` or `std::reference_wrapper<T>` member of a bound class
does compile, and a script can assign any object of that class to it: the
member then points into that object's userdata, which Lua frees once no
script value refers to it. Bind such a member read-only unless the host keeps
every object a script could assign alive.

### Bitwise operators

`&`, `|`, `^`, `~` (unary), `<<` and `>>` are registered as `__band`, `__bor`,
`__bxor`, `__bnot`, `__shl` and `__shr` when `T` provides them. A Lua number
operand is passed as `int64_t`; a float with an exact integer value converts,
any other float raises `number has no integer representation`. As with the
arithmetic operators, `T op int64_t` and `int64_t op T` are dispatched only if
that C++ expression exists. An operator taking a narrower integral type (`int`,
`uint32_t`) gets a range-checked value: `f << 0x100000001` raises instead of
shifting by 1, and a negative number for an unsigned parameter raises too.

### Optional values, multiple returns and strings

Parameters, return values and properties understand a few standard types
besides numbers, booleans and bound classes:

| C++ type | Lua side |
|---|---|
| `std::string`, `const std::string&`, `std::string_view`, `const char*` | string |
| `std::optional<T>` | `T` or `nil`; as a parameter, a missing argument is `nullopt` too |
| `std::tuple<...>` / `std::pair<A, B>` as a return type | multiple return values |

```c++
struct Inventory {
    std::optional<int> slot;                       // property: number or nil
    int count(const std::string& item, std::optional<int> minQty) const;
    std::tuple<bool, std::string> take(int index);  // two return values
};
```

```lua
inv.slot = nil
local n = inv:count("arrow")            -- minQty = nullopt
local ok, item = inv:take(3)
```

An optional parameter that is present but has the wrong type still raises a
Lua error. Tuple elements follow the same rules as single return values: a
`Vec&` element of a method result is a reference to that `Vec`, a `Vec`
element a copy. The contents of a `std::optional` are always a copy, even for
a property: `obj.target = nil` destroys the contained value, so a reference
to it could dangle. Tuples cannot nest or sit inside an optional, and a
property or static field cannot be a tuple, since each holds exactly one Lua
value.

## Static fields and free functions

`staticField` and `staticFunction` put values and functions into the class's global table, next to the constructor, so `Vec.EPSILON` or `Vec.fromAngle(pi)` work as well. The table is created by the first member that needs it; a class with neither a constructor nor statics has none.

<!-- snippet-prelude
struct Vec { float x, y; Vec(float ax, float ay) : x(ax), y(ay) {} };
-->
```c++
constexpr float kEpsilon = 1e-6f;
Vec fromAngle(float radians) {
    return Vec(std::cos(radians), std::sin(radians));
}

auto mt = lua.binding.type<Vec>("Vec");
mt.staticField("EPSILON", kEpsilon);
mt.staticFunction<&fromAngle>("fromAngle");
```

```lua
print(Vec.EPSILON)          -- 1e-06
local v = Vec.fromAngle(0)  -- Vec(1, 0)
```

A function that belongs to no class goes into any global table with
`lua.binding.function`, which creates the table if needed:

<!-- snippet-prelude
double clamp(double value, double low, double high);
-->
```c++
lua.binding.function<&clamp>("Util", "clamp");   // Lua: Util.clamp(x, 0, 1)
```

## Overloads

Several C++ signatures can share one Lua name: list them all in one registration. A call picks the one whose parameters fit the Lua arguments best.

<!-- snippet-prelude
#include <string>
struct Shape { virtual ~Shape() = default; };
struct Circle : Shape {};
struct Vec2 {
    double x = 0, y = 0;
    Vec2() = default;
    Vec2(double ax, double ay) : x(ax), y(ay) {}
    Vec2 scale(double f) const { return {x * f, y * f}; }
    Vec2 scale(double fx, double fy) const { return {x * fx, y * fy}; }
    void move(int steps) { x += steps; }
    void move(const std::string& direction) { y += direction == "up" ? 1 : -1; }
};
int parse(const char* text);
int parse(const char* text, int base);
-->
```c++
auto mt = lua.binding.type<Vec2>("Vec2");

// Constructors: each signature as Lua::Args<...>
mt.constructor<Lua::Args<>, Lua::Args<double, double>>();

// Methods: Lua::resolve picks one function of a C++ overload set
mt.method<Lua::resolve<Vec2(double) const>(&Vec2::scale),
          Lua::resolve<Vec2(double, double) const>(&Vec2::scale)>("scale");
mt.method<Lua::resolve<void(int)>(&Vec2::move),
          Lua::resolve<void(const std::string&)>(&Vec2::move)>("move");

// Static functions
mt.staticFunction<Lua::resolve<int(const char*)>(&parse),
                  Lua::resolve<int(const char*, int)>(&parse)>("parse");
```

```lua
local v = Vec2(1, 2):scale(3)        -- scale(double)
local w = Vec2():scale(2, 0.5)       -- scale(double, double)
v:move(2)                            -- move(int)
v:move("up")                         -- move(const std::string&)
```

Functions with different names need no `Lua::resolve`: `mt.method<&Vec2::scaleBy, &Vec2::scaleXY>("scale")`. A single function keeps its direct call, without any resolution cost.

**How the best match is found.** Every candidate is checked against the arguments with the rules its parameters are read with (the strict conversions above). Each argument then fits a parameter

| rank | the argument is |
|---|---|
| exact | an integer for an integral (or enum) parameter, a float for `float` / `double`, a string, a boolean, a function, an object of exactly the parameter's class |
| conversion | an integer-valued float for an integral parameter (`2.0` for `int`), an integer for `float` / `double`, an object of a class derived from the parameter's (see [Inheritance](#inheritance)) |
| loose | nil for a `std::optional` or `Lua::Options` parameter; any value for a `Lua::LuaRef` parameter |
| missing | not given, for a trailing `std::optional` parameter |

A candidate wins if it fits every argument at least as well as each other candidate, and one argument better (C++'s rule). With `f(int)` and `f(double)`, `f(1)` calls `f(int)` and `f(1.5)` calls `f(double)`; with `g(const Shape&)` and `g(const Circle&)`, a `Circle` calls the second. Among base classes the nearer one wins: for `Ring : Circle`, a `Ring` also calls `g(const Circle&)`. A candidate that needs no argument where none is given beats one with a missing optional parameter: `h(1)` calls `h(int)` rather than `h(int, std::optional<int>)`. A candidate with fewer parameters than arguments is not viable (a single registration still ignores extra arguments).

**Errors.** No viable candidate, or no single best one, raises a Lua error at the call:

```text
motion:3: bad call to 'move' (boolean): no matching overload; candidates: move(integer), move(string)
motion:4: bad call to 'cross' (integer, integer): ambiguous between cross(integer, number), cross(number, integer)
```

Integers and floats are told apart in these lists; objects appear by their metatable name, optional parameters with a `?`. An ambiguity is a design question, not a runtime accident: fix it by changing a signature, or by calling with an argument that decides (`cross(1, 2.0)`). Two candidates with the same parameter types do not compile.

Checking the candidates creates no values (no string copies, no references) and runs no metamethods; the chosen overload then reads its arguments as usual.

## Enums

Enums travel as Lua integers — as parameters, results, properties, `std::optional`
contents, variables and table reads — with no binding required. A Lua value
converts only if it is a number with an integer value (`2` or `2.0`, not `"2"` or
`2.5`) that fits the enum's underlying type (`257` into a `std::uint8_t`-based enum
raises instead of truncating).

Describing the enum additionally creates a global table with the names and makes
`E` accept only the listed values:

```c++
enum class Color { Red = 1, Green = 2, Blue = 4 };
void paint(Color c);

template <>
struct Lua::Describe<Color> {
    static constexpr const char* name = "Color";
    static constexpr std::pair<const char*, Color> values[] = {
        {"Red", Color::Red}, {"Green", Color::Green}, {"Blue", Color::Blue}};
};

lua.binding.add<Color>();
lua.binding.function<&paint>("Color", "paint");
```

```lua
Color.paint(Color.Green)
Color.paint(3)      -- error: bad argument #1 to 'paint' (invalid Color value 3)
print(Color.Rde)    -- error: Color has no value 'Rde'
print(Color(4))     -- "Blue": value -> name, nil for unknown values
for name, value in pairs(Color) do print(name, value) end
```

With aliases (two names for one value) `Color(v)` returns the name bound first.

For bit flags, whose combinations are not in the list, add
`static constexpr Lua::EnumCheck check = Lua::EnumCheck::None;`: the names are
created, any integer is accepted. `binding.enumeration` does the same without a
description:

<!-- snippet-prelude
enum class Perm : unsigned { Read = 1, Write = 2 };
-->
```c++
lua.binding.enumeration<Perm>("Perm", {{"Read", Perm::Read}, {"Write", Perm::Write}},
                              Lua::EnumCheck::None);
// Lua: open(path, Perm.Read | Perm.Write)
```

Without a binding, any integer converts (as `static_cast` would), and error
messages use the C++ type name.

## Inheritance

List each direct base in `Bases`; `add` registers them first:

```c++
struct Shape  { virtual ~Shape() = default; virtual float area() const = 0; std::string name; };
struct Circle : Shape { float radius; explicit Circle(float r) : radius(r) {} float area() const override; };

template <>
struct Lua::Describe<Shape> {
    static constexpr const char* name = "Shape";
    static void members(Lua::Metatable<Shape>& mt) {
        mt.method<&Shape::area>("area");
        mt.property<&Shape::name>("name");
    }
};

template <>
struct Lua::Describe<Circle> {
    static constexpr const char* name = "Circle";
    using Bases = Lua::Bases<Shape>;
    static void members(Lua::Metatable<Circle>& mt) { mt.constructor<float>(); }
};

lua.binding.add<Circle>(); // Shape as well
```

```lua
c = Circle(2)
c.name = "disc"      -- property bound on Shape
print(c:area())      -- method bound on Shape, virtual call → Circle::area
```

What a declared base gives you:

- Methods and properties bound on the base are reachable on derived objects,
  including members bound or re-bound later (lookups
  follow the live base tables; nothing is copied). The derived class's
  own members — methods and properties alike — take precedence over
  inherited ones of the same name. Lookup order: own methods, own
  properties, inherited methods, inherited properties; with several bases,
  in declaration order.
- A derived object is accepted wherever the base is expected: `const Base&`,
  `Base&`, `Base*`, `Base` by value, and `variables.read<Base*>`.
- Chains are transitive (declare `B : A` and `C : B`, and `C` gets `A`'s
  members). Multiple inheritance works, including the pointer adjustment for
  a base that does not sit at offset 0.

A member of the base is bound on the base: `mt.property<&Circle::name>` does
not compile. Without descriptions, `mt.base<Shape>()` declares a base that is
already registered.

There is no downcast: a `Shape` passed where a `Circle` is expected is
rejected. A non-virtual diamond (`D : B1, B2` with both deriving from `A`)
holds two `A` subobjects; converting a `D` to `A` is rejected as ambiguous,
as in C++. With `virtual` inheritance there is only one `A` and it works.
Metamethods (operators, `__tostring`) are not inherited — they come
from the operators of the derived class itself. A plain `Base*` parameter
rejects `nil`; use `std::optional<Base*>` for a nullable pointer.

## Collections: indexers, `pairs` and `#`

Host data that is looked up on access — modules by id or address, variables
by name — stays a bound C++ class. Indexers resolve the keys that are
neither methods nor properties; `keys` and `length` add `pairs` and `#`:

<!-- snippet-prelude
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
struct Module { std::string id; };
struct Modules {
    std::optional<Module> byId(const std::string& id);
    std::optional<Module> byAddress(std::int64_t address);
    std::vector<std::string> ids() const;
    std::size_t count() const;
};
Modules& stationModules();
-->
```c++
lua.binding.type<Module>("Module");
auto mt = lua.binding.type<Modules>("Modules");
mt.indexer<&Modules::byId>();       // modules["press-1"]
mt.indexer<&Modules::byAddress>();  // modules[0x12]
mt.keys<&Modules::ids>();           // pairs(modules)
mt.length<&Modules::count>();       // #modules
lua.variables.write("modules", std::ref(stationModules()));
```

```lua
local m = modules["press-1"]                 -- byId("press-1"); nil if not found
for id, module in pairs(modules) do end      -- ids(), each value looked up on access
print(#modules)
```

- The parameter type of an indexer says which keys it serves: a string type
  for string keys, an integer type for numbers with an integer value
  (`3.0` too), `Lua::Generic` for everything else. One indexer per kind; the
  specific one wins, the `Generic` one catches the rest. A key no indexer
  takes reads as `nil`.
- Methods and properties come first: a method `count` hides the key
  `"count"`. Indexers are inherited like methods; `keys` and `length` belong
  to the class they are bound on.
- `mt.newIndexer<&T::assign>()` handles `obj[key] = value` the same way
  (`assign(key, value)`); a key no assigner takes raises "attempt to set
  unknown property".
- `pairs` takes the key list when the loop starts and looks up each value
  when it gets there; a key whose value is `nil` by then is skipped.
- A getter with logic of its own (`h.running` asking the command) is a
  computed property, see [above](#read-only-and-computed-properties).

### Objects that become invalid

A proxy can outlive what it stands for (`station.loadedProgram` after
another program was loaded). Specialize `Lua::Validity<T>`: its `check` runs
before every method, property, indexer, `#` and `pairs` access, and a
`Lua::ScriptError` it throws reaches the script with the script's position:

<!-- snippet-prelude
#include <string>
struct ProgramProxy {
    bool isLoaded() const;
    std::string name() const;
};
-->
```c++
#include <luaembed/Validity.hpp>

template <> struct Lua::Validity<ProgramProxy> {
    static void check(const ProgramProxy& p) {
        if (!p.isLoaded()) throw Lua::ScriptError("program '" + p.name() + "' is no longer loaded");
    }
};
// Lua: loadedProgram:start()  -->  script.lua:12: program 'main' is no longer loaded
```

Classes without a specialization pay nothing. The check belongs to the class
whose member is called (a method bound on a base checks `Validity<Base>`);
operators and the finalizer do not check. Without a message of its own, a
`std::weak_ptr` binding (see [Smart pointers](#smart-pointers)) already
refuses access once the object is gone.

## Metatable names

Every bound class is registered in Lua's registry under a metatable name.
The default is `"luaembed."` plus the qualified C++ type name, computed at
compile time (v0.3.0 to v0.4.x: `"luacpp."`, the project's former name):

```
luaembed.Vec
luaembed.myns::Grid
```

For named, non-template types this string is **identical across MSVC, GCC
and Clang** — the reason this matters is the host/plugin scenario: a host
application and a plugin built with different compilers can share one
`lua_State` and still recognize each other's bound types. (Previously the
default was `typeid(T).name()`, which is compiler-specific; a host and
plugin built against versions on different sides of v0.3.0 or v0.5.0 will
not match either — upgrade both sides together.) Toolchains without a
constexpr `__PRETTY_FUNCTION__` (GCC 8, or `LUAEMBED_HAS_STABLE_TYPENAME=0`)
fall back to `typeid(T).name()`; their names match only builds with the same
compiler, see [Incomplete toolchains](toolchains.md).

The name is visible wherever Lua uses the metatable's `__name` field: the
default `tostring()` output (`luaembed.Vec: 0x0000019f...`) and type-check
error messages (`bad argument #1 (luaembed.Vec expected, got number)`). The
`luaembed.` prefix keeps the registry key from colliding with metatables you
create yourself via `createMetaTable("Vec", ...)`.

Not guaranteed to match across compilers (deterministic per compiler only):
template instantiations (spelling of arguments differs) and types in
anonymous namespaces. Two different anonymous-namespace types with the same
name (e.g. `Item` in two .cpp files) would share one metatable, so the second
registration in the same `lua_State` throws `std::logic_error`. For those — or
to pick a custom name — specialize `Lua::TypeName<T>`:

<!-- snippet-prelude
namespace myns { struct Grid {}; }
-->
```c++
template <>
struct Lua::TypeName<myns::Grid> {
    static constexpr const char* value = "luaembed.Grid";
};
```

Unlike a description, this one belongs next to the class: every .cpp file that
passes the class to or from Lua must see it.

**GCC 8: bound classes in anonymous namespaces.** GCC 8 gives the wrappers
LuaEmbed instantiates for members of an anonymous-namespace class (getters,
setters, methods: `propertyGetter<&Item::count>`) weak external linkage
instead of internal linkage. If two .cpp files each bind their own `Item`
with a member of the same name, the linker silently keeps one wrapper for
both: one of them then reads the other class's layout — wrong values or a
crash, no warning. GCC 9 and later, Clang and MSVC are not affected. With
GCC 8, give bound classes in anonymous namespaces names unique across the
program, or put them in a named namespace.

## Ownership and references

A bound object lives in Lua either as an **owned** value or as a **reference**:

| Where the value comes from | What Lua gets |
|---|---|
| `constructor`, a method/function returning `T` by value | owned copy; Lua's GC runs `~T` |
| a class-typed property (`obj.pos`) | reference to the member, anchored to `obj` |
| a bound method returning `T&`, `const T&` or `T*` | reference to the result, anchored to `self` |
| a free/static function returning `T&` / `T*` | owned copy (there is no owner to anchor to) |
| `std::shared_ptr<T>` / `std::unique_ptr<T>`, `sharedConstructor` | shared-owned reference, see [Smart pointers](#smart-pointers) |
| `std::reference_wrapper<T>` (`std::ref(obj)`) | non-owning reference, see [Non-owning references](#non-owning-references) |

A reference writes through to the C++ object, so nested access behaves the
way it reads:

<!-- snippet-prelude
struct Vec { float x, y; Vec(float ax, float ay) : x(ax), y(ay) {} };
-->
```c++
struct Body { Vec pos{0, 0}; Vec& position() { return pos; } };
auto mt = lua.binding.type<Body>("Body");
mt.constructor();
mt.property<&Body::pos>("pos");
mt.method<&Body::position>("position");
```

```lua
b = Body()
b.pos.x = 5            -- changes b.pos
b:position().y = 2     -- changes b.pos as well
p = Body().pos         -- the Body stays alive as long as p does
```

A reference keeps its anchor (the object it was read from) alive, so it can
never outlive the object that owns its storage. Collecting a reference never
runs `~T` — only the owning userdata does. Two limits remain, as in C++:

- a method returning a reference to something `self` does **not** own (a
  global, an element of a container that later reallocates) carries the same
  lifetime contract as the C++ reference itself;
- Lua has no `const`: a reference obtained from `const T&` is writable.

An owned value lives in Lua's userdata memory, which is aligned for 8 bytes
only (Lua's `LUAI_MAXALIGN`): a more strictly aligned `T` (`alignas(16)`, SIMD
types, `long double` on x86-64 Linux) is
rejected at compile time when it would be stored by value. Hand those to Lua
as `std::shared_ptr<T>` / `std::unique_ptr<T>` or `sharedConstructor`.

Assigning to a class-typed property (`b.pos = other.pos`) copies the value
into the member, as `operator=` would. Hosts reading a reference via
`variables.read<T*>` get the address of the referenced object.

To hand Lua a new object from a [native function](embedding-functions.md), use
`lua.createObject<T>(args...)`: it constructs a `T` on top of the stack, owned
by Lua.

## Smart pointers

`std::shared_ptr<T>`, `std::unique_ptr<T>` and `std::weak_ptr<T>` of a bound
class work as parameters, results, properties and variables. The object stays
alive as long as C++ **or** Lua holds it:

<!-- snippet-prelude
struct Enemy { explicit Enemy(std::string n) : name(std::move(n)) {} std::string name; };
struct Item {};
-->
```c++
std::shared_ptr<Enemy> spawn(std::string name);     // result: Lua shares ownership
std::unique_ptr<Item>  craft(int id);               // result: Lua takes ownership
void track(std::shared_ptr<Enemy> e);               // parameter: same control block
void watch(std::weak_ptr<Enemy> e);                 // parameter: observe without owning

auto mt = lua.binding.type<Enemy>("Enemy");
mt.sharedConstructor<std::string>();  // Enemy("orc") uses make_shared
mt.staticFunction<&spawn>("spawn");
lua.variables.write("boss", std::make_shared<Enemy>("Boss"));
auto boss = lua.variables.read<std::shared_ptr<Enemy>>("boss");
```

```lua
local e = Enemy.spawn("orc")
e:attack()                 -- methods and properties as usual
track(e)                   -- C++ gets the original shared_ptr
local a, b = current(), current()  -- both return the same shared_ptr
print(rawequal(a, b))      --> true: same object, same Lua value
```

| | as parameter / read | as result / write |
|---|---|---|
| `std::shared_ptr<T>` | the original control block; `nil` → empty | Lua holds a share |
| `std::unique_ptr<T, D>` | not supported (would take ownership from Lua) | Lua takes ownership, deleter included |
| `std::weak_ptr<T>` | from a shared-owned value; `nil` → empty | not supported (push `lock()`) |

- A `std::shared_ptr<T>` parameter accepts a derived object (see [Inheritance](#inheritance))
  and shares its control block (aliasing constructor).
- Only **shared-owned** values convert to `std::shared_ptr<T>`: objects pushed
  as `shared_ptr`/`unique_ptr` or created by `sharedConstructor`. An object
  from `constructor` or a reference to a member raises
  `... is not shared-owned`; take `T&` or `T*` for those.
- `enable_shared_from_this` works for `sharedConstructor` objects.
- A `std::unique_ptr` member stays owned by its object: it is bound read-only
  and reads as a reference (`ship.engine.power = 9` writes through). A
  `std::shared_ptr` member is read-write.
- Pushing the same object (same type, same address) again yields the same Lua
  value while Lua still holds it, so it can be used as a table key.
- A `shared_ptr` must own its object. One built with the aliasing constructor
  from an empty owner (`use_count() == 0`) is rejected: `variables.write` and
  other host-side pushes throw `std::invalid_argument`, a bound function
  returning one raises a Lua error. A `shared_ptr` with a no-op deleter cannot
  be detected and gives no lifetime guarantee either — use
  [`std::ref`](#non-owning-references) for objects you do not want to share.

### Threads

Only the reference count of a `shared_ptr` is thread-safe; the object is not,
and a `State` must be used from one thread at a time. Sharing an object
between Lua and another C++ thread therefore needs the same synchronization as
in plain C++ (see [Synchronized bindings](#synchronized-bindings)). When Lua drops the last share, `~T` runs in Lua's garbage
collector, on whatever thread is using the state at that moment; give the
`shared_ptr` a custom deleter if the object must be destroyed on a specific
thread.

## Non-owning references

A free function returning `T&` or `T*` hands Lua a **copy** (there is no
`self` to anchor a reference to), and `variables.write` of a raw pointer is
light userdata. To give Lua a reference to an object that C++ keeps alive —
a global, a subsystem, anything that outlives the scripts using it — return or
write a `std::reference_wrapper<T>`:

<!-- snippet-prelude
struct Config { int volume = 0; };
-->
```c++
Config g_config;
std::reference_wrapper<Config> config() { return std::ref(g_config); }
std::optional<std::reference_wrapper<Config>> find(const std::string& name);  // nullable

lua.binding.function<&config>("Config", "get");
lua.variables.write("cfg", std::ref(g_config));
```

```lua
Config.get().volume = 5   -- changes g_config
cfg.name = "lua"          -- same object
```

The reference keeps nothing alive: **you guarantee the object outlives every
Lua use**, as with a raw pointer in C++. Collecting the Lua value never
destroys the object. From a bound method or property a `reference_wrapper`
result is additionally anchored to `self`, like `T&`. As a parameter,
`std::reference_wrapper<T>` refers to the Lua-side object (any `T` or derived
value). Lua has no `const`, so `std::cref` results are writable from Lua.

The reverse direction has the same contract as `T&` and `T*` parameters: a
`std::reference_wrapper<T>` (or `T*`) that C++ **stores** may refer to an
object owned by Lua, which Lua's garbage collector destroys once scripts drop
it. Store a `std::shared_ptr<T>` instead if C++ needs to keep the object.

## Synchronized bindings

A `State` is single-threaded, but a bound object may also be used by other C++
threads (typically via a `shared_ptr` or a reference). Specialize
`Lua::Synchronize<T>` to make every bound access to `T` take the object's
mutex:

```c++
#include <luaembed/Synchronize.hpp>

struct Account {
    std::recursive_mutex mutex;
    int balance = 0;
    void deposit(int amount);
};

template <>
struct Lua::Synchronize<Account> {
    static std::recursive_mutex& mutex(Account& a) { return a.mutex; }
};

auto mt = lua.binding.type<Account>("Account");
mt.method<&Account::deposit>("deposit");
mt.property<&Account::balance>("balance");
mt.lockGuard("locked");
```

Each bound method, property (plain, read-only or computed) and metamethod
(operators, `__tostring`) then runs under the lock; binary
operators lock both operands with `std::scoped_lock`. C++ threads take the same
mutex. Classes without a specialization are unchanged and pay nothing.

A single call is atomic, a sequence of calls is not. `lockGuard` adds a method
that returns a guard holding the lock until the end of its scope:

```lua
do
    local g <close> = account:locked()
    account.balance = account.balance - 10   -- read and write under one lock
end                                          -- unlocked here, also on error
```

The guard also has `g:unlock()` (idempotent) and `g:isLocked()`, and keeps the
object alive while it exists.

- **The mutex must be recursive** (`std::recursive_mutex` or equivalent):
  bound calls lock again while a guard is held, and a method calling back into
  Lua may re-enter other bound members of the same object.
- **Always use `<close>`** (or `unlock()`). A guard that is only dropped is
  unlocked by the garbage collector, which may happen much later — and
  possibly on another thread, which is undefined behaviour for most mutexes.
  The same applies to a guard held across `coroutine.yield()` in a coroutine
  that is never resumed: close it with `coroutine.close`. Resuming such a
  coroutine from another OS thread unlocks there as well: do not yield with an
  open guard if the host may resume on a different thread.
- Locking follows the class a member is **bound on**: a method bound on `Base`
  uses `Synchronize<Base>`, so a derived class should share its base's mutex.
- Only `self` is locked. Other objects passed as arguments are not: for
  `a:transfer(b, 10)`, take a guard on `b` as well if another thread may use it.
- The lock covers the call itself, not objects it hands out. A reference to a
  member (`account.owner.name`) is locked by `Synchronize<Owner>`, if any —
  use a guard on the outer object for multi-step access.
- Like any mutex, locking several objects in varying order can deadlock.
- A guard keeps a shared-owned object (`shared_ptr`, `unique_ptr`) alive even
  through finalizers. A Lua-owned value object can still be finalized while a
  guard holds its lock: Lua finalizes newest first, so a guard taken inside a
  `__gc` that runs before the object's own one outlives it. That guard then
  skips the unlock (the object is gone), but the object was destroyed with its
  mutex locked — undefined behaviour for most mutexes. Don't take guards in
  finalizers.
