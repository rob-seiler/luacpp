#include <LuaRef.hpp>
#include <lua/lua.hpp>

#include <detail/StateRegistry.hpp>
#include <luaembed_fastpath.h>

#include <cstring>
#include <stdexcept>

namespace Lua {

namespace {

static_assert(LUA_REFNIL == -1, "LuaRef::m_ref defaults to LUA_REFNIL");

detail::StateContext& contextOf(lua_State* state) {
	detail::StateContext* ctx = detail::StateRegistry::find(state);
	if (ctx == nullptr) {
		throw std::logic_error("luaembed: LuaRef needs a VM wrapped by a Lua::State");
	}
	return *ctx;
}

// The token LuaRefs watch: created on the first ref, destroyed with the
// context (after lua_close for a VM luaembed owns, so a ref released by a
// finalizer during the close still unrefs).
const std::shared_ptr<void>& livenessToken(detail::StateContext& ctx) {
	if (!ctx.refToken) ctx.refToken = std::make_shared<char>();
	return ctx.refToken;
}

void reserve(lua_State* state, int slots) {
	// lua_checkstack, not luaL_checkstack: there may be no protected frame.
	if (!lua_checkstack(state, slots)) {
		throw std::runtime_error("luaembed: LuaRef: Lua stack overflow");
	}
}

[[noreturn]] void throwVmGone() {
	throw std::logic_error("luaembed: LuaRef used after its Lua::State was destroyed");
}

} // namespace

LuaRef LuaRef::fromStack(lua_State* state, int index) {
	detail::StateContext& ctx = contextOf(state);
	index = lua_absindex(state, index);
	reserve(state, 2);
	LuaRef ref;
	ref.m_alive = livenessToken(ctx);
	ref.m_registry = lua_topointer(state, LUA_REGISTRYINDEX);
	ref.m_main = ctx.state; // the main thread
	lua_pushvalue(state, index); // nil for an index past the top
	ref.m_ref = luaL_ref(state, LUA_REGISTRYINDEX); // pops; LUA_REFNIL for nil
	return ref;
}

LuaRef::LuaRef(const LuaRef& other)
	: m_main(other.m_main), m_registry(other.m_registry), m_alive(other.m_alive) {
	if (m_main == nullptr || m_alive.expired() || other.m_ref == LUA_REFNIL) return;
	reserve(m_main, 1);
	lua_rawgeti(m_main, LUA_REGISTRYINDEX, other.m_ref);
	m_ref = luaL_ref(m_main, LUA_REGISTRYINDEX);
}

LuaRef::LuaRef(LuaRef&& other) noexcept
	: m_main(other.m_main), m_registry(other.m_registry), m_ref(other.m_ref),
	  m_alive(std::move(other.m_alive)) {
	other.m_main = nullptr;
	other.m_registry = nullptr;
	other.m_ref = LUA_REFNIL;
}

LuaRef& LuaRef::operator=(const LuaRef& other) {
	if (this != &other) *this = LuaRef(other);
	return *this;
}

LuaRef& LuaRef::operator=(LuaRef&& other) noexcept {
	if (this != &other) {
		release();
		m_main = other.m_main;
		m_registry = other.m_registry;
		m_ref = other.m_ref;
		m_alive = std::move(other.m_alive);
		other.m_main = nullptr;
		other.m_registry = nullptr;
		other.m_ref = LUA_REFNIL;
	}
	return *this;
}

LuaRef::~LuaRef() {
	release();
}

void LuaRef::reset() noexcept {
	release();
}

void LuaRef::release() noexcept {
	// luaL_unref pushes one value and allocates nothing (the slot exists).
	if (m_main != nullptr && m_ref != LUA_REFNIL && !m_alive.expired() &&
	    lua_checkstack(m_main, 1)) {
		luaL_unref(m_main, LUA_REGISTRYINDEX, m_ref);
	}
	m_main = nullptr;
	m_registry = nullptr;
	m_ref = LUA_REFNIL;
	m_alive.reset();
}

bool LuaRef::belongsTo(lua_State* state) const noexcept {
	return m_main != nullptr && !m_alive.expired() &&
	       lua_topointer(state, LUA_REGISTRYINDEX) == m_registry;
}

void LuaRef::push(lua_State* state) const {
	if (m_main == nullptr) {
		lua_pushnil(state);
		return;
	}
	if (m_alive.expired()) throwVmGone();
	if (lua_topointer(state, LUA_REGISTRYINDEX) != m_registry) {
		throw std::logic_error("luaembed: LuaRef used with a lua_State of another VM");
	}
	lua_rawgeti(state, LUA_REGISTRYINDEX, m_ref); // nil for LUA_REFNIL
}

lua_State* LuaRef::mainThread() const {
	if (m_main == nullptr) throw std::logic_error("luaembed: LuaRef is empty");
	if (m_alive.expired()) throwVmGone();
	return m_main;
}

lua_State* LuaRef::pushValue() const {
	if (m_alive.expired()) throwVmGone();
	reserve(m_main, 3); // value, and for field access a key and the result
	lua_rawgeti(m_main, LUA_REGISTRYINDEX, m_ref);
	return m_main;
}

lua_State* LuaRef::pushTable() const {
	if (m_main == nullptr) throw TypeMismatchException(Type::Table, Type::Nil, "LuaRef");
	lua_State* state = pushValue();
	const int type = lua_type(state, -1);
	if (type != LUA_TTABLE) {
		lua_pop(state, 1);
		throw TypeMismatchException(Type::Table, static_cast<Type>(type), "LuaRef");
	}
	return state;
}

lua_State* detail::LuaRefAccess::stateOf(const LuaRef& ref) {
	if (ref.m_main == nullptr) return nullptr;
	if (ref.m_alive.expired()) throwVmGone();
	return ref.m_main;
}

int detail::LuaRefAccess::registryIndex(const LuaRef& ref) noexcept {
	return ref.m_ref;
}

LuaRef LuaRef::refTop() const {
	reserve(m_main, 2);
	LuaRef ref;
	ref.m_main = m_main;
	ref.m_registry = m_registry;
	ref.m_alive = m_alive;
	lua_pushvalue(m_main, -1);
	ref.m_ref = luaL_ref(m_main, LUA_REGISTRYINDEX); // pops; LUA_REFNIL for nil
	return ref;
}

lua_State* LuaRef::pushStringField(const char* key) const {
	if (m_main != nullptr && key != nullptr) {
		if (m_alive.expired()) throwVmGone();
		reserve(m_main, 3); // the field, and for field() its ref (see pushValue)
		if (luaembed_rawgetreffield(m_main, m_ref, key) != LUA_TNONE) return m_main;
	}
	// Not a table (or no key): the API path, which reports it.
	lua_State* state = pushTable();
	StackGuard guard(state);
	Stack<const char*>::push(state, key);
	rawGetAndRemoveTable(state);
	guard.release();
	return state;
}

void LuaRef::rawGetAndRemoveTable(lua_State* state) {
	lua_rawget(state, -2);
	lua_remove(state, -2);
}

bool LuaRef::setMetatable(const char* name) const {
	lua_State* state = pushTable();
	StackGuard guard(state); // pops the table (and a missing metatable's nil)
	if (luaL_getmetatable(state, name) != LUA_TTABLE) return false;
	lua_setmetatable(state, -2);
	return true;
}

void LuaRef::setEnvironment(const LuaRef& env) const {
	if (m_main == nullptr) throw std::logic_error("luaembed: setEnvironment: the LuaRef is empty");
	lua_State* state = pushValue();
	StackGuard guard(state); // pops the function (and _ENV's value) on every exit
	const char* upvalue = lua_type(state, -1) == LUA_TFUNCTION && !lua_iscfunction(state, -1)
	                          ? lua_getupvalue(state, -1, 1)
	                          : nullptr;
	if (upvalue == nullptr || std::strcmp(upvalue, "_ENV") != 0) {
		throw std::logic_error(
		    "luaembed: setEnvironment: not a Lua function whose first upvalue is _ENV");
	}
	lua_pop(state, 1);   // the old _ENV value
	env.push(state);     // throws for another VM or a dead one
	lua_setupvalue(state, -2, 1);
}

Type LuaRef::type() const {
	if (m_main == nullptr) return Type::Nil;
	lua_State* state = pushValue();
	const int type = lua_type(state, -1);
	lua_pop(state, 1);
	return static_cast<Type>(type);
}

bool operator==(const LuaRef& a, const LuaRef& b) {
	if (a.m_main == nullptr || b.m_main == nullptr) return a.isNil() && b.isNil();
	if (a.m_registry != b.m_registry) return false;
	lua_State* state = a.pushValue();
	StackGuard guard(state);
	b.push(state);
	return lua_rawequal(state, -1, -2) != 0;
}

} // namespace Lua
