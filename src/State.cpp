#include <State.hpp>
#include <lua/lua.hpp>
#include <luaembed_fastpath.h>

#include "Limits.hpp"
#include "LuaCompat.hpp"
#include <detail/CallGuard.hpp>

#include <algorithm> //std::max
#include <cassert>
#include <cstddef>
#include <cstring>   //std::strlen
#include <stdexcept> //std::logic_error
#include <string>
#include <limits>    //std::numeric_limits
#include <utility>   //std::exchange

namespace {
// Lua's stack limit (ldo.c; luaconf.h may override it).
#if defined(LUAI_MAXSTACK)
constexpr std::size_t kMaxStackSlots = LUAI_MAXSTACK;
#else
constexpr std::size_t kMaxStackSlots = 1000000;
#endif

#if LUAEMBED_HAS_EXTERNAL_STRINGS
// Detects whether s.data() points into the std::string object itself (Short
// String Optimization). Portable across libstdc++, libc++ and MSVC. uintptr_t
// conversion sidesteps the UB of comparing pointers from different objects.
bool hasInlineStorage(const std::string& s) {
	const auto data  = reinterpret_cast<std::uintptr_t>(s.data());
	const auto begin = reinterpret_cast<std::uintptr_t>(&s);
	return data >= begin && data < begin + sizeof(std::string);
}
#endif

// Statuses for which Lua left an error object on the top of the stack.
// Everything else (Ok, Yield, and the synthetic luaembed-side codes with
// negative values) carries its message inline and must NOT trigger a
// stack pop — luaL_tolstring on whatever happens to be at -1 would
// stringify a bogus value (or push nil on an empty stack).
bool hasStackError(Lua::LuaError::Status s) {
	using S = Lua::LuaError::Status;
	switch (s) {
		case S::RuntimeError:
		case S::SyntaxError:
		case S::MemoryError:
		case S::MsgHandlerError:
		case S::FileError:
		case S::Interrupted:     // luaembed-detected, but Lua raised the error
		case S::BudgetExceeded:
			return true;
		default:
			return false;
	}
}

// pcall message handler. Captures the traceback out-of-band into the
// per-VM context (upvalue 1) and returns the error object UNTOUCHED —
// unlike lua.c's msghandler, which concatenates message and traceback
// into one string. Keeping them apart means the error object stringifies
// identically with and without the opt-in (length-aware, __tostring-
// honoring, via popErrorFromStack) and no message can fake a traceback.
int tracebackHandler(lua_State* L) {
	auto* ctx = static_cast<Lua::detail::StateContext*>(
	    lua_touserdata(L, lua_upvalueindex(1)));
	luaL_traceback(L, L, nullptr, 1); // level 1: the function that raised
	size_t len = 0;
	const char* tb = lua_tolstring(L, -1, &len);
	// A C++ exception must not cross Lua (it would become status -1 and
	// leak the error object): without memory for the copy, drop the trace.
	// Plain C++ in the try, so no Lua error can be caught here.
	try {
		if (tb != nullptr) ctx->pendingTraceback.assign(tb, len);
	} catch (...) {
		ctx->pendingTraceback.clear();
	}
	lua_pop(L, 1);
	return 1; // the original error object (stack slot 1)
}
} // namespace

namespace Lua {

State::State(Library libraries, const Policy& policy)
: m_state(detail::StateRegistry::newVM()),
  m_context(detail::StateRegistry::acquire(m_state, m_isMain)),
  m_registry(m_state)
{
	initOwned(libraries, policy);
}

State::State(Library libraries, Allocator allocator, void* allocatorData, const Policy& policy)
: m_state(detail::StateRegistry::newVM(allocator, allocatorData)),
  m_context(detail::StateRegistry::acquire(m_state, m_isMain)),
  m_registry(m_state)
{
	initOwned(libraries, policy);
}

void State::initOwned(Library libraries, const Policy& policy) {
	m_context->binaryChunks = policy.binaryChunks;
	m_context->restrictedBaseLibrary = policy.restrictedBaseLibrary;
	m_context->refuseFinalizers = policy.refuseFinalizers;
	// Manual release on body-throw: ~State doesn't run when a ctor body
	// throws and m_context has no RAII handle.
	try {
		m_context->excludedFunctions = policy.excludedFunctions;
		detail::librariesWithExclusions(m_context); // reject unknown names up front
		detail::trackMemory(m_context); // memoryUsed / setMemoryLimit
		openLibrary(libraries);
	} catch (...) {
		detail::StateRegistry::release(m_context);
		throw;
	}
}

State::State(lua_State* state)
: m_state(state),
  m_context(detail::StateRegistry::acquire(m_state, m_isMain)),
  m_registry(m_state)
{
	// No body try/catch: m_registry wraps LUA_REGISTRYINDEX, always a table,
	// so its ctor can't throw on a sane lua_State.
}

State::State(detail::StateContext* ctx, lua_State* state)
: m_state(state),
  m_context(detail::StateRegistry::retain(ctx)),
  m_registry(m_state)
{
	// m_isMain stays default-false — this overload is the borrowed-view
	// path used by Lua trampolines.
}

LuaError State::popErrorFromStack(LuaError::Category category, LuaError::Status status) {
	LuaError err{category, status, {}};

	// Lua guarantees exactly one error object on the stack top after a failed
	// luaL_loadstring / lua_pcall — we must consume it on every path, even
	// when it's not a string (e.g. `error({...})` propagates a table).
	// StackGuard restores the top below it, whatever is pushed meanwhile.
	StackGuard guard(m_state);
	std::string text;
	if (lua_type(m_state, -1) == LUA_TSTRING) {
		size_t len = 0;
		const char* s = lua_tolstring(m_state, -1, &len);
		text.assign(s, len);
	} else {
		// luaL_tolstring honors __tostring, so custom error objects surface a
		// useful message; it runs script code that may raise, and the call
		// has already returned: stringify under a pcall of its own, with the
		// limits enforced (an endless __tostring would hang the host).
		lua_pushcfunction(m_state, [](lua_State* L) -> int {
			luaL_tolstring(L, 1, nullptr);
			return 1;
		});
		lua_pushvalue(m_state, -2);
		int rc = LUA_OK;
		{
			detail::ProtectedCall call(m_context, m_state);
			rc = call.finish(lua_pcall(m_state, 1, 1, 0));
		}
		if (rc == LUA_OK && lua_type(m_state, -1) == LUA_TSTRING) {
			size_t len = 0;
			const char* s = lua_tolstring(m_state, -1, &len);
			text.assign(s, len);
		} else {
			// As lua.c's message handler does for an object it cannot print.
			text = std::string("(error object is a ") + luaL_typename(m_state, -2) + " value)";
		}
	}
	// Consume-and-clear unconditionally: the msgh only fills the slot for
	// the failed call this pop belongs to, and clearing keeps a Load error
	// (which never runs the msgh) from inheriting an older call's trace.
	err.message = LuaMessage(std::move(text),
	                         std::exchange(m_context->pendingTraceback, std::string{}));
	return err;
}

void State::reportError(LuaError err) {
	if (m_context->policy.logger)  m_context->policy.logger->log(err);
	if (m_context->policy.handler) (*m_context->policy.handler)(err);
}

LuaError::Status State::reportStatus(LuaError::Category category, int rawStatus) {
	return reportStatus(category, static_cast<LuaError::Status>(rawStatus));
}

LuaError::Status State::reportStatus(LuaError::Category category, LuaError::Status status) {
	if (hasStackError(status)) {
		reportError(popErrorFromStack(category, status));
	} else {
		// Ok / Yield / synthetic (negative) statuses carry no stack object.
		// Callers with a synthetic failure must build the LuaError themselves
		// and route it through reportError() — not through this helper.
		assert((status == LuaError::Status::Ok ||
		        status == LuaError::Status::Yield) &&
		       "reportStatus: synthetic status routed through stack-popping path");
	}
	return status;
}

LuaError::Status State::reportLoadStatus(LuaError::Status status) {
	if (status == LuaError::Status::InvalidKey) {
		reportError(LuaError{LuaError::Category::Load, status,
		                     "loadScript: invalid registry key (nil, NaN or an unsupported type)"});
		return status;
	}
	return reportStatus(LuaError::Category::Load, status);
}

void State::requireOwnedState(const char* api) const {
	if (m_isMain) return;
	throw std::logic_error(
		std::string(api) +
		" requires the main State for this lua_State — the wrapper that "
		"first registered the context. Subsequent wrappers around the same "
		"VM share its state but cannot register per-instance callbacks.");
}

State::~State() {
	// Tear down any debug hook with the main wrapper that registered it —
	// the lambda may capture references whose lifetime is tied to its scope.
	if (m_isMain) {
		m_context->debugHook = {};
		m_context->debugMask = 0;
		detail::applyHook(m_context); // keeps an instruction budget's hook
		// Another wrapper keeps the VM running: registerMethod closures must
		// not reach m_callbacks once it is gone. When this is the last wrapper
		// the VM closes inside release() below, while m_callbacks still lives.
		if (m_context->refCount > 1) m_context->methodsDetached = true;
	}
	detail::StateRegistry::release(m_context);
}

#if LUAEMBED_HAS_EXTERNAL_STRINGS
void State::pushExternalString(const std::string& s) {
	if (hasInlineStorage(s)) {
		// SBO: bytes live inside the std::string object. Referencing them
		// externally would tie Lua to the object's address — not safe. Have
		// Lua make its own copy; the cost is tiny (a handful of bytes).
		Basics::pushString(m_state, s.data(), s.size());
	} else {
		// Heap buffer: address is stable regardless of where the std::string
		// header lives. Safe to reference without copying.
		Basics::pushExternalString(m_state, s.data(), s.size(), nullptr, nullptr);
	}
}

void State::transferStringOwnership(std::string s) {
	// Pre-condition: caller previously pushed this string via pushExternalString.
	// Whether that push went the SBO-copy path or the external-reference path is
	// re-derived here from the same SBO check, so the two stay in sync.
	if (hasInlineStorage(s)) {
		// Lua already owns its own copy from the push. Nothing to anchor.
		return;
	}
	// Long string: swap the heap buffer into a heap-allocated std::string holder.
	// std::string swap on two long strings is a pointer swap — the buffer Lua
	// references does not move. Then hand the holder to anchorOwned, which
	// takes responsibility for either anchoring it in the registry or freeing
	// it if Lua throws partway through.
	auto* holder = new std::string;
	holder->swap(s);
	anchorOwned(holder, &State::deleteTyped<std::string>);
}
#endif

void State::anchorOwned(void* ptr, void (*deleter)(void*)) {
	// Local scope guard: owns ptr until ownership is committed to Lua's GC.
	// If any Lua call below throws before the commit point, the guard's
	// destructor runs and frees ptr. After the commit point (lua_setmetatable
	// installs __gc), we release the guard so Lua's GC is the sole owner.
	struct Guard {
		void* ptr;
		void (*deleter)(void*);
		~Guard() { if (ptr) deleter(ptr); }
	} guard{ptr, deleter};

	void** slot = static_cast<void**>(lua_newuserdatauv(m_state, sizeof(void*), 0));
	*slot = ptr;

	lua_createtable(m_state, 0, 1);
	// The __gc closure carries the deleter as its single upvalue (lightuserdata
	// holding a void(*)(void*)). Push order and the upvalueindex(1) read below
	// must stay in sync — if you add upvalues here, fix the index in the lambda.
	lua_pushlightuserdata(m_state, reinterpret_cast<void*>(deleter));
	lua_pushcclosure(m_state, [](lua_State* L) -> int {
		// Only as a finalizer (a script can reach this closure through
		// debug.getregistry and call it, or install it as another value's
		// __gc): then the argument is the anchor whose metatable holds it, as
		// long as it is a userdata of the anchor's size. Idempotent besides.
		if (!detail::calledAsFinalizer(L) || lua_type(L, 1) != LUA_TUSERDATA ||
		    lua_rawlen(L, 1) != sizeof(void*)) {
			return 0;
		}
		void** s = static_cast<void**>(lua_touserdata(L, 1));
		if (*s == nullptr) return 0;
		auto del = reinterpret_cast<void(*)(void*)>(
			lua_touserdata(L, lua_upvalueindex(1)));
		del(std::exchange(*s, nullptr));
		return 0;
	}, 1);
	lua_setfield(m_state, -2, "__gc");
	lua_setmetatable(m_state, -2);
	// Commit: Lua's GC now owns ptr via __gc. Even if luaL_ref throws below,
	// the userdata is unreferenced after stack unwinding and Lua will collect
	// it, running our deleter exactly once. Releasing the guard here ensures
	// we don't double-free.
	guard.ptr = nullptr;

	luaL_ref(m_state, LUA_REGISTRYINDEX);
}

void State::openLibrary(Library library) {
	detail::openSelectedLibs(m_state, static_cast<int>(library), 0);
	if (library & LibBase) detail::applyBasePolicy(m_state, m_context);
	if (!m_context->excludedFunctions.empty()) detail::applyExclusions(m_state, m_context, library);
}

void State::preloadLibrary(Library library) {
	// A preloaded base library would be opened by require("_G") without the
	// policy (dofile, loadfile, binary load, setmetatable with __gc back), so
	// a restrictive policy leaves it out.
	if (m_context->restrictedBaseLibrary || !m_context->binaryChunks || m_context->refuseFinalizers)
		library &= ~LibBase;
	// Likewise a library with excluded functions: require would open it whole.
	library &= ~detail::librariesWithExclusions(m_context);
	detail::openSelectedLibs(m_state, 0, static_cast<int>(library));
}

void State::addModuleSearchPath(const std::string& pattern, bool forNativeModule) {
	if (Basics::pushGlobal(m_state, "package") != Type::Table) {
		lua_pop(m_state, 1);
		return; // LibPackage not loaded — no package table to extend
	}
	DefaultStackGuard packageGuard(m_state); // pops the package table on every exit path

	const char* fieldName = forNativeModule ? "cpath" : "path";

	std::string combined;
	{
		lua_pushstring(m_state, fieldName);
		lua_rawget(m_state, -2);              // push current path/cpath (raw: no script metamethods)
		DefaultStackGuard pathGuard(m_state); // pops it even if the string ops below throw bad_alloc
		size_t currentLen = 0;
		const char* current = lua_tolstring(m_state, -1, &currentLen);

		combined.reserve(pattern.size() + 1 + currentLen);
		combined.append(pattern);
		if (current && currentLen > 0) {
			combined.push_back(';');
			combined.append(current, currentLen);
		}
	} // pathGuard pops the old path here; `current` is no longer referenced

	lua_pushstring(m_state, fieldName);
	lua_pushlstring(m_state, combined.data(), combined.size());
	lua_rawset(m_state, -3);
}

void State::registerNativeFunction(const char* name, NativeFunction func, int numUpValues) {
	lua_pushcclosure(m_state, func, numUpValues);
	Basics::setGlobal(m_state, name);
}

void State::registerMethod(const char* name, Method method) {
	// Owner-only: dispatchMethod captures `this`, m_callbacks is per-State.
	requireOwnedState("registerMethod");
	if (!m_context->ownsVM) {
		// A borrowed VM outlives this State and its context: the function
		// would stay in the VM with nothing behind it.
		throw std::logic_error(
			"registerMethod: this State only borrows its VM (it wraps a coroutine of a VM "
			"luaembed did not create); the callback would die with the State while the VM "
			"keeps the function. Use registerNativeFunction instead.");
	}
	m_callbacks.push_back(std::move(method));
	// Upvalue 3, the context, lives as long as the VM can run the closure and
	// tells dispatchMethod whether upvalue 2 is still alive.
	Basics::pushInteger(m_state, static_cast<lua_Integer>(m_callbacks.size() - 1));
	lua_pushlightuserdata(m_state, this);
	lua_pushlightuserdata(m_state, m_context);
	registerNativeFunction(name, dispatchMethod, 3);
}

void State::installDebugHook(DebugHook hook, int mask, int count) {
	// Owner-only so the hook's tied to a clear lifetime — ~main tears it
	// down before any captured references can dangle.
	requireOwnedState("diagnostics.registerDebugHook");
	m_context->debugHook = std::move(hook);
	m_context->debugMask = m_context->debugHook ? mask : 0;
	m_context->debugCount = count;
	m_context->debugCountLeft = count;
	// One VM hook serves the user hook, instruction budget and interrupt.
	detail::applyHook(m_context);
}

void State::overrideLuaFunction(const char* name, NativeFunction func) {
	// The globals table itself, not the global "_G" (a script may replace
	// it), written raw like every global (Basics::setGlobal).
	lua_pushcclosure(m_state, func, 0);
	Basics::setGlobal(m_state, name);
}

LuaError::Status State::loadAndExecuteScript(const char* code) {
	// Split load/exec explicitly (instead of luaL_dostring) so that load
	// failures and runtime failures land in distinct LuaError categories.
	const auto loadRc = reportStatus(LuaError::Category::Load, Registry::loadString(m_state, code));
	if (loadRc != LuaError::Status::Ok) return loadRc;
	return finishCall(callFunction(0, LUA_MULTRET));
}

LuaError::Status State::loadAndExecuteScript(const File& path) {
	// Share Registry::loadFile so path-encoding handling (notably non-ASCII
	// paths on Windows) lives in exactly one place. We do NOT use luaL_dofile
	// because that macro expands to (load || pcall), collapsing every non-zero
	// status to 1 — preserving LUA_ERRFILE / LUA_ERRSYNTAX / LUA_ERRRUN is the
	// entire point of the file-loading overload.
	const auto loadRc = reportStatus(LuaError::Category::Load, Registry::loadFile(m_state, path));
	if (loadRc != LuaError::Status::Ok) return loadRc;
	return finishCall(callFunction(0, LUA_MULTRET));
}

std::optional<LuaRef> State::load(const char* code, const char* chunkName, const char* mode) {
	const auto rc = Registry::loadString(m_state, code, chunkName, mode);
	if (reportStatus(LuaError::Category::Load, rc) != LuaError::Status::Ok) return std::nullopt;
	StackGuard guard(m_state); // pops the chunk, also when fromStack throws
	return LuaRef::fromStack(m_state, -1);
}

std::optional<LuaRef> State::load(const std::string& code, const char* chunkName, const char* mode) {
	// By length, not strlen: a binary chunk (string.dump) holds NUL bytes.
	const auto rc = static_cast<LuaError::Status>(luaL_loadbufferx(
		m_state, code.data(), code.size(), chunkName != nullptr ? chunkName : code.c_str(),
		detail::chunkMode(m_state, mode)));
	if (reportStatus(LuaError::Category::Load, rc) != LuaError::Status::Ok) return std::nullopt;
	StackGuard guard(m_state); // pops the chunk, also when fromStack throws
	return LuaRef::fromStack(m_state, -1);
}

std::optional<LuaRef> State::load(const File& path) {
	if (reportStatus(LuaError::Category::Load, Registry::loadFile(m_state, path)) != LuaError::Status::Ok) {
		return std::nullopt;
	}
	StackGuard guard(m_state);
	return LuaRef::fromStack(m_state, -1);
}

void State::collectGarbage() {
	lua_gc(m_state, LUA_GCCOLLECT);
}

bool State::collectGarbageStep(int kilobytes) {
	return lua_gc(m_state, LUA_GCSTEP, kilobytes) != 0;
}

LuaRef State::newTable(int arraySize, int fieldCount) {
	if (!lua_checkstack(m_state, 1)) throw std::runtime_error("luaembed: newTable: Lua stack overflow");
	lua_createtable(m_state, arraySize, fieldCount);
	StackGuard guard(m_state); // pops the table, also when fromStack throws
	return LuaRef::fromStack(m_state, -1);
}

Type State::getType(int index) const {
	return static_cast<Type>(lua_type(m_state, index));
}

Type State::pushGlobalToStack(const char* name) {
	return Basics::pushGlobal(m_state, name);
}

void State::setGlobalFromStack(const char* name) {
	Basics::setGlobal(m_state, name);
}

int State::getStackSize() const {
	return lua_gettop(m_state);
}

void State::createTable(const char* name, TableFunction workOnTable) {
	lua_newtable(m_state);
	DefaultStackGuard guard(m_state);  // pops the partial table if workOnTable throws
	Table table(m_state, -1);   // the table is on top of the stack
	workOnTable(table);
	guard.release();            // succeeded — commit
	if (name != nullptr) {
		Basics::setGlobal(m_state, name); // consumes the table
	}
	// else: leave the table on the stack as the caller's return value
}

void State::createMetaTable(const char* name, TableFunction workOnTable) {
	luaL_newmetatable(m_state, name);
	DefaultStackGuard guard(m_state);  // always pops the metatable; also on throw
	Table table(m_state, -1); // the table is on top of the stack
	workOnTable(table);
}

bool State::assignMetaTable(const char* name) {
	const bool found = (luaL_getmetatable(m_state, name) == LUA_TTABLE);
	DefaultStackGuard guard(m_state); // governs the value luaL_getmetatable pushed
	if (found) {
		//stack assumption:
		//-1: metatable
		//-2: userdata to assign the metatable to
		lua_setmetatable(m_state, -2); // consumes the metatable
		guard.release();
		return true;
	}
	return false; // guard pops the nil — fixes a previous leak on this path
}

int State::dispatchMethod(lua_State* state) {
	const int32_t index = static_cast<int32_t>(lua_tointeger(state, lua_upvalueindex(1)));
	const auto* ctx = static_cast<const detail::StateContext*>(lua_touserdata(state, lua_upvalueindex(3)));
	if (ctx->methodsDetached)
		return luaL_error(state, "this function is no longer available (its host has released it)");
	State* luaState = static_cast<State*>(lua_touserdata(state, lua_upvalueindex(2)));
	// registerMethod callbacks are bound C++ like any other: a std::exception
	// becomes a Lua error (detail/CallGuard.hpp).
	if (state == luaState->m_state) {
		return detail::callCatching(state, [&]() -> int { return luaState->m_callbacks[index](*luaState); });
	}
	// Called from a coroutine: the arguments are on its stack, not the main
	// thread's, so the callback gets a view of the calling thread.
	State caller(luaState->m_context, state);
	return detail::callCatching(state, [&]() -> int { return luaState->m_callbacks[index](caller); });
}

bool State::loadFunction(const detail::CString& funcName) {
	// Raw lookup (no __index on _G) in one call: this runs on every host call.
	if (luaembed_rawgetglobal(m_state, funcName.get()) == LUA_TFUNCTION) {
		return true; // function left on the stack for the caller to invoke
	}
	lua_pop(m_state, 1); // not a function — don't leak the pushed value
	return false;
}

std::string State::readFailureReason(int slot, NativeFunction describer) {
	// Cold path: rerun the read as Stack<T>::get, protected, for the message
	// a bound function would get for the same value ("number expected, got nil").
	slot = lua_absindex(m_state, slot);
	std::string reason = std::string("unexpected ") + luaL_typename(m_state, slot);
	if (lua_checkstack(m_state, 2)) {
		lua_pushcfunction(m_state, describer);
		lua_pushvalue(m_state, slot);
		if (lua_pcall(m_state, 1, 0, 0) != LUA_OK) {
			if (const char* message = lua_tostring(m_state, -1)) reason = message;
			lua_pop(m_state, 1);
		}
	}
	return reason;
}

LuaError State::resultTypeMismatch(const char* api, const detail::CString* name, int position,
                                   int depth, NativeFunction describer) {
	const std::string reason = readFailureReason(lua_absindex(m_state, -depth), describer);
	const std::string callee = name != nullptr ? "'" + std::string(name->view()) + "'" : "reference";
	return LuaError{LuaError::Category::Runtime, LuaError::Status::ResultTypeMismatch,
	                std::string(api) + ": " + callee + ": result " + std::to_string(position) +
	                    ": " + reason};
}

void State::reportResultMismatch(const char* api, const detail::CString* name,
                                 NativeFunction describer) {
	LuaError error = resultTypeMismatch(api, name, 1, 1, describer);
	lua_pop(m_state, 1); // before the report: a throwing handler leaves the stack clean
	reportError(std::move(error));
}

bool State::hasCallStackRoom(std::size_t numArgs, int numResults) {
	// A host call only has the stack Lua left it (LUA_MINSTACK on a fresh VM)
	// and the API does not check pushes: reserve the function slot, every
	// argument and the fixed results up front, plus LUA_MINSTACK so pushing
	// one composite argument keeps the headroom it had before. lua_checkstack,
	// not luaL_checkstack: we are outside any protected frame.
	// A request past LUAI_MAXSTACK is refused up front: a failing
	// lua_checkstack leaves the stack at its error size until the next GC.
	const std::size_t results = numResults > 0 ? static_cast<std::size_t>(numResults) : 0;
	const std::size_t needed = std::max(numArgs, results) + 1 + LUA_MINSTACK;
	return numArgs <= kMaxStackSlots && needed <= kMaxStackSlots &&
	       lua_checkstack(m_state, static_cast<int>(needed));
}

LuaError::Status State::reportCallStackOverflow(const char* api, std::string_view callee,
                                                std::size_t numArgs, int numResults) {
	const std::size_t results = numResults > 0 ? static_cast<std::size_t>(numResults) : 0;
	reportError(LuaError{
	    LuaError::Category::Runtime, LuaError::Status::StackOverflow,
	    std::string(api) + ": " + std::string(callee) + ": Lua stack cannot hold " +
	    std::to_string(numArgs) + " arguments and " + std::to_string(results) + " results"});
	return LuaError::Status::StackOverflow;
}

LuaError::Status State::prepareCall(const char* api, const detail::CString& name,
                                    std::size_t numArgs, int numResults) {
	if (!hasCallStackRoom(numArgs, numResults)) {
		return reportCallStackOverflow(api, "'" + std::string(name.view()) + "'", numArgs, numResults);
	}
	if (!loadFunction(name)) {
		// loadFunction already popped the non-function value on failure.
		reportError(LuaError{
		    LuaError::Category::Runtime, LuaError::Status::FunctionNotFound,
		    std::string(api) + ": '" + std::string(name.view()) + "' is not a function"});
		return LuaError::Status::FunctionNotFound;
	}
	return LuaError::Status::Ok;
}

LuaError::Status State::prepareCall(const char* api, const LuaRef& fn,
                                    std::size_t numArgs, int numResults) {
	if (!hasCallStackRoom(numArgs, numResults)) {
		return reportCallStackOverflow(api, "reference", numArgs, numResults);
	}
	fn.push(m_state); // throws (nothing pushed) for another VM or a dead one
	const int type = lua_type(m_state, -1);
	if (type != LUA_TFUNCTION) {
		lua_pop(m_state, 1);
		reportError(LuaError{
		    LuaError::Category::Runtime, LuaError::Status::FunctionNotFound,
		    std::string(api) + ": reference is not a function (" +
		    lua_typename(m_state, type) + ")"});
		return LuaError::Status::FunctionNotFound;
	}
	return LuaError::Status::Ok;
}

int State::callFunction(int numArgs, int numResults) {
	// The slot under the function. Read up front only when the traceback
	// handler needs it or the result count is open (LUA_MULTRET); with a
	// fixed count it is derived after the call, on the rare abort path.
	const bool fixedResults = numResults != LUA_MULTRET;
	const int below = (!fixedResults || m_context->tracebackEnabled)
	                      ? lua_gettop(m_state) - numArgs - 1
	                      : 0;
	int rc = LUA_OK;
	int status = LUA_OK;
	// Budget, interrupt and memory limit apply while this is open; it also
	// maps a call they stopped to Interrupted / BudgetExceeded.
	// lua_checkstack, not luaL_checkstack: the luaL variant raises, and we
	// are outside any protected frame here — degrade to a plain pcall
	// instead of risking a panic over the handler's extra slots.
	if (!m_context->tracebackEnabled || !lua_checkstack(m_state, 2)) {
		detail::ProtectedCall call(m_context, m_state);
		rc = lua_pcall(m_state, numArgs, numResults, 0);
		status = call.finish(rc);
	} else {
		m_context->pendingTraceback.clear(); // never carry a stale trace forward
		const int base = below + 1; // the function's slot
		// The handler closure allocates before the pcall protects anything: create
		// it before ProtectedCall, whose memory limit may refuse growth (the host
		// may have pushed usage past it) and would then raise unprotected.
		lua_pushlightuserdata(m_state, m_context);
		lua_pushcclosure(m_state, tracebackHandler, 1);
		lua_insert(m_state, base);
		detail::ProtectedCall call(m_context, m_state);
		rc = lua_pcall(m_state, numArgs, numResults, base);
		lua_remove(m_state, base); // results shift down; an error object stays on top
		status = call.finish(rc);
	}
	if ((rc < LUA_OK || rc > LUA_ERRERR) && status == rc) {
		// A C++ exception escaped a raw native function (registerNativeFunction):
		// Lua's catch(...) has no status for it (-1, or 255 in 5.5) and leaves
		// whatever was on top as the error object. Report it as a runtime error.
		lua_pop(m_state, 1);
		lua_pushliteral(m_state, "C++ exception escaped a native function");
		status = LUA_ERRRUN;
	}
	if (rc == LUA_OK && status != LUA_OK) {
		// Stopped, but a script pcall caught the abort and the call returned:
		// the caller expects one error object in place of the results. Outside
		// any protected call now, so the memory limit does not refuse this.
		lua_settop(m_state, fixedResults ? lua_gettop(m_state) - numResults : below);
		lua_pushstring(m_state, status == static_cast<int>(LuaError::Status::Interrupted)
		                            ? "script interrupted"
		                            : "instruction budget exceeded");
	}
	return status;
}



} // namespace Lua