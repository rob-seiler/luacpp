# Error handling and tracebacks

Every failure LuaEmbed encounters — load errors, runtime errors, LuaEmbed-side
detections like a missing function — is surfaced as a `Lua::LuaError` and
routed through two per-VM slots: a passive **logger** and an active
**handler**. Optionally, runtime errors can carry a full Lua stack
**traceback**.

## LuaError

<!-- snippet: skip -->
```c++
struct LuaError {
    Category   category; // Load or Runtime
    Status     status;   // mirrors Lua's codes, plus luaembed-side detections
    LuaMessage message;  // Lua's error string, with parsing helpers
};
```

`Category::Load` means the chunk never ran (`loadstring`/file/syntax/IO
errors); `Category::Runtime` means a protected call failed. Positive
`Status` values mirror Lua's own codes (`RuntimeError`, `SyntaxError`,
`MemoryError`, `MsgHandlerError`, `FileError`); negative values are
detections made by LuaEmbed itself (`FunctionNotFound`,
`RegistryKeyNotFound`, `InvalidKey`, `StackOverflow`, `ResultTypeMismatch`, and `Interrupted` /
`BudgetExceeded` from [execution limits](untrusted-scripts.md)) —
`isLuaEmbedError()` tells the two apart. `describe(status)` returns a stable
name for logging.

`StackOverflow` means an `executeFunction*` call needs more Lua stack than
the VM can provide for its arguments and results (the limit is
`LUAI_MAXSTACK`, one million slots by default); nothing was called. If
pushing an argument throws (e.g. a non-owning `shared_ptr`, a `Generic`
table with a NaN key), the exception propagates and the stack is left as it
was before the call.

`ResultTypeMismatch` means an `executeFunction*Returning` call succeeded but
a result is not of the requested type; the function did run. The message
names the function, the result position and both types, e.g.
`executeFunctionReturning: 'evaluate': result 1: number expected, got nil`,
and the call returns `nullopt`.

## Logger and handler slots

Both slots live in the per-VM context, so every `State` wrapper around the
same `lua_State` sees the same configuration. The logger observes, the
handler reacts; on an error the logger always fires first.

```c++
Lua::State lua;

// Passive observation. Default is a StreamLogger to std::cerr;
// nullptr silences logging entirely.
auto& mem = lua.diagnostics.installLogger<Lua::MemoryLogger>();

// Active reaction. Default is none (error-code style).
lua.diagnostics.installErrorHandler<Lua::ThrowHandler>();
```

Available loggers: `StreamLogger` (any `std::ostream`), `MemoryLogger`
(accumulates `LuaError`s, pull via `entries()`), `CallbackLogger`
(bridge to spdlog/glog/your own sink). Available handlers: `ThrowHandler`
(throws `LuaException`, which carries the full `LuaError`) and
`CallbackHandler` (arbitrary `std::function` — conditional throw, abort,
custom exception types).

Without a handler, the execute functions simply return their
`LuaError::Status` (or `std::nullopt` for the `*Returning` variants) and
the logger keeps the details.

## LuaMessage

Lua error strings follow the format `<chunkname>:<line>: <text>`.
`LuaMessage` keeps the original string and parses that prefix on demand,
best-effort:

<!-- snippet-prelude
extern Lua::LuaError err;
-->
```c++
const Lua::LuaMessage& msg = err.message;
msg.raw();    // the full original string
msg.source(); // std::optional<std::string> — "scripts/main.lua"
msg.line();   // std::optional<int>         — 12
msg.text();   // "attempt to index a nil value (field 'position')"
```

`source()`/`line()` return `nullopt` when the message has no parseable
prefix (e.g. `error({...})` with a table, or `error(msg, 0)`); `text()`
then falls back to the raw string.

An error object that is not a string is converted like `tostring` does,
honoring `__tostring`. That metamethod runs under the
[execution limits](untrusted-scripts.md); if it fails or is stopped, the
message is `(error object is a <type> value)`.

A C++ exception thrown by a debug hook (`diagnostics.registerDebugHook`)
becomes a Lua error `C++ exception: <what()>`, like one from a bound
function; outside a call LuaEmbed protects it is dropped. An exception
thrown by a warning logger drops that warning: warnings never raise.

## Warnings

Lua's `warn` and errors in finalizers (`__gc`) go to a separate channel that
never raises. By default it is off until a script calls `warn("@on")`, and
then writes `Lua warning: <text>` to stderr. A warning logger receives the
warnings instead, from the start:

```c++
auto& warnings = lua.diagnostics.installWarningLogger<Lua::MemoryWarningLogger>();
lua.loadAndExecuteScript("warn('disk ', 'almost full')");
// warnings.entries() == {"disk almost full"}
```

`StreamWarningLogger` (any `std::ostream`, default `std::cerr`),
`MemoryWarningLogger` and `CallbackWarningLogger` mirror the error loggers;
derive from `WarningLogger` for your own. The pieces of one `warn` call
arrive as one message. Scripts can still switch the logger off and on with
`warn("@off")` and `warn("@on")`; these control messages are not logged.
`setWarningLogger(nullptr)` turns warnings off for good.

## Debug hooks

`diagnostics.registerDebugHook` calls a function on VM events: `MaskLine`,
`MaskCall` (tail calls included), `MaskReturn`, or `MaskCount` every
`count` instructions. Combine masks with `|`:

<!-- snippet-prelude
#include <iostream>
-->
```c++
lua.diagnostics.registerDebugHook([](Lua::State&, const Lua::DebugInfo& info) {
    if (info.event == static_cast<int>(Lua::EventCodes::Line)) {
        std::cout << info.short_src << ":" << info.currentline << "\n";
    }
}, Lua::MaskLine);

lua.diagnostics.registerDebugHook(nullptr, 0);   // remove it
```

`DebugInfo` has the fields of Lua's
[`lua_Debug`](https://www.lua.org/manual/5.5/manual.html#lua_Debug), all
filled in; `name` is null where Lua knows none. Its pointers are valid only
during the hook. There is one hook per VM, and only the `State` that created
the VM can set it. A hook slows down every script, a line or count hook most.

## Traceback support (opt-in)

By default a failed call reports only Lua's error message. For embedding
scenarios that want to show *where* a script failed — a script editor, a
game-engine console — enable traceback support:

```c++
lua.diagnostics.setTracebackEnabled(true);
```

From then on, every protected call LuaEmbed makes (`loadAndExecuteScript`,
`executeScript`, `executeFunction` and friends) runs a `luaL_traceback`
message handler, and `LuaError::message` carries the call stack **alongside**
the error text — captured out-of-band, not glued into the message string:

<!-- snippet-prelude
extern Lua::LuaMessage msg;
-->
```c++
msg.raw();       // "[string "..."]:3: attempt to index a nil value ..."
msg.text();      // error text only — no prefix
msg.traceback(); // std::optional<Lua::Traceback> — the stack block:
                 //   stack traceback:
                 //           [string "..."]:3: in global 'update_player'
                 //           [string "..."]:7: in global 'on_frame'
                 //           [string "..."]:10: in main chunk
msg.full();      // message + traceback in one printable string
                 // (also LuaException::what() and the StreamLogger output)
```

Because the stack travels separately, `raw()`/`text()`/`source()`/`line()`
behave exactly as with the opt-in disabled, and error text that happens to
contain the phrase `stack traceback:` cannot be mistaken for one.

`Traceback` exposes the block verbatim via `text()`, or parsed via
`asList()` — one `Frame` per stack level, ready for a clickable stack
panel:

<!-- snippet-prelude
extern Lua::LuaError err;
struct StackPanel { template <typename... A> void addRow(A&&...) {} };
extern StackPanel stackPanel;
-->
```c++
if (auto tb = err.message.traceback()) {
    for (const auto& frame : tb->asList()) {
        // frame.raw    "scripts/main.lua:3: in global 'update_player'"
        // frame.source "scripts/main.lua"   ("[C]" for C frames)
        // frame.line   std::optional<int>   (nullopt for C frames)
        // frame.what   "global 'update_player'", "main chunk", ...
        stackPanel.addRow(frame.raw, frame.source, frame.line);
    }
}
```

Parsing is best-effort in the same spirit as the prefix accessors: lines
that don't match a known frame shape (Lua's `(...tail calls...)` or
`(skipping N levels)`) are kept as frames with only `raw` filled, so no
line is ever lost. Load scripts from a `Lua::File` and the frames
reference the real file path — jump-to-line works out of the box.

See [`examples/traceback/`](../examples/traceback/) for a complete
"editor console" example.

### Details worth knowing

- The flag is per-VM and shared by all wrappers, like the logger/handler
  slots. Default off; there is no cost when disabled.
- **The opt-in is purely additive.** The error object itself is passed
  through untouched and stringifies exactly as in the disabled path
  (length-aware, `__tostring`-honoring) — a plain table stays
  `table: 0x...`, custom `__tostring` messages stay verbatim, embedded
  NULs survive. Only `traceback()` gains a value.
- **Load errors never carry a traceback** — the chunk never ran, so there
  is no call stack. The message stays `file.lua:12: unexpected symbol...`
  and `traceback()` returns `nullopt`.
- **Memory errors** (`Status::MemoryError`): Lua does not invoke message
  handlers on `LUA_ERRMEM`, so those stay bare by design; the same holds
  in the (OOM-adjacent) corner where the Lua stack cannot grow by the
  handler's slots — the call degrades to a plain `pcall` instead of
  panicking.
- An error raised *inside* the message handler surfaces as
  `Status::MsgHandlerError` (`LUA_ERRERR`), reported through the same
  logger/handler pipeline. If the traceback cannot be copied (out of
  memory), the error is reported without one.
