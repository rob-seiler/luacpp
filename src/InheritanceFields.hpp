#ifndef LUAEMBED_SRC_INHERITANCE_FIELDS_HPP
#define LUAEMBED_SRC_INHERITANCE_FIELDS_HPP

// Private to src/: fields describing declared base classes
// (Bind::base<Derived, Base>). Shared by the cast path (UserDataRef.cpp) and
// the member lookup (Bind.cpp).
//
// These fields live in the class's private record (pushClassRecord), not in
// its metatable: scripts reach a bound class's metatable through
// getmetatable(obj) and could swap the function pointers the cast path calls
// through, or corrupt what a later binding from the host reads back.

#include <detail/UserDataRef.hpp> // ResolveFn, UpcastFn

#include <type_traits>

struct lua_State;

namespace Lua {
namespace detail {

/// Pushes the private record of the class metatable at @p mt: a table kept in
/// the registry, out of reach of scripts without the debug library. Without
/// @p create, pushes nil and returns false if the class has none yet (no
/// declared bases).
bool pushClassRecord(lua_State* L, int mt, bool create);

/// Record field, table: { [base metatable name] = light userdata UpcastFn Derived* -> Base* }.
constexpr const char* kBasesField = "bases";
/// Record field, table: { [derived metatable name] = true }: reverse edges of kBasesField.
constexpr const char* kDerivedField = "derived";
/// Guards against cycles and runaway hierarchies in the base graph.
constexpr int kMaxInheritanceDepth = 16;
constexpr int kMaxUpcastPath = kMaxInheritanceDepth + 1;

/// What the cast path of a class with declared bases reads on every call,
/// native so a cache hit needs no table lookups beyond the one that finds it
/// (luaembed_classdata). One per class, a userdata without metatable in a
/// registry map keyed by the class metatable (castBlock); scripts cannot
/// reach it.
struct CastBlock {
	static constexpr int kEntries = 8;
	/// The upcast path from this class to one target, found once by the graph
	/// walk. Only unambiguous hits are stored.
	struct Entry {
		const void* target;
		int length;
		UpcastFn path[kMaxUpcastPath];
	};

	ResolveFn resolve = nullptr; ///< derived userdata block -> Derived*
	int count = 0;
	int next = 0; ///< replaced next when full
	Entry entries[kEntries] = {};

	const Entry* find(const void* target) const noexcept {
		for (int i = 0; i < count; ++i) {
			if (entries[i].target == target) return &entries[i];
		}
		return nullptr;
	}
	void store(const void* target, const UpcastFn* path, int length) noexcept;
	/// Bind::base on the class and on every class deriving from it
	/// (kDerivedField): a new base can add a path, or an ambiguity.
	void clear() noexcept { count = next = 0; }
};
static_assert(std::is_trivially_destructible<CastBlock>::value,
              "CastBlock lives in a userdata without __gc");

/// The cast block of the class metatable at @p mt; with @p create made on
/// first use, else nullptr if the class has no declared bases.
CastBlock* castBlock(lua_State* L, int mt, bool create);

// Whether @p f is one of luaembed's own dispatchers (__index / __newindex of a
// bound class, the pairs iterator): a C function between a script and the
// bound function it reached. Error positions skip them (src/Bind.cpp).
bool isLuaEmbedDispatcher(int (*f)(lua_State*)) noexcept;

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_SRC_INHERITANCE_FIELDS_HPP
