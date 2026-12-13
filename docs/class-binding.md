# Binding C++ classes to Lua

luacpp can expose entire C++ classes to Lua as userdata with their own metatable. The `Metatable<T>` template inspects `T` at compile time and registers a default set of metamethods for whichever operators `T` actually provides — `+`, `-`, `*`, `/`, unary `-`, the bitwise operators `&`, `|`, `^` (Lua `~`), `~`, `<<`, `>>`, `==`, `<`, `<=`, a `toString()` method and (if `T` is not trivially destructible) a `__gc` handler that calls the destructor.

## Minimal binding

Class binding lives in its own header — include `<luacpp/Bind.hpp>` (it pulls in `<luacpp/State.hpp>` for you) in any translation unit that calls `state.binding.*`:

```c++
#include <luacpp/Bind.hpp>
#include <luacpp/Metatable.hpp>

struct Vector {
    Vector(float ax = 0, float ay = 0) : x(ax), y(ay) {}
    Vector operator+(const Vector& rhs) const { return Vector(x + rhs.x, y + rhs.y); }
    Vector operator-() const { return Vector(-x, -y); }
    bool operator==(const Vector& rhs) const { return x == rhs.x && y == rhs.y; }
    float x;
    float y;
};

int main() {
    Lua::State lua(Lua::State::LibBase);
    Lua::Metatable<Vector>::registerMetatable(lua);
    lua.binding.constructor<Vector, float, float>("Vector");

    lua.loadAndExecuteScript("v = Vector(1, 2) + Vector(3, 4)");
    auto v = lua.variables.read<Vector*>("v"); // std::optional<Vector*>
    if (v) {
        // (*v)->x == 4, (*v)->y == 6
    }
    return 0;
}
```

`binding.constructor` creates a callable Lua table so `Vector(1, 2)` in Lua constructs the object directly into Lua-owned userdata — no extra copy, no factory function required.

## Member functions and data members

You can also expose member functions and data members:

```c++
struct Vec {
    float x, y;
    Vec(float ax, float ay) : x(ax), y(ay) {}
    float length() const { return std::sqrt(x * x + y * y); }
    Vec scaled(float s) const { return Vec(x * s, y * s); }
};

Lua::Metatable<Vec>::registerMetatable(lua);
lua.binding.constructor<Vec, float, float>("Vec");
lua.binding.method<Vec, &Vec::length>("length");
lua.binding.method<Vec, &Vec::scaled>("scaled");
lua.binding.property<Vec, &Vec::x>("x");
lua.binding.property<Vec, &Vec::y>("y");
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

lua.binding.property<Account, &Account::id>("id");                  // read-only (const)
lua.binding.readOnlyProperty<Account, &Account::audits>("audits");  // read-only
lua.binding.property<Account, &Account::getBalance, &Account::setBalance>("balance");
lua.binding.property<Account, &Account::doubled>("doubled");        // computed, read-only
```

Writing a read-only property raises `property 'id' is read-only`; writing an
unknown key raises `attempt to set unknown property`. A getter returning a
class reference aliases like a class-typed field (see
[Ownership and references](#ownership-and-references)).

### Bitwise operators

`&`, `|`, `^`, `~` (unary), `<<` and `>>` are registered as `__band`, `__bor`,
`__bxor`, `__bnot`, `__shl` and `__shr` when `T` provides them. A Lua number
operand is passed as `int64_t`; a float with an exact integer value converts,
any other float raises `number has no integer representation`. As with the
arithmetic operators, `T op int64_t` and `int64_t op T` are dispatched only if
that C++ expression exists.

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

`binding.staticField` and `binding.staticFunction` attach values or free functions to the constructor table, so calls like `Vec.EPSILON` or `Vec.fromAngle(pi)` work as well:

```c++
constexpr float kEpsilon = 1e-6f;
lua.binding.staticField("Vec", "EPSILON", kEpsilon);

Vec fromAngle(float radians) {
    return Vec(std::cos(radians), std::sin(radians));
}
lua.binding.staticFunction<&fromAngle>("Vec", "fromAngle");
```

```lua
print(Vec.EPSILON)          -- 1e-06
local v = Vec.fromAngle(0)  -- Vec(1, 0)
```

## Inheritance

Declare each direct base with `binding.base<Derived, Base>()`. Both classes
need a registered metatable:

```c++
struct Shape  { virtual ~Shape() = default; virtual float area() const = 0; std::string name; };
struct Circle : Shape { float radius; explicit Circle(float r) : radius(r) {} float area() const override; };

Lua::Metatable<Shape>::registerMetatable(lua);
Lua::Metatable<Circle>::registerMetatable(lua);
lua.binding.base<Circle, Shape>();

lua.binding.method<Shape, &Shape::area>("area");
lua.binding.property<Shape, &Shape::name>("name");
lua.binding.constructor<Circle, float>("Circle");
```

```lua
c = Circle(2)
c.name = "disc"      -- property bound on Shape
print(c:area())      -- method bound on Shape, virtual call → Circle::area
```

What a declared base gives you:

- Methods and properties bound on the base are reachable on derived objects,
  including members bound or re-bound after `base<>()` was called (lookups
  follow the live base tables; nothing is copied). The derived class's
  own members — methods and properties alike — take precedence over
  inherited ones of the same name. Lookup order: own methods, own
  properties, inherited methods, inherited properties; with several bases,
  in `base<>()` declaration order.
- A derived object is accepted wherever the base is expected: `const Base&`,
  `Base&`, `Base*`, `Base` by value, and `variables.read<Base*>`.
- Chains are transitive (declare `B : A` and `C : B`, and `C` gets `A`'s
  members). Multiple inheritance works, including the pointer adjustment for
  a base that does not sit at offset 0.

There is no downcast: a `Shape` passed where a `Circle` is expected is
rejected. A non-virtual diamond (`D : B1, B2` with both deriving from `A`)
holds two `A` subobjects; converting a `D` to `A` is rejected as ambiguous,
as in C++. With `virtual` inheritance there is only one `A` and it works.
Metamethods (operators, `__tostring`) are not inherited — they come
from the derived class's own `registerMetatable`. A plain `Base*` parameter
rejects `nil`; use `std::optional<Base*>` for a nullable pointer.

## Metatable names

Every bound class is registered in Lua's registry under a metatable name.
The default (since v0.3.0) is `"luacpp."` plus the qualified C++ type name,
computed at compile time:

```
luacpp.Vec
luacpp.myns::Grid
```

For named, non-template types this string is **identical across MSVC, GCC
and Clang** — the reason this matters is the host/plugin scenario: a host
application and a plugin built with different compilers can share one
`lua_State` and still recognize each other's bound types. (Previously the
default was `typeid(T).name()`, which is compiler-specific; a host and
plugin built against luacpp < 0.3.0 and ≥ 0.3.0 will not match either —
upgrade both sides together.)

The name is visible wherever Lua uses the metatable's `__name` field: the
default `tostring()` output (`luacpp.Vec: 0x0000019f...`) and type-check
error messages (`bad argument #1 (luacpp.Vec expected, got number)`). The
`luacpp.` prefix keeps the registry key from colliding with metatables you
create yourself via `createMetaTable("Vec", ...)`.

Not guaranteed to match across compilers (deterministic per compiler only):
template instantiations (spelling of arguments differs) and types in
anonymous namespaces. For those — or to pick a custom name — specialize
`Metatable<T>`:

```c++
template <>
struct Lua::Metatable<myns::Grid> {
	static const char* metatableName() { return "luacpp.Grid"; }

	static void registerMetatable(Lua::State& state) {
		Lua::detail::registerDefaultMetatable<myns::Grid>(state);
	}

	template <typename... Args>
	static myns::Grid* create(Lua::State& state, Args&&... args) {
		myns::Grid* obj = state.createUserData<myns::Grid>(std::forward<Args>(args)...);
		state.assignMetaTable(metatableName());
		return obj;
	}
};
```

## Ownership and references

A bound object lives in Lua either as an **owned** value or as a **reference**:

| Where the value comes from | What Lua gets |
|---|---|
| `binding.constructor`, a method/function returning `T` by value | owned copy; Lua's GC runs `~T` |
| a class-typed property (`obj.pos`) | reference to the member, anchored to `obj` |
| a bound method returning `T&`, `const T&` or `T*` | reference to the result, anchored to `self` |
| a free/static function returning `T&` / `T*` | owned copy (there is no owner to anchor to) |

A reference writes through to the C++ object, so nested access behaves the
way it reads:

```c++
struct Body { Vec pos; Vec& position() { return pos; } };
lua.binding.property<Body, &Body::pos>("pos");
lua.binding.method<Body, &Body::position>("position");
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

Assigning to a class-typed property (`b.pos = other.pos`) copies the value
into the member, as `operator=` would. Hosts reading a reference via
`variables.read<T*>` get the address of the referenced object.

If you specialize `Metatable<T>` with your own `registerMetatable` and install
your own `__gc`, skip destruction for references:
`if (!Lua::detail::ownsObject<T>(L, 1)) return 0;`. Specializations that call
`registerDefaultMetatable<T>` need no change.
