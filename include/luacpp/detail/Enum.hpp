#ifndef LUACPP_DETAIL_ENUM_HPP
#define LUACPP_DETAIL_ENUM_HPP

// Internal header — enums travel as Lua integers. Binding an enumeration
// (Bind::enumeration) records its values in the registry under the enum's
// type key; extraction then accepts only those values (unless binding chose
// EnumCheck::None, e.g. for bit flags). Unbound enums accept any integer.

#include <cstddef>
#include <cstdint>

struct lua_State;

namespace Lua {
namespace detail {

// Range of an enum's underlying type, as int64 (64-bit types: everything).
struct EnumRange {
	std::int64_t min;
	std::int64_t max;
};

// Reads the integer at @p index for the enum identified by @p key. Raises a
// Lua argument error naming @p fallbackName (or the bound Lua name) if the
// value is not an integer, outside @p range, or not one of the bound values.
std::int64_t checkEnumValue(lua_State* state, int index, const void* key,
                            const char* fallbackName, EnumRange range);

// Non-raising variant: false if the value does not convert.
bool testEnumValue(lua_State* state, int index, const void* key, EnumRange range,
                   std::int64_t& out);

// Records the bound values of an enum (see Bind::enumeration) and creates the
// global table @p luaName with one field per name. With @p checked false only
// the names are created; any integer passes.
void registerEnum(lua_State* state, const void* key, const char* luaName,
                  const char* const* names, const std::int64_t* values, std::size_t count,
                  bool checked);

} // namespace detail
} // namespace Lua

#endif // LUACPP_DETAIL_ENUM_HPP
