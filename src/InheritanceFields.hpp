#ifndef LUACPP_SRC_INHERITANCE_FIELDS_HPP
#define LUACPP_SRC_INHERITANCE_FIELDS_HPP

// Private to src/: metatable fields describing declared base classes
// (Bind::base<Derived, Base>). Shared by the cast path (UserDataRef.cpp) and
// the member lookup (Bind.cpp).

namespace Lua {
namespace detail {

/// light userdata: ResolveFn turning the derived userdata block into Derived*.
constexpr const char* kResolveField = "__luacpp_resolve";
/// table: { [base metatable name] = light userdata UpcastFn Derived* -> Base* }.
constexpr const char* kBasesField = "__luacpp_bases";
/// table: { [target type key, light userdata] = full userdata UpcastFn[n] }: the upcast
/// path from this class to the target, found once by the graph walk. Only
/// unambiguous hits are stored. Cleared by Bind::base on the class and every
/// class deriving from it (kDerivedField), since a new base can add a path.
constexpr const char* kCastCacheField = "__luacpp_casts";
/// table: { [derived metatable name] = true }: reverse edges of kBasesField.
constexpr const char* kDerivedField = "__luacpp_derived";
/// Guards against cycles and runaway hierarchies in the base graph.
constexpr int kMaxInheritanceDepth = 16;

} // namespace detail
} // namespace Lua

#endif // LUACPP_SRC_INHERITANCE_FIELDS_HPP
