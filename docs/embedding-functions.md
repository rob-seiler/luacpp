# Embedding C++ functions in Lua

Loading and executing a script doesn't provide much benefit without exposing your own functions so the Lua side can call back into the application. LuaEmbed offers several mechanisms for this — from a plain C-style callback up to lambdas with capture and bound member functions.

## Plain C-style callbacks: `registerNativeFunction`

For simple functions with no dependencies, the lightest option is `registerNativeFunction`. It takes the same signature as a raw `lua_CFunction`.

```c++
#include <luaembed/State.hpp>
#include <chrono>
#include <thread>

int luaSleep(lua_State* lvm) {
    Lua::State lua(lvm);
    const int sleepTime = lua.getArgument<int>(1);
    std::this_thread::sleep_for(std::chrono::seconds(sleepTime));
    return 0;
}

int main() {
    const char* src = "sleep(2)";

    Lua::State lua;
    lua.registerNativeFunction<&luaSleep>("sleep");
    lua.loadAndExecuteScript(src);
    return 0;
}
```

**Exceptions.** Give the function as a template argument, as above, whenever it is known at compile time: a C++ exception it throws (`getArgument` throws for a wrong argument type) then becomes a Lua error with the exception's message, like in bound functions. The runtime form `registerNativeFunction("sleep", luaSleep)` registers the function as is; an exception escaping it bypasses Lua's error handling, loses its message (the call fails with "C++ exception escaped a native function") and, inside a coroutine, makes `coroutine.resume` return `false` with an arbitrary error value and leaves the coroutine unusable. Use the runtime form only for functions that do not throw, or whose pointer is known only at run time.

## Carrying state through upvalues: `registerNativeFunctionWithUpvalues`

If your callback needs access to an object, attach it as an upvalue. Inside the function you read it back via `getUpValue`. A pointer travels as light userdata: read it as `void*` (or `const void*`) and cast it back. `getUpValue<User*>` would expect a bound `User` object instead.

```c++
#include <luaembed/State.hpp>
#include <iostream>

struct User {
    const char* name;
};

int sayHello(lua_State* lvm) {
    Lua::State lua(lvm);
    const auto* user = static_cast<const User*>(lua.getUpValue<const void*>(1));
    std::cout << "Hello " << user->name << std::endl;
    return 0;
}

int main() {
    const char* src = "sayHello()";

    User user{"John"};

    Lua::State lua;
    lua.registerNativeFunctionWithUpvalues("sayHello", sayHello, &user);
    lua.loadAndExecuteScript(src);
    return 0;
}
```

## Lambdas and captures: `registerMethod`

For more flexible cases, `registerMethod` accepts a `std::function<int(State&)>`. That lets you pass lambdas with capture lists or member functions bound via `std::bind`, without writing the upvalue plumbing yourself.

```c++
#include <luaembed/State.hpp>

int main() {
    const char* src = R"(
        x = score()
        y = score()
    )";

    unsigned int value = 0;

    Lua::State lua;
    lua.registerMethod("score", [&value](Lua::State& lua) -> int {
        return lua.setReturnValue(++value);
    });
    lua.loadAndExecuteScript(src);
    return 0;
}
```

`setReturnValue` pushes its arguments onto the stack and returns the count — exactly what Lua expects as the return value of a C callback.

## Raising errors

An exception thrown from a registered or bound function becomes an ordinary Lua error with the calling script's position; a script can catch it with `pcall`. Throw `Lua::ScriptError` for a message meant for the script author: it is raised as is (`motion:2: moveTo: velocity must be positive, got -1.000000`), like `luaL_error`. Any formatting works:

<!-- snippet-prelude
#include <stdexcept>
#include <string>
-->
```c++
lua.registerMethod("moveTo", [](Lua::State& s) -> int {
    const double velocity = s.getArgument<double>(1);
    if (velocity <= 0.0) {
        throw Lua::ScriptError("moveTo: velocity must be positive, got " + std::to_string(velocity));
    }
    return 0;
});
```

Any other `std::exception` is raised as `C++ exception: <what>` (it usually reports a host problem, not a script mistake), and an exception of another type as `C++ exception: unknown`.

## Option tables: `Lua::Options`

Named, optional arguments are often passed as a table: `moveTo(x, y, { velocity = 10, mode = "joint" })`. `Lua::Options` reads such an argument with defaults and the same error style as plain arguments:

<!-- snippet-prelude
#include <optional>
#include <string>
void moveTo(double x, double y, double velocity, const std::string& mode, std::optional<int> id);
-->
```c++
#include <luaembed/Options.hpp>

lua.registerMethod("moveTo", [](Lua::State& s) -> int {
    Lua::Options opts(s.getState(), 3);
    moveTo(s.getArgument<double>(1), s.getArgument<double>(2),
           opts.get("velocity", 1.0),                 // default if missing
           opts.get<std::string>("mode"),             // required
           opts.get<std::optional<int>>("id"));       // may be missing
    return 0;
});
```

- The argument is a table, or nil / missing for no options: every option then takes its default. Anything else raises `bad argument #3 to 'moveTo' (table expected, got number)`.
- A wrong or missing required option raises `motion:4: bad option 'velocity' to 'moveTo' (number expected, got string)`, with the script's position; a script can catch it with `pcall`.
- Values convert as arguments do: `2.5` is no `int`, a string no number. A default is used only for a missing option, never for one of the wrong type. Fields are read raw (no metamethods).
- `Lua::Options` is also a parameter type for bound functions and methods: `void configure(int axis, Lua::Options opts)` takes the argument at its position.
- `Options` refers to the argument's stack slot: use it only during the call, like a `std::string_view` parameter. Strings read as `const char*` or `std::string_view` stay valid as long.

## Lua functions as callbacks: `std::function` parameters

A bound function or method can take a `std::function<R(Args...)>` parameter; the script passes a Lua function. There are two ways to use it.

**Called during the call.** The script hands C++ a piece of logic, C++ calls it (once or many times) and is done with it before it returns:

<!-- snippet-prelude
#include <functional>
#include <vector>
struct Curve {
    std::vector<double> samples;
    int count(std::function<bool(double)> predicate) const {
        int n = 0;
        for (double y : samples) n += predicate(y) ? 1 : 0;
        return n;
    }
};
-->
```c++
Lua::Metatable<Curve>::registerMetatable(lua);
lua.binding.method<Curve, &Curve::count>("count");
```

```lua
local peaks = curve:count(function(y) return y > 12.5 end)
```

**Stored and called later.** The script registers a handler, C++ keeps the `std::function` and calls it when the event happens:

<!-- snippet-prelude
#include <functional>
#include <string>
#include <vector>
struct Events {
    std::vector<std::function<void(double)>> onLimit;
    void onLimitExceeded(std::function<void(double)> handler) { onLimit.push_back(std::move(handler)); }
    void raise(double value) {
        for (auto& handler : onLimit) handler(value);   // may throw Lua::LuaException
    }
};
-->
```c++
Lua::Metatable<Events>::registerMetatable(lua);
lua.binding.method<Events, &Events::onLimitExceeded>("onLimitExceeded");
```

```lua
events:onLimitExceeded(function(value) print("force too high: " .. value) end)
```

The argument must be a function; anything else raises `bad argument #1 to 'onLimitExceeded' (function expected, got number)`. Take `std::optional<std::function<...>>` to accept nil as well. `getArgument<std::function<...>>(i)` reads one in a `registerMethod` callback.

**Calling.** Arguments are pushed with `Stack<Args>`; the result is read as `executeFunctionReturning` reads it: strictly (a string is no number), `void` ignores whatever the function returns, `std::optional<T>` accepts nil, a `std::tuple` reads several results. Each call runs protected under the State's limits: the instruction budget, `interrupt()` and the memory limit stop a callback as they stop any script.

**Errors.** A failing call throws `Lua::LuaException`: a Lua error in the function, a stopped call (`BudgetExceeded`, `Interrupted`, `MemoryError`), or a result of the wrong type (`ResultTypeMismatch`, "callback: result 1: number expected, got nil"). It is not passed to the logger or the error handler; the code calling the `std::function` decides:

- **Catch it** to handle it in C++ (log it, skip this handler, use a fallback).
- **Let it propagate** out of a bound function: it becomes the same Lua error again in the calling script, with its own message and status (no `C++ exception:` prefix), and the outer call reports it once as usual. A budget stop stays `BudgetExceeded`, a memory error `MemoryError`. An error object that is not a string (`error({code = 1})`) arrives as its string form.
- **Outside any script** (case 2, called from your event loop), an uncaught `LuaException` reaches your code like any C++ exception.

With the traceback enabled (`diagnostics.setTracebackEnabled`), the exception carries the callback's stack (`e.error().message.traceback()`, included in `what()`).

**Coroutines.** The callback always runs on the main thread of the VM, not on the coroutine that passed it, so it works in every situation:

- registered from a coroutine that has finished and was collected since;
- called while a coroutine runs (a bound function, called from a coroutine, triggers a stored handler);
- called from the host while scripts are suspended in coroutines.

A callback runs to completion: it cannot `coroutine.yield()` (that is an error, thrown as `LuaException`), because a C++ caller cannot be suspended halfway. Inside the callback, `coroutine.running()` is the main thread. A handler that has to wait, say "move to a safe position, then wait 2 s", should start a new coroutine for that work instead of waiting itself.

**Lifetime.** The `std::function` keeps the Lua function (and everything it captures as upvalues) alive until the `std::function` and its copies are destroyed. Once the State is gone, calling it throws `std::logic_error`; destroying it is always safe. Two consequences:

- Drop handlers you no longer need (unregister, clear the vector); otherwise their closures stay in memory as long as the State lives.
- A cycle through C++ is not collected: a bound object that Lua owns, storing a handler whose closure refers to that same object, keeps both alive until the State is closed. Store such handlers outside the object, or clear them explicitly.

Calls follow the same thread rule as the State itself: invoke the `std::function` on the thread that uses the State.

## Several signatures under one name

The callbacks above read their arguments by hand, so one function can already accept different argument types. For typed C++ functions, `binding.staticFunction`, `binding.method` and `binding.constructor` take several signatures under one Lua name; each call picks the best match by C++'s overload rules, or raises an error listing the candidates:

<!-- snippet-prelude
int parse(const char* text);
int parse(const char* text, int base);
-->
```c++
lua.createTable("Util", [](Lua::Table&) {});
lua.binding.staticFunction<Lua::resolve<int(const char*)>(&parse),
                           Lua::resolve<int(const char*, int)>(&parse)>("Util", "parse");
```

```lua
Util.parse("42")        -- parse(const char*)
Util.parse("ff", 16)    -- parse(const char*, int)
```

See [Overloads](class-binding.md#overloads) for the ranking and the error messages.

## Working on the Lua stack yourself: `StackGuard`

Bound functions rarely need the C API. If you do call it, `Lua::StackGuard`
restores the stack on every way out of the scope, exceptions and Lua errors
included:

<!-- snippet-prelude
#include <luaembed/StackGuard.hpp>
#include <lua/lua.hpp>
-->
```c++
int countFields(lua_State* L, int index) {
    index = lua_absindex(L, index);
    int count = 0;
    lua_pushnil(L);
    Lua::StackGuard guard(L);          // back to the level below the key
    while (lua_next(L, index) != 0) {
        ++count;
        lua_pop(L, 1);
    }
    return count;
}
```

The second argument is the number of values on top that the guard removes
(default 1, 0 to keep the current level). Call `release()` once Lua has
consumed the values. `DefaultStackGuard` also asserts in debug builds that the
code in between left the stack balanced.

## When to use which

| Method | Use when |
|---|---|
| `registerNativeFunction` | Function is stateless or only depends on global state |
| `registerNativeFunctionWithUpvalues` | Function needs a fixed C++ object (passed by pointer) |
| `registerMethod` | Function needs a lambda capture, member binding, or any `std::function` |
| `std::function` parameter | A script passes a function for C++ to call now or later (callbacks, handlers) |
| Overloads (`staticFunction<&f, &g>`) | One Lua name for several typed C++ signatures |
