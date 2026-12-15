#ifndef LUACPP_SRC_INHERITANCE_FIELDS_HPP
#define LUACPP_SRC_INHERITANCE_FIELDS_HPP

// Private to src/: fields describing declared base classes
// (Bind::base<Derived, Base>). Shared by the cast path (UserDataRef.cpp) and
// the member lookup (Bind.cpp).
//
// The fields the cast path calls through (resolve, bases, cast cache) live in
// the class's private record (pushClassRecord), not in its metatable: scripts
// reach a bound class's metatable through getmetatable(obj) and could swap
// those function pointers.

struct lua_State;

namespace Lua {
namespace detail {

/// Pushes the private record of the class metatable at @p mt: a table kept in
/// the registry, out of reach of scripts without the debug library. Without
/// @p create, pushes nil and returns false if the class has none yet (no
/// declared bases).
bool pushClassRecord(lua_State* L, int mt, bool create);

/// Record field, light userdata: ResolveFn turning the derived userdata block into Derived*.
constexpr const char* kResolveField = "resolve";
/// Record field, table: { [base metatable name] = light userdata UpcastFn Derived* -> Base* }.
constexpr const char* kBasesField = "bases";
/// Record field, table: { [target type key, light userdata] = full userdata UpcastFn[n] }:
/// the upcast path from this class to the target, found once by the graph
/// walk. Only unambiguous hits are stored. Cleared by Bind::base on the class
/// and every class deriving from it (kDerivedField), since a new base can add
/// a path.
constexpr const char* kCastCacheField = "casts";
/// Metatable field, table: { [derived metatable name] = true }: reverse edges of kBasesField.
constexpr const char* kDerivedField = "__luacpp_derived";
/// Guards against cycles and runaway hierarchies in the base graph.
constexpr int kMaxInheritanceDepth = 16;

} // namespace detail
} // namespace Lua

#endif // LUACPP_SRC_INHERITANCE_FIELDS_HPP
