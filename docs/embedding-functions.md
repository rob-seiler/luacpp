# Embedding C++ functions in Lua

Loading and executing a script doesn't provide much benefit without exposing your own functions so the Lua side can call back into the application. luacpp offers several mechanisms for this — from a plain C-style callback up to lambdas with capture and bound member functions.

## Plain C-style callbacks: `registerNativeFunction`

For simple functions with no dependencies, the lightest option is `registerNativeFunction`. It takes the same signature as a raw `lua_CFunction`.

```c++
#include <luacpp/State.hpp>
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
    lua.registerNativeFunction("sleep", luaSleep);
    lua.loadAndExecuteScript(src);
    return 0;
}
```

## Carrying state through upvalues: `registerNativeFunctionWithUpvalues`

If your callback needs access to an object, attach it as an upvalue. Inside the function you read it back via `getUpValue`. A pointer travels as light userdata: read it as `void*` (or `const void*`) and cast it back. `getUpValue<User*>` would expect a bound `User` object instead.

```c++
#include <luacpp/State.hpp>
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
#include <luacpp/State.hpp>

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
#include <luacpp/Options.hpp>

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

## When to use which

| Method | Use when |
|---|---|
| `registerNativeFunction` | Function is stateless or only depends on global state |
| `registerNativeFunctionWithUpvalues` | Function needs a fixed C++ object (passed by pointer) |
| `registerMethod` | Function needs a lambda capture, member binding, or any `std::function` |
