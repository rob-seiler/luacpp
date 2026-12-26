#include <ArrayView.hpp>
#include <detail/UserDataRef.hpp> // calledAsFinalizer
#include <lua/lua.hpp>

#include <cmath>
#include <cstdlib>
#include <new>
#include <stdexcept>

namespace Lua {
namespace detail {

namespace {

// Lua side of an ArrayView: a weak handle to the C++ copies' shared state.
struct ArrayViewBox {
	std::weak_ptr<const ArrayViewSource> alive; // expires with the last C++ copy
	const ArrayViewSource* source;              // valid while `alive` is not expired;
	                                            // nullptr once __gc destroyed `alive`
	bool writable;                              // ArrayView<T> with non-const T
};

char kArrayViewKey = 0; // registry: metatable of array views

// The view at @p index; raises for anything else (the metamethods can be
// called with any value from Lua) and for a view whose C++ side is gone.
const ArrayViewBox& checkView(lua_State* L, int index) {
	void* box = lua_touserdata(L, index);
	bool ok = false;
	if (box != nullptr && lua_getmetatable(L, index)) {
		lua_rawgetp(L, LUA_REGISTRYINDEX, &kArrayViewKey);
		ok = lua_rawequal(L, -1, -2);
		lua_pop(L, 2);
	}
	if (!ok) raiseArgumentType(L, index, "luaembed.arrayview");
	const ArrayViewBox& view = *static_cast<ArrayViewBox*>(box);
	if (view.source == nullptr || view.alive.expired()) {
		luaL_error(L, "the data of this array view is no longer available");
	}
	// The C++ copies live on the VM's thread: none can go away while this runs.
	return view;
}

int viewIndex(lua_State* L) {
	const ArrayViewSource& view = *checkView(L, 1).source;
	int isInteger = 0;
	// Numbers only (2 and 2.0): a table gives nil for the string "2" too.
	const lua_Integer i = lua_type(L, 2) == LUA_TNUMBER ? lua_tointegerx(L, 2, &isInteger) : 0;
	if (isInteger && i >= 1 && static_cast<lua_Unsigned>(i) <= view.size) {
		view.pushAt(L, view.data, static_cast<std::size_t>(i - 1));
	} else {
		lua_pushnil(L); // like a table: outside the range (and non-integer keys) is nil
	}
	return 1;
}

int viewLength(lua_State* L) {
	lua_pushinteger(L, static_cast<lua_Integer>(checkView(L, 1).source->size));
	return 1;
}

int viewNewIndex(lua_State* L) {
	const ArrayViewBox& box = checkView(L, 1);
	if (!box.writable) return luaL_error(L, "array view is read-only");
	const ArrayViewSource& view = *box.source;
	const auto size = static_cast<lua_Integer>(view.size);
	int isInteger = 0;
	const lua_Integer i = lua_type(L, 2) == LUA_TNUMBER ? lua_tointegerx(L, 2, &isInteger) : 0;
	if (!isInteger || i < 1 || static_cast<lua_Unsigned>(i) > view.size) {
		// Fixed size: no appending, no other keys. luaL_tolstring may run a
		// __tostring that drops the last C++ copy: `view` is not used after it.
		return luaL_error(L, "array view index %s out of range (1..%I)",
		                  luaL_tolstring(L, 2, nullptr), size);
	}
	view.storeAt(L, view.data, static_cast<std::size_t>(i - 1), 3);
	return 0;
}

// Only as the finalizer, type-checked and idempotent: the metatable is hidden
// from scripts (__metatable), but debug.getmetatable still reaches it.
int viewGc(lua_State* L) {
	if (!calledAsFinalizer(L)) return 0;
	void* memory = lua_touserdata(L, 1);
	bool ok = false;
	if (memory != nullptr && lua_getmetatable(L, 1)) {
		lua_rawgetp(L, LUA_REGISTRYINDEX, &kArrayViewKey);
		ok = lua_rawequal(L, -1, -2);
		lua_pop(L, 2);
	}
	if (!ok) return 0;
	auto* box = static_cast<ArrayViewBox*>(memory);
	if (box->source != nullptr) {
		box->source = nullptr;
		box->alive.~weak_ptr();
	}
	return 0;
}

void pushArrayViewMetatable(lua_State* L) {
	if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kArrayViewKey) == LUA_TTABLE) return;
	lua_pop(L, 1);
	lua_createtable(L, 0, 6);
	lua_pushcfunction(L, viewIndex);
	lua_setfield(L, -2, "__index");
	lua_pushcfunction(L, viewLength);
	lua_setfield(L, -2, "__len");
	lua_pushcfunction(L, viewNewIndex);
	lua_setfield(L, -2, "__newindex");
	lua_pushcfunction(L, viewGc);
	lua_setfield(L, -2, "__gc");
	lua_pushliteral(L, "luaembed.arrayview");
	lua_setfield(L, -2, "__name");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable"); // not reachable/replaceable from Lua
	lua_pushvalue(L, -1);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &kArrayViewKey);
}

// "number", "boolean", ... of the value a script tried to store.
[[noreturn]] void elementTypeError(lua_State* L, int valueIndex, const char* expected) {
	luaL_error(L, "array view element must be a %s, got %s", expected, luaL_typename(L, valueIndex));
	std::abort(); // luaL_error does not return
}

} // namespace

bool arrayElementBoolean(lua_State* L, int valueIndex) {
	if (lua_type(L, valueIndex) != LUA_TBOOLEAN) elementTypeError(L, valueIndex, "boolean");
	return lua_toboolean(L, valueIndex) != 0;
}

double arrayElementNumber(lua_State* L, int valueIndex, double max) {
	if (lua_type(L, valueIndex) != LUA_TNUMBER) elementTypeError(L, valueIndex, "number");
	const double value = static_cast<double>(lua_tonumber(L, valueIndex));
	// A finite value outside the element type's range is undefined behaviour
	// to convert (1e300 into a float); inf and nan convert fine.
	if (std::isfinite(value) && std::fabs(value) > max) {
		luaL_error(L, "array view element %f out of range", value);
	}
	return value;
}

std::int64_t arrayElementInteger(lua_State* L, int valueIndex, std::int64_t min, std::int64_t max) {
	if (lua_type(L, valueIndex) != LUA_TNUMBER) elementTypeError(L, valueIndex, "number");
	int isInteger = 0;
	const lua_Integer value = lua_tointegerx(L, valueIndex, &isInteger);
	if (!isInteger) {
		luaL_error(L, "array view element must be an integer, got %s",
		           luaL_tolstring(L, valueIndex, nullptr));
	}
	if (value < min || value > max) {
		luaL_error(L, "array view element %I out of range (%I..%I)", value,
		           static_cast<lua_Integer>(min), static_cast<lua_Integer>(max));
	}
	return value;
}

std::shared_ptr<const ArrayViewSource> makeArrayViewSource(const void* data, std::size_t size,
                                                           ElementType type) {
	auto source = [&](auto element) {
		using E = decltype(element);
		// No storeAt: the buffer is never written through the non-const pointer.
		return std::make_shared<const ArrayViewSource>(ArrayViewSource{
			const_cast<void*>(data), // NOLINT(cppcoreguidelines-pro-type-const-cast)
			size, &pushArrayElement<E>, nullptr});
	};
	switch (type) {
	case ElementType::Bool: return source(bool{});
	case ElementType::Int8: return source(std::int8_t{});
	case ElementType::UInt8: return source(std::uint8_t{});
	case ElementType::Int16: return source(std::int16_t{});
	case ElementType::UInt16: return source(std::uint16_t{});
	case ElementType::Int32: return source(std::int32_t{});
	case ElementType::UInt32: return source(std::uint32_t{});
	case ElementType::Int64: return source(std::int64_t{});
	case ElementType::UInt64: return source(std::uint64_t{});
	case ElementType::Float: return source(float{});
	case ElementType::Double: return source(double{});
	}
	throw std::invalid_argument("luaembed: AnyArrayView with an unknown ElementType");
}

void pushArrayView(lua_State* L, const std::shared_ptr<const ArrayViewSource>& source,
                   bool writable) {
	// Metatable first: a failure after the box is constructed would leave a
	// weak_ptr without its __gc.
	pushArrayViewMetatable(L);
	void* memory = lua_newuserdatauv(L, sizeof(ArrayViewBox), 0);
	// writable only with a store function: never for a const buffer.
	new (memory) ArrayViewBox{source, source.get(), writable && source->storeAt != nullptr};
	lua_insert(L, -2);
	lua_setmetatable(L, -2);
}

} // namespace detail
} // namespace Lua
