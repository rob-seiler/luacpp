# Reading and writing values

Another way of interacting between Lua and C++ is by reading and writing variables directly. LuaEmbed provides type-templated accessors for primitives and several flavors for tables.

## Primitive types

To pass variables from C++ to Lua, use `variables.write`:

```c++
Lua::State state;
state.variables.write<double>("x", 3.1415);
```

And to read them back, `variables.read`:

```c++
Lua::State state;
auto x = state.variables.read<double>("x"); // std::optional<double>
if (x) {
    // *x is the value
}
```

`variables.read` returns `std::optional<T>` so that "global not set" and "global has a different type" both surface as `nullopt` — querying for a value is not the same as treating its absence as an error.

For interacting with function arguments and upvalues inside a callback there are dedicated helpers — `getArgument<T>(index)` and `getUpValue<T>(index)`.

## Numbers and strings

Lua numbers are either integers or floats. LuaEmbed keeps the subtype when it
pushes a value: C++ integers become Lua integers, `float`/`double` become Lua
floats (`3` and `3.0` stay different in `math.type`).

Reading converts only when no value is lost:

- **Integer types** accept integers and floats with an exact integer value
  (`2` and `2.0`, not `2.5`), within the range of the target type (`300`
  does not fit `int8_t`). `uint64_t` accepts the whole `int64_t` range and
  wraps, matching how it is pushed.
- **`float`** rejects finite values beyond its range; `inf` and `nan` convert.
- **Strings** accept only strings, and keep embedded zeros.
- There is no string ↔ number coercion: `"2"` is not a number and `2` is not
  a string.

What happens on a mismatch depends on the side. In a bound function,
property or native callback (`getArgument`) the script gets a Lua error
(`bad argument #1 to 'f' (number has no integer representation)`). A
missing number argument is an error too; use `std::optional<T>` for
optional ones. On the host side, `variables.read`,
`executeFunctionReturning` and table reads return `nullopt` / `false`, or
skip / throw for `readTableIfMatching` / `readTable`.

## Optional values

`std::optional<T>` maps to "a `T` or `nil`" everywhere a value crosses the
boundary: `pushToStack` turns `nullopt` into `nil`, and
`getArgument<std::optional<T>>` turns `nil` or a missing argument into
`nullopt`.

```c++
state.registerNativeFunction("double", [](lua_State* lvm) -> int {
    Lua::State L(lvm);
    auto v = L.getArgument<std::optional<int>>(1);   // double() and double(nil) → nullopt
    L.pushToStack(v ? std::optional<int>(*v * 2) : std::nullopt);
    return 1;
});
```

Reading an optional with `variables.read` nests two optionals: the outer one
says whether the read matched, the inner one whether the value was `nil`.

## Calling Lua functions: one or several return values

`executeFunctionReturning<T>` calls a global Lua function and reads its
result. With a `std::tuple` or `std::pair` it reads several return values:

```lua
function divmod(a, b) return a // b, a % b end
function lookup(key) if key == "a" then return true, "alpha" end return false end
```

```c++
auto r = state.executeFunctionReturning<std::pair<int, int>>("divmod", 17, 5);
// r == std::pair{3, 2}

auto hit = state.executeFunctionReturning<
    std::tuple<bool, std::optional<std::string>>>("lookup", "b");
// hit == std::tuple{false, std::nullopt}
```

The result is `nullopt` when the call fails or any element has the wrong
type. A wrong type is reported through the error handler as
`ResultTypeMismatch`, naming the result
(`executeFunctionReturning: 'lookup': result 2: string expected, got number`). Return values the function does not produce read as `nil`: a plain
element then fails the whole read, a `std::optional` element becomes
`nullopt`.

## Keeping Lua values: `LuaRef`

A `Lua::LuaRef` holds a Lua value of any type (function, table, userdata,
…) from C++ and keeps it alive until the last copy is gone. Calling a
function through a ref skips the name lookup, and the script cannot swap or
read the value through a global:

```c++
lua.loadAndExecuteScript("function onTick(dt) end");
Lua::LuaRef onTick = lua.variables.ref("onTick");   // raw lookup, once
lua.executeFunction(onTick, 0.016);                 // every tick, no lookup

std::optional<Lua::LuaRef> chunk = lua.load("runs = (runs or 0) + 1", "=evaluation");
if (chunk) lua.executeFunction(*chunk);             // compiled once, run often
```

`load` takes Lua's chunk name (`"=evaluation"` reads as `evaluation:3:` in
errors) and mode (`"t"`, `"b"`, `"bt"`, narrowed to text by
`StatePolicy::binaryChunks`); `loadScript(key, code, chunkName)` takes the
same name.

To run a compiled chunk again and again without one run seeing what an
earlier one left behind, use an
[`IsolatedRun`](untrusted-scripts.md#isolated-runs): it builds fresh
globals for every run, protects the libraries and keeps closures of an
earlier run on their own globals.

`setEnvironment` only replaces the chunk's globals (`_ENV`), for instance to
give it a table of its own instead of the state's globals:

<!-- snippet-prelude
#include <luaembed/LuaRef.hpp>
-->
```c++
std::optional<Lua::LuaRef> evaluation = lua.load("result = 1", "=evaluation", "t");
Lua::LuaRef env = lua.newTable().set("math", lua.variables.ref("math"));
evaluation->setEnvironment(env);                    // the chunk's _ENV
lua.executeFunction(*evaluation);                   // writes env.result, not a global
```

This does not keep runs apart: functions the chunk defined in an earlier
run share its `_ENV` and see the new environment too, and `env.math` is the
real library table, which a script can change for every later run.

`executeFunction` and `executeFunctionReturning` take a ref wherever they
take a name, with the same error reporting and limits. Refs are also
arguments, return values of bound functions and parameters:

<!-- snippet-prelude
#include <luaembed/LuaRef.hpp>
-->
```c++
Lua::LuaRef handler;
lua.registerMethod("setHandler", [&handler](Lua::State& s) {
    handler = s.getArgument<Lua::LuaRef>(1);        // any value, nil included
    return 0;
});

Lua::LuaRef cfg = lua.variables.ref("config");
int width  = cfg.field<int>("width").value_or(640); // raw, like Table
Lua::LuaRef window = cfg.field("window");           // nested ref
cfg.setField("width", 800);
double scale = window.get<double>();                // TypeMismatchException if not a number
auto title   = window.tryGet<std::string>();        // std::optional
bool same    = (cfg == lua.variables.ref("config")); // raw equality
```

`lua.newTable()` creates an anonymous table; `set` returns the ref, so a
nested result is one expression. An empty `std::optional` leaves the field
out, and a ref stored under two keys stays one table:

<!-- snippet-prelude
#include <luaembed/LuaRef.hpp>
-->
```c++
Lua::LuaRef measurement = lua.newTable().set("name", "Fmax").set("value", 12.5);
Lua::LuaRef result = lua.newTable()
    .set("ok", true)
    .set("reason", std::optional<std::string>{})          // no field
    .set("byId", lua.newTable().set(7, measurement))
    .set("byName", lua.newTable().set("Fmax", measurement));
result.setMetatable("rx.CommandResult");                   // false if not registered
lua.executeFunction("onResult", result);
```

The type of a global or a field is one call away:
`lua.variables.ref("onTick").type() == Lua::Type::Function`,
`cfg.field("window").type()`.

Rules:

- A ref to a global holds the value the global had when the ref was made.
  Assigning the global later does not change the ref.
- Copying makes a new reference to the same value; moving takes it over. A
  default-constructed `LuaRef` is empty and reads as `nil`.
- A ref belongs to one VM; using it with a `State` of another VM throws
  `std::logic_error`. Coroutines of the same VM are fine.
- A ref may outlive its `State`: every access then throws `std::logic_error`,
  destroying it does nothing. The order in which a host tears things down
  does not matter. With a VM LuaEmbed only borrows (a `State` around a
  coroutine of a VM it did not create), this happens when the last wrapper
  goes, while the VM runs on; the ref's registry slot then stays until the VM
  closes. Keep such a wrapper alive as long as its refs.
- A C++ object that holds a ref to a Lua value which in turn keeps the object
  alive (a cycle through a userdata) is never collected before the VM
  closes.
- Not thread-safe; the same rules as for `State` apply.

## Preloading scripts: `loadScript` / `executeScript`

`loadScript` compiles a script and keeps it in the VM under a key of your
choice; `executeScript` runs it, as often as you like, without compiling it
again:

```c++
lua.loadScript("tick", "count = (count or 0) + 1", "=tick");   // code and chunk name
lua.loadScript(7, Lua::File("scripts/startup.lua"));           // or from a file

lua.executeScript("tick");
lua.executeScript(7);
```

Keys are strings, numbers or booleans. Loading under an existing key replaces
the script. `executeScript` reports `RegistryKeyNotFound` for a key without a
script. Scripts cannot reach the stored ones. The runs share the state's globals;
use `load` with an [`IsolatedRun`](untrusted-scripts.md#isolated-runs) to
keep them apart, or a `LuaRef` if you would rather hold the script than name
it.

## Tables

Tables come in several flavors depending on how much you know about their contents at compile time.

### Homogeneous tables: `variables.readTable` / `variables.readTableIfMatching`

The simplest case is a table where every value has the same type. `variables.readTable` throws `Lua::TypeMismatchException` on a type mismatch; `variables.readTableIfMatching` silently skips offending entries.

Read strings as `std::string`, as keys and as values: every table read (also `Table::read`, `readIfMatching` and `readValue`) pops what it read before returning, so `std::string_view` / `const char*` would point into a Lua string nothing keeps alive. They are rejected at compile time.

```c++
Lua::State state;
try {
    std::map<std::string, double> values = state.variables.readTable<std::string, double>("lut");
} catch (const Lua::TypeMismatchException&) {
    // handle exception
}
```

### Type-erased reads: `variables.readTableGeneric`

If you want to inspect a table without committing to a value type, `variables.readTableGeneric` wraps each cell in a `Generic` that can be queried or converted to string.

A number keeps its subtype (`isInteger()` / `isDouble()`), and `toString()`
formats it as Lua does (`2`, `2.0`, `2.5`). `get<T>()` for an arithmetic `T`
converts between the subtypes under the rules above and throws
`std::out_of_range` when the value does not fit; a value that is not a number
throws `std::bad_variant_access`. As in Lua, `2` and `2.0` compare equal, so
they are the same key in a `std::map<Generic, Generic>`.

Nested tables are copied up to 100 levels deep; deeper nesting, and a table
that contains itself (`t.self = t`), throws `std::runtime_error`.

```c++
Lua::State state;
auto map = state.variables.readTableGeneric("table");
for (const auto& [key, value] : map) {
    std::cout << key.toString() << ": " << value.toString() << std::endl;
}
```

### Paths into nested tables: `variables[...]`

`variables["name"]` starts a path at a global; every further `[key]` goes
one table deeper. Building the path reads nothing and cannot fail: the path is
resolved only by `get`, `tryGet`, `set` (or `=`) and `ref`, in one walk on
the Lua stack without registry references:

```c++
lua.loadAndExecuteScript("config = { window = { width = 800 }, plugins = { 'a', 'b' } }");

int width = lua.variables["config"]["window"]["width"].get<int>();   // throws if missing
std::optional<std::string> first = lua.variables["config"]["plugins"][1].tryGet<std::string>();
std::optional<int> depth = lua.variables["config"]["nested"]["x"].tryGet<int>(); // nullopt

lua.variables["config"]["window"]["height"] = 600;                  // or .set(600)
Lua::LuaRef window = lua.variables["config"]["window"].ref();        // keep the table
```

| | the path is broken (a step is not a table) | the value has another type |
|---|---|---|
| `get<T>()` | `TypeMismatchException` ("config.window: …") | `TypeMismatchException` |
| `tryGet<T>()` | `std::nullopt` | `std::nullopt` |
| `set(v)` / `= v` | `TypeMismatchException`; nothing is created on the way | — |
| `ref()` | `TypeMismatchException`; a missing last key gives a nil ref | — |

A `LuaRef` starts a path the same way: `cfg["window"]["width"].get<int>()`.
Keys may be strings and integers (and any other key type), mixed. Access is
raw, as everywhere on the host side.

A path lives for one expression: its keys may point into temporaries, so it
cannot be stored (`auto p = lua.variables["a"]; p.get<int>()` does not
compile). Keep a value with `ref()` instead.

### Nested tables: `variables.withTableDo`

For tables with mixed value types or nested structures, `variables.withTableDo` hands you a `Table` object scoped to a callback. The table is automatically popped off the stack when the callback returns.

```c++
int a;
float b;
std::string c;

Lua::State state;
state.variables.withTableDo("map", [&a, &b, &c](Lua::Table& table) {
    table.readValue<int>("a", a);
    table.readValue<float>("b", b);
    table.readValue<std::string>("c", c);
}, false);  // false = do not create if missing
```

The same method also writes — read and write are both available on the `Table` object.

Access from the host is raw, for globals (`variables`, `executeFunction`, …)
as for `Table`: a metatable a script set on `_G` or on a table is not
consulted, so the host never runs script code it did not call itself. A nil
or NaN key, which Lua cannot store, throws `std::invalid_argument`.

A `Generic` holding a table (`variables.write("t", Lua::Generic(map))`) is
written as a new Lua table, nested tables included.

### Trivial writes: `variables.writeTable`

For simple homogeneous tables there is also a one-liner:

```c++
std::map<std::string, int> table = { { "a", 10 }, { "b", 20 } };
Lua::State state;
state.variables.writeTable("map", table);
```

## Large buffers without copying: `ArrayView`

Copying thousands of numbers into a Lua table for every call is expensive. A
`Lua::ArrayView<T>` hands Lua a view of a contiguous C++ buffer
(`std::vector`, `std::array`, a C array, or pointer + size) instead. Like
`std::span`, the element type says whether Lua may write:

<!-- snippet-prelude
std::vector<double> measure();
-->
```c++
#include <luaembed/ArrayView.hpp>

std::vector<double> curve = measure();
lua.executeFunction("analyze", Lua::ArrayView<const double>(curve)); // read-only
lua.executeFunction("smooth",  Lua::ArrayView<double>(curve));       // writes back
```

```lua
function analyze(curve)
    local sum = 0
    for i, y in ipairs(curve) do sum = sum + y end
    return sum / #curve
end

function smooth(curve)
    for i = 2, #curve - 1 do
        curve[i] = (curve[i - 1] + curve[i] + curve[i + 1]) / 3
    end
end
```

- `v[i]` reads element `i` (1-based) straight from the buffer; outside
  `1..#v` (and for non-number keys) it is `nil`, like a table.
- `#v` is the element count; `ipairs(v)` works. `pairs` and the `table`
  library do not — the view is a userdata, not a table.
- `T` is an arithmetic type (`double`, `float`, integers, `bool`).
- `bool` elements are Lua booleans (`true`/`false`). For 0/1 numbers, view
  the buffer as `uint8_t` instead:
  `Lua::ArrayView<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(flags), n)`.

**Writing.** `ArrayView<const T>` raises an error on any assignment.
`ArrayView<T>` (from a non-const buffer) writes `v[i] = x` straight into the
buffer. The size is fixed: an index outside `1..#v` is an error, not an
append. The value must fit the element type — nothing is truncated or
converted silently: `300` into a `uint8_t` buffer, `2.5` into an `int`
buffer, a string into a number buffer or a number into a `bool` buffer raise
an error. A `uint64_t` buffer follows the reading rule above: elements of
2^63 and more read as negative integers, and those write back unchanged. A writable view converts to a read-only one
(`ArrayView<const T> ro = rw;`); both share the lifetime below. If another
C++ thread reads the buffer while a script writes it, synchronize as in plain
C++ — `Synchronize<T>` covers bound classes, not views.

**Lifetime.** The view is valid while any C++ copy of the `ArrayView` exists.
After that, every access from Lua raises an error ("the data of this array
view is no longer available") instead of touching freed memory — even if a
script stored the view in a global. Passed as a temporary, as above, the view
lives exactly as long as the call. A named `ArrayView`, or one kept as a
member and returned by a bound method, stays valid as long as it lives. The
buffer itself must outlive every C++ copy of the view, and the view must be
destroyed on the thread that uses the `State`.

Reading an `ArrayView` back from Lua is not supported.

**Element type known only at runtime.** `Lua::AnyArrayView` is a read-only
view that takes the element type as a tag instead of a template argument, so
a host does not need a `std::variant` of views:

<!-- snippet-prelude
struct Channel { const void* data; std::size_t count; Lua::ElementType type; };
Channel channel();
-->
```c++
Channel ch = channel();
lua.executeFunction("analyze", Lua::AnyArrayView(ch.data, ch.count, ch.type));
```

The tags are `ElementType::Bool`, `Int8` .. `Int64`, `UInt8` .. `UInt64`,
`Float` and `Double`. Lua sees the same as for `ArrayView<const T>`, and the
lifetime rule is the same. Any `ArrayView` converts to an `AnyArrayView`
(read-only, sharing its lifetime); `type()` gives its tag.
