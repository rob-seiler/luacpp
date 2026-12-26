#include <detail/UserDataRef.hpp>
#include <detail/TypeName.hpp>
#include <detail/CallGuard.hpp>
#include "InheritanceFields.hpp"

#include <lua/lua.hpp>
#include <luaembed_fastpath.h>

#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace Lua {
namespace detail {

bool calledAsFinalizer(lua_State* L) noexcept {
	// Lua flags a finalizer call (CIST_FIN) and lua_getinfo reports it as the
	// metamethod "__gc"; a script calling mt.__gc(x) gets "field"/"local"/...
	// and cannot fake it. A finalizer that runs while a debug hook is active
	// is reported as "hook" instead; a script can only invoke a function as a
	// hook with (event string, line), which the callers' type checks reject.
	lua_Debug ar;
	if (lua_getstack(L, 0, &ar) == 0 || lua_getinfo(L, "n", &ar) == 0) return false;
	if (ar.namewhat == nullptr) return false;
	if (std::strcmp(ar.namewhat, "hook") == 0) return true;
	return std::strcmp(ar.namewhat, "metamethod") == 0 && ar.name != nullptr &&
	       std::strcmp(ar.name, "__gc") == 0;
}

bool hasMetatable(lua_State* L, int index, const char* metatableName) noexcept {
	return luaL_testudata(L, index, metatableName) != nullptr;
}

namespace {

std::string claimEntry(const char* name) { return std::string("luaembed.owner:") + name; }

// The type key that claimed @p name, or nullptr if it is unclaimed.
const void* claimOwner(lua_State* state, const char* name) {
	const void* owner = nullptr;
	if (lua_getfield(state, LUA_REGISTRYINDEX, claimEntry(name).c_str()) == LUA_TLIGHTUSERDATA) {
		owner = lua_touserdata(state, -1);
	}
	lua_pop(state, 1);
	return owner;
}

} // namespace

bool claimMetatableName(lua_State* state, const char* name, const void* key) {
	// Separate registry entry per name; the metatable itself stays untouched.
	const std::string claimName = claimEntry(name);
	bool ok = true;
	if (lua_getfield(state, LUA_REGISTRYINDEX, claimName.c_str()) == LUA_TLIGHTUSERDATA) {
		ok = lua_touserdata(state, -1) == key;
	} else {
		// Identity only: Lua never writes through a light userdata.
		lua_pushlightuserdata(state, const_cast<void*>(key)); // NOLINT(cppcoreguidelines-pro-type-const-cast)
		lua_setfield(state, LUA_REGISTRYINDEX, claimName.c_str());
	}
	lua_pop(state, 1);
	return ok;
}

bool pushMetatable(lua_State* state, const void* key, const char* name) {
	if (lua_rawgetp(state, LUA_REGISTRYINDEX, key) == LUA_TTABLE) return true;
	lua_pop(state, 1);
	if (luaL_getmetatable(state, name) != LUA_TTABLE) return false; // nil pushed
	// A claimed name belongs to one type (anonymous namespaces of different
	// translation units share names): another type must not adopt it.
	const void* owner = claimOwner(state, name);
	if (owner != nullptr && owner != key) {
		lua_pop(state, 1);
		lua_pushnil(state);
		return false;
	}
	lua_pushvalue(state, -1);
	lua_rawsetp(state, LUA_REGISTRYINDEX, key);
	return true;
}

bool assignMetatable(lua_State* state, const void* key, const char* name) {
	if (!pushMetatable(state, key, name)) {
		lua_pop(state, 1);
		return false;
	}
	lua_setmetatable(state, -2);
	return true;
}

void throwNotRegistered(const char* metatableName) {
	std::string name(metatableName);
	if (name.compare(0, MetatableNamePrefix.size(), MetatableNamePrefix) == 0) {
		name.erase(0, MetatableNamePrefix.size());
	}
	throw std::logic_error("luaembed: class '" + name + "' is not registered; call lua.binding.add<" +
	                       name + ">() first");
}

void pushMetatableForNew(lua_State* state, const void* key, const char* name) {
	if (!pushMetatable(state, key, name)) {
		lua_pop(state, 1);
		throwNotRegistered(name);
	}
}

void setArgumentSlots(lua_State* state, int count) {
	const int missing = count - lua_gettop(state);
	if (missing > 0) luaL_checkstack(state, missing + 1, nullptr);
	lua_settop(state, count);
}

void attachPushedMetatable(lua_State* state) noexcept {
	lua_rotate(state, -2, 1); // [userdata, metatable]
	lua_setmetatable(state, -2);
}

void* testUserDataKeyed(lua_State* state, int index, const void* key, const char* name) {
	int decided = 0;
	void* fast = luaembed_testudata(state, index, key, &decided);
	if (decided) return fast;
	void* block = lua_touserdata(state, index);
	if (block == nullptr || !lua_getmetatable(state, index)) return nullptr;
	const bool match = pushMetatable(state, key, name) && lua_rawequal(state, -1, -2);
	lua_pop(state, 2);
	return match ? block : nullptr;
}

bool referenceOwnerAlive(lua_State* L, int index) noexcept {
	// Slot 2 is the root owner (none for kNoAnchor references).
	if (lua_getiuservalue(L, index, 2) != LUA_TUSERDATA) {
		lua_pop(L, 1);
		return true;
	}
	const bool alive = lua_getmetatable(L, -1) != 0;
	lua_pop(L, alive ? 2 : 1);
	return alive;
}

void raiseOwnerFinalized(lua_State* L, int index) {
	raiseArgument(L, index, "object was already destroyed (its owner was finalized)");
}

void pushUserDataReference(lua_State* state, void* object, std::size_t blockSize,
                           const void* key, const char* metatableName, int anchorIndex) {
	// Resolve before pushing: a relative anchor index would shift.
	const int anchor = anchorIndex == kNoAnchor ? kNoAnchor : lua_absindex(state, anchorIndex);

	pushMetatableForNew(state, key, metatableName);
	void** slot = static_cast<void**>(lua_newuserdatauv(state, blockSize, 2));
	*slot = object;
	attachPushedMetatable(state);

	if (anchor != kNoAnchor) {
		lua_pushvalue(state, anchor);
		lua_setiuservalue(state, -2, 1);

		// Root owner: the anchor's own root if it is a reference, else the
		// anchor itself. Keeps the liveness check O(1) however long a chain
		// of references a script builds.
		if (lua_getiuservalue(state, anchor, 2) != LUA_TUSERDATA) {
			lua_pop(state, 1);
			lua_pushvalue(state, anchor);
		}
		lua_setiuservalue(state, -2, 2);
	}
}

namespace {

// --- Shared ownership ------------------------------------------------------

struct OwnerBox {
	std::shared_ptr<void> owner;
};

// Registry keys. Writable so the linker cannot fold them into one address.
char kOwnerBoxKey = 0;     // metatable of owner boxes
char kSharedCacheKey = 0;  // { [typeKey] = weak { [ptr] = userdata } }
char kClassRecordKey = 0;  // { [class metatable] = private record } (InheritanceFields.hpp)
char kCastBlockKey = 0;    // { [class metatable] = CastBlock userdata } (InheritanceFields.hpp)

int ownerBoxGc(lua_State* L) {
	// Only as the finalizer of an owner box (see calledAsFinalizer).
	if (!calledAsFinalizer(L) || lua_type(L, 1) != LUA_TUSERDATA || !lua_getmetatable(L, 1)) return 0;
	lua_rawgetp(L, LUA_REGISTRYINDEX, &kOwnerBoxKey);
	const bool ownerBox = lua_rawequal(L, -1, -2);
	lua_pop(L, 2);
	if (ownerBox) {
		static_cast<OwnerBox*>(lua_touserdata(L, 1))->~OwnerBox();
		// References anchored to this box dangle from now on: see
		// referenceOwnerAlive. Also keeps a second call a no-op.
		lua_pushnil(L);
		lua_setmetatable(L, 1);
	}
	return 0;
}

// Pushes the owner-box metatable, creating it on first use.
void pushOwnerBoxMetatable(lua_State* L) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kOwnerBoxKey) == LUA_TTABLE) return;
	lua_pop(L, 1);
	lua_createtable(L, 0, 3);
	lua_pushcfunction(L, ownerBoxGc);
	lua_setfield(L, -2, "__gc");
	lua_pushliteral(L, "luaembed.owner");
	lua_setfield(L, -2, "__name");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable"); // not reachable/replaceable from Lua
	lua_pushvalue(L, -1);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &kOwnerBoxKey);
}

// Pushes the per-type identity cache (weak-valued { [ptr] = userdata }).
void pushSharedCache(lua_State* L, const void* typeKey) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kSharedCacheKey) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_rawsetp(L, LUA_REGISTRYINDEX, &kSharedCacheKey);
	}
	if (lua_rawgetp(L, -1, typeKey) != LUA_TTABLE) {
		lua_pop(L, 1);
		lua_newtable(L);
		lua_createtable(L, 0, 1);
		lua_pushliteral(L, "v");
		lua_setfield(L, -2, "__mode");
		lua_setmetatable(L, -2);
		lua_pushvalue(L, -1);
		lua_rawsetp(L, -3, typeKey);
	}
	lua_remove(L, -2); // outer cache
}

constexpr int kMaxPath = kMaxUpcastPath;

struct UpcastSearch {
	const char* target;
	void*       found     = nullptr;
	bool        ambiguous = false;
	// Path of the current DFS position, and a copy of the one that produced
	// `found` (the search goes on after a hit to detect ambiguity, and
	// overwrites `path` while doing so).
	UpcastFn    path[kMaxPath] = {};
	UpcastFn    foundPath[kMaxPath] = {};
	int         foundLength = 0;
};

// Expects a class record (pushClassRecord) at @p record. Follows every
// declared base path depth-first and records where @p ptr lands as `target`.
// Two paths that land on different subobjects (a non-virtual diamond) mark
// the search ambiguous — the same case C++ rejects for static_cast. Two paths
// to one shared virtual base land on the same address and are fine. Leaves
// the stack as it found it.
void collectUpcasts(lua_State* L, int record, void* ptr, UpcastSearch& search, int depth) {
	if (search.ambiguous || depth >= kMaxPath || !lua_checkstack(L, 5)) return;

	if (lua_getfield(L, record, kBasesField) != LUA_TTABLE) {
		lua_pop(L, 1);
		return;
	}
	const int bases = lua_gettop(L);

	lua_pushnil(L);
	while (!search.ambiguous && lua_next(L, bases) != 0) {
		// [bases, baseName, upcastFn]
		auto upcast = reinterpret_cast<UpcastFn>(lua_touserdata(L, -1));
		lua_pop(L, 1);
		const char* baseName = lua_tostring(L, -1); // key is a string: no conversion
		void* basePtr = upcast(ptr);
		search.path[depth] = upcast;
		if (std::strcmp(baseName, search.target) == 0) {
			if (search.found == nullptr) {
				search.found = basePtr;
				search.foundLength = depth + 1;
				std::copy(search.path, search.path + depth + 1, search.foundPath);
			} else if (search.found != basePtr) {
				search.ambiguous = true;
			}
		} else {
			if (luaL_getmetatable(L, baseName) == LUA_TTABLE &&
			    pushClassRecord(L, -1, false)) {
				collectUpcasts(L, lua_gettop(L), basePtr, search, depth + 1);
			}
			lua_settop(L, bases + 1); // back to [bases, baseName]
		}
	}
	lua_settop(L, bases - 1); // drops bases and, on early exit, the key
}

} // namespace

void CastBlock::store(const void* target, const UpcastFn* path, int length) noexcept {
	Entry* entry = nullptr;
	if (count < kEntries) {
		entry = &entries[count++];
	} else { // more targets than slots: replace in turn
		entry = &entries[next];
		next = (next + 1) % kEntries;
	}
	entry->target = target;
	entry->length = length;
	std::copy(path, path + length, entry->path);
}

CastBlock* castBlock(lua_State* L, int mt, bool create) {
	mt = lua_absindex(L, mt);
	luaL_checkstack(L, 4, "luaembed: castBlock");
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kCastBlockKey) != LUA_TTABLE) {
		lua_pop(L, 1);
		if (!create) return nullptr;
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_rawsetp(L, LUA_REGISTRYINDEX, &kCastBlockKey);
	}
	lua_pushvalue(L, mt);
	if (lua_rawget(L, -2) == LUA_TUSERDATA) {
		auto* block = static_cast<CastBlock*>(lua_touserdata(L, -1));
		lua_pop(L, 2); // kept alive by the map
		return block;
	}
	lua_pop(L, 1);
	if (!create) {
		lua_pop(L, 1);
		return nullptr;
	}
	auto* block = new (lua_newuserdatauv(L, sizeof(CastBlock), 0)) CastBlock{};
	lua_pushvalue(L, mt);
	lua_pushvalue(L, -2);
	lua_rawset(L, -4); // map[mt] = block
	lua_pop(L, 2);
	return block;
}

bool pushClassRecord(lua_State* L, int mt, bool create) {
	mt = lua_absindex(L, mt);
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kClassRecordKey) != LUA_TTABLE) {
		lua_pop(L, 1);
		if (!create) {
			lua_pushnil(L);
			return false;
		}
		lua_newtable(L);
		lua_pushvalue(L, -1);
		lua_rawsetp(L, LUA_REGISTRYINDEX, &kClassRecordKey);
	}
	lua_pushvalue(L, mt);
	if (lua_rawget(L, -2) == LUA_TTABLE) {
		lua_remove(L, -2); // records
		return true;
	}
	lua_pop(L, 1);
	if (!create) {
		lua_pop(L, 1);
		lua_pushnil(L);
		return false;
	}
	lua_newtable(L);
	lua_pushvalue(L, mt);
	lua_pushvalue(L, -2);
	lua_rawset(L, -4); // records[mt] = record
	lua_remove(L, -2); // records
	return true;
}

void* castUserDataTo(lua_State* L, int index, const char* targetName,
                     const void* targetKey, bool raiseIfAmbiguous) {
	if (index <= LUA_REGISTRYINDEX) { // the fast path takes stack indices only
		if (!lua_checkstack(L, 1)) return nullptr;
		lua_pushvalue(L, index);
		void* result = castUserDataTo(L, -1, targetName, targetKey, raiseIfAmbiguous);
		lua_pop(L, 1);
		return result;
	}
	// The cast block, not the script-reachable metatable, holds the function
	// pointers called below.
	void* udata = nullptr;
	auto* casts = static_cast<CastBlock*>(luaembed_classdata(L, index, &kCastBlockKey, &udata));
	if (casts == nullptr || casts->resolve == nullptr) return nullptr; // no declared bases
	void* self = casts->resolve(L, index, udata);
	if (self == nullptr) { // reference to a finalized owner
		if (raiseIfAmbiguous) raiseOwnerFinalized(L, index);
		return nullptr;
	}

	// Cached path: apply it without walking the graph.
	if (const CastBlock::Entry* entry = casts->find(targetKey)) {
		for (int i = 0; i < entry->length; ++i) self = entry->path[i](self);
		return self;
	}

	index = lua_absindex(L, index);
	if (!lua_checkstack(L, 5) || !lua_getmetatable(L, index)) return nullptr;
	const int mt = lua_gettop(L);
	if (!pushClassRecord(L, mt, false)) {
		lua_settop(L, mt - 1);
		return nullptr;
	}
	const int record = mt + 1;

	UpcastSearch search{targetName};
	collectUpcasts(L, record, self, search, 0);
	if (search.found != nullptr && !search.ambiguous) {
		// The block stays where it is: the map holds it, and Lua does not move objects.
		casts->store(targetKey, search.foundPath, search.foundLength);
	}

	if (search.ambiguous && raiseIfAmbiguous) {
		lua_pushliteral(L, "__name");
		lua_rawget(L, mt);
		const char* from = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
		raiseArgument(L, index, lua_pushfstring(L,
			"ambiguous conversion from %s to %s (non-virtual diamond)", from, targetName));
	}
	lua_settop(L, mt - 1);
	return search.ambiguous ? nullptr : search.found;
}

int castDistance(lua_State* L, int index, const char* targetName, const void* targetKey) {
	if (castUserDataTo(L, index, targetName, targetKey, false) == nullptr) return 0;
	// A successful conversion left its path in the cast block.
	void* udata = nullptr;
	const auto* casts = static_cast<const CastBlock*>(luaembed_classdata(L, index, &kCastBlockKey, &udata));
	const CastBlock::Entry* entry = casts != nullptr ? casts->find(targetKey) : nullptr;
	return entry != nullptr ? entry->length : 1;
}

void pushSharedReference(lua_State* L, void* object, std::shared_ptr<void> owner,
                         std::size_t blockSize, const void* key, const char* metatableName) {
	luaL_checkstack(L, 6, "luaembed: pushSharedReference");
	pushSharedCache(L, key);
	const int cache = lua_gettop(L);
	if (lua_rawgetp(L, cache, object) == LUA_TUSERDATA) {
		lua_remove(L, cache); // the cached userdata stays
		return;
	}
	lua_pop(L, 1);
	if (!pushMetatable(L, key, metatableName)) {
		lua_settop(L, cache - 1);
		throwNotRegistered(metatableName);
	}
	lua_pop(L, 1);

	// Metatable first: from the moment the box holds the owner it must carry
	// its __gc, or a failing allocation would leak the owner. Until then a
	// raised error unwinds `owner` as a normal C++ local.
	pushOwnerBoxMetatable(L);
	void* mem = lua_newuserdatauv(L, sizeof(OwnerBox), 0);
	new (mem) OwnerBox{std::move(owner)};
	lua_insert(L, -2);       // [cache, box, mt]
	lua_setmetatable(L, -2); // no allocation
	const int box = lua_gettop(L);

	pushUserDataReference(L, object, blockSize, key, metatableName, box);
	lua_pushvalue(L, -1);
	lua_rawsetp(L, cache, object);
	// [cache, box, ref] -> [ref]
	lua_replace(L, cache);
	lua_settop(L, cache);
}

std::shared_ptr<void> sharedOwnerAt(lua_State* L, int index) {
	if (lua_type(L, index) != LUA_TUSERDATA) return {};
	if (lua_getiuservalue(L, index, 1) != LUA_TUSERDATA || !lua_getmetatable(L, -1)) {
		lua_pop(L, 1);
		return {};
	}
	// Look up only: no box metatable means no shared object exists yet, and
	// this path must not allocate (it backs non-raising reads).
	lua_rawgetp(L, LUA_REGISTRYINDEX, &kOwnerBoxKey);
	const bool isBox = lua_rawequal(L, -1, -2);
	lua_pop(L, 2); // both metatables
	std::shared_ptr<void> owner;
	if (isBox) owner = static_cast<OwnerBox*>(lua_touserdata(L, -1))->owner;
	lua_pop(L, 1); // the anchor
	return owner;
}

namespace {

// luaL_where for an error raised by a bound function: the position of the
// code that called it. A bound function reached through luaembed's dispatcher
// (a property getter, an indexer) has that dispatcher as its caller, so the
// dispatcher levels are skipped. Pushes the position ("" if not Lua code).
void pushCallerPosition(lua_State* L) {
	int level = 1;
	lua_Debug ar;
	while (level < 4 && lua_getstack(L, level, &ar) != 0) {
		lua_getinfo(L, "f", &ar);
		const lua_CFunction f = lua_tocfunction(L, -1);
		lua_pop(L, 1);
		if (f == nullptr || !isLuaEmbedDispatcher(f)) break;
		++level;
	}
	luaL_where(L, level);
}

[[noreturn]] void raiseWithPosition(lua_State* L, const char* prefix, const char* what) {
	luaL_checkstack(L, 4, nullptr);
	pushCallerPosition(L);
	lua_pushstring(L, prefix);
	lua_pushstring(L, what);
	lua_concat(L, 3);
	lua_error(L);
	std::abort();
}

// Whether the running function was called by a property dispatcher; pushes the
// key the script used then: 'name' or [5]. Nothing pushed otherwise.
bool pushAccessedKey(lua_State* L) {
	lua_Debug caller;
	if (lua_getstack(L, 1, &caller) == 0) return false;
	lua_getinfo(L, "f", &caller);
	const lua_CFunction f = lua_tocfunction(L, -1);
	lua_pop(L, 1);
	if (f == nullptr || !isLuaEmbedDispatcher(f)) return false;
	if (lua_getlocal(L, &caller, 2) == nullptr) return false; // its key argument
	if (lua_type(L, -1) == LUA_TSTRING) {
		lua_pushfstring(L, "'%s'", lua_tostring(L, -1));
	} else {
		lua_pushfstring(L, "[%s]", luaL_tolstring(L, -1, nullptr));
		lua_remove(L, -2);
	}
	lua_remove(L, -2);
	return true;
}

} // namespace

void raiseArgument(lua_State* L, int index, const char* message) {
	luaL_checkstack(L, 8, nullptr);
	if (pushAccessedKey(L)) {
		// Argument 1 is the object, the last one the value.
		const char* key = lua_tostring(L, -1);
		raiseWithPosition(L, "", lua_pushfstring(L, index == 1 ? "cannot access property %s (%s)"
		                                                       : "bad value for property %s (%s)",
		                                         key, message));
	}
	luaL_argerror(L, index, message);
	std::abort(); // not reached: luaL_argerror raises
}

void raiseArgumentType(lua_State* L, int index, const char* expected) {
	luaL_checkstack(L, 8, nullptr);
	// What luaL_typeerror says.
	const char* actual = luaL_typename(L, index);
	if (luaL_getmetafield(L, index, "__name") == LUA_TSTRING) {
		actual = lua_tostring(L, -1);
	} else if (lua_type(L, index) == LUA_TLIGHTUSERDATA) {
		actual = "light userdata";
	}
	raiseArgument(L, index, lua_pushfstring(L, "%s expected, got %s", expected, actual));
}

void raiseCppException(lua_State* L, const char* what) {
	raiseWithPosition(L, "C++ exception: ", (what != nullptr && what[0] != 0) ? what : "(no message)");
}

void raiseScriptError(lua_State* L, const char* what) {
	raiseWithPosition(L, "", what != nullptr ? what : "");
}

void raiseLuaError(lua_State* L, const std::string& message, LuaError::Status status) {
	lua_pushlstring(L, message.data(), message.size()); // dropped for a memory error
	luaembed_raise(L, status == LuaError::Status::MemoryError ? 1 : 0);
	std::abort();
}

void raiseNotOwning(lua_State* L) {
	luaL_error(L, "std::shared_ptr result does not own its object (empty control "
	              "block); return std::ref(object) for a non-owning reference");
	std::abort();
}

void raiseNotShared(lua_State* L, int index, const char* typeName) {
	raiseArgument(L, index, lua_pushfstring(L,
		"%s is not shared-owned (expected an object from std::shared_ptr, "
		"std::unique_ptr or sharedConstructor)", typeName));
}

namespace {

struct LockGuardBox {
	void* object;
	LockFn unlock;
	bool locked;
	// The root owner of a shared-owned object: the object cannot be destroyed
	// (and its mutex with it) while the guard holds it.
	std::shared_ptr<void> keepAlive;
};

char kLockGuardKey = 0; // registry: metatable of lock guards

// The shared_ptr owning the object behind the userdata at @p index: its root
// owner (user value 2) when that is a live owner box. Covers shared references
// and references to members of shared objects; empty for anything else.
std::shared_ptr<void> rootSharedOwner(lua_State* L, int index) {
	std::shared_ptr<void> owner;
	if (lua_getiuservalue(L, index, 2) == LUA_TUSERDATA && lua_getmetatable(L, -1)) {
		lua_rawgetp(L, LUA_REGISTRYINDEX, &kOwnerBoxKey);
		if (lua_rawequal(L, -1, -2)) owner = static_cast<OwnerBox*>(lua_touserdata(L, -3))->owner;
		lua_pop(L, 2);
	}
	lua_pop(L, 1);
	return owner;
}

// False once the guarded object was destroyed. Lua finalizes newest first: a
// guard made in an older finalizer outlives the __gc that ran ~T (the class
// __gc and ownerBoxGc remove the metatable, see referenceOwnerAlive), and its
// unlock must not touch the object then.
bool lockGuardTargetAlive(lua_State* L, int guard) {
	const LockGuardBox* box = static_cast<const LockGuardBox*>(lua_touserdata(L, guard));
	if (box->keepAlive) return true;
	if (lua_getiuservalue(L, guard, 1) != LUA_TUSERDATA || !lua_getmetatable(L, -1)) {
		lua_pop(L, 1);
		return false;
	}
	lua_pop(L, 1); // the metatable
	const bool alive = referenceOwnerAlive(L, -1);
	lua_pop(L, 1); // the anchor
	return alive;
}

// The guard at @p index; raises a Lua error for anything else (guard.unlock
// can be called with any value from Lua).
LockGuardBox* checkLockGuard(lua_State* L, int index) {
	void* box = lua_touserdata(L, index);
	bool ok = false;
	if (box != nullptr && lua_getmetatable(L, index)) {
		lua_rawgetp(L, LUA_REGISTRYINDEX, &kLockGuardKey);
		ok = lua_rawequal(L, -1, -2);
		lua_pop(L, 2);
	}
	if (!ok) raiseArgumentType(L, index, "luaembed.lockguard");
	return static_cast<LockGuardBox*>(box);
}

int lockGuardRelease(lua_State* L) {
	LockGuardBox* box = checkLockGuard(L, 1);
	if (box->locked) {
		box->locked = false;
		// A destroyed object is not unlocked: its mutex is gone with it.
		if (lockGuardTargetAlive(L, 1)) box->unlock(box->object);
	}
	return 0;
}

int lockGuardGc(lua_State* L) {
	lockGuardRelease(L);
	// Only the real finalizer drops the owner (a script can call __gc too).
	if (calledAsFinalizer(L)) checkLockGuard(L, 1)->keepAlive.reset();
	return 0;
}

int lockGuardIsLocked(lua_State* L) {
	lua_pushboolean(L, checkLockGuard(L, 1)->locked);
	return 1;
}

void pushLockGuardMetatable(lua_State* L) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kLockGuardKey) == LUA_TTABLE) return;
	lua_pop(L, 1);
	lua_createtable(L, 0, 6);
	lua_pushcfunction(L, lockGuardRelease);
	lua_setfield(L, -2, "__close");
	lua_pushcfunction(L, lockGuardGc);
	lua_setfield(L, -2, "__gc");
	lua_pushliteral(L, "luaembed.lockguard");
	lua_setfield(L, -2, "__name");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable"); // not reachable/replaceable from Lua
	lua_createtable(L, 0, 2);
	lua_pushcfunction(L, lockGuardRelease);
	lua_setfield(L, -2, "unlock");
	lua_pushcfunction(L, lockGuardIsLocked);
	lua_setfield(L, -2, "isLocked");
	lua_setfield(L, -2, "__index");
	lua_pushvalue(L, -1);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &kLockGuardKey);
}

} // namespace

void pushLockGuard(lua_State* L, void* object, LockFn lock, LockFn unlock,
                   int anchorIndex) {
	const int anchor = lua_absindex(L, anchorIndex);
	// A C++ local until the box holds it: a raising allocation below unwinds it.
	std::shared_ptr<void> owner = rootSharedOwner(L, anchor);
	// Everything that can raise happens before locking, so a failure never
	// leaves the mutex locked.
	pushLockGuardMetatable(L);
	void* mem = lua_newuserdatauv(L, sizeof(LockGuardBox), 1);
	auto* box = new (mem) LockGuardBox{object, unlock, false, std::move(owner)};
	lua_insert(L, -2);
	lua_setmetatable(L, -2); // no allocation: __gc now drops the owner
	lua_pushvalue(L, anchor);
	lua_setiuservalue(L, -2, 1);

	lock(object);
	box->locked = true;
}

} // namespace detail
} // namespace Lua
