#ifndef LUAEMBED_ARRAYVIEW_HPP
#define LUAEMBED_ARRAYVIEW_HPP

#include "Stack.hpp"
#include "detail/TypeTraits.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

class AnyArrayView;

namespace detail {

// State shared by all C++ copies of an ArrayView. Lua holds it weakly: when
// the last C++ copy is gone, every access from Lua raises an error.
struct ArrayViewSource {
	void* data;
	std::size_t size;
	void (*pushAt)(lua_State*, const void* data, std::size_t index);
	// Reads the Lua value at valueIndex into element `index` (raises on a
	// wrong type or range); nullptr for a const buffer. Whether a pushed view
	// may write is decided per push (a writable view converts to read-only).
	void (*storeAt)(lua_State*, void* data, std::size_t index, int valueIndex);
};

// Pushes the Lua side of a view (userdata, metatable "luaembed.arrayview").
// Defined in src/ArrayView.cpp, like the checked readers below, which raise
// a Lua error for a value that does not fit the element type.
void pushArrayView(lua_State* state, const std::shared_ptr<const ArrayViewSource>& source,
                   bool writable);
bool arrayElementBoolean(lua_State* state, int valueIndex);
double arrayElementNumber(lua_State* state, int valueIndex, double max);
std::int64_t arrayElementInteger(lua_State* state, int valueIndex, std::int64_t min, std::int64_t max);

template <typename E>
void pushArrayElement(lua_State* state, const void* data, std::size_t index) {
	Stack<E>::push(state, static_cast<const E*>(data)[index]);
}

template <typename E>
void storeArrayElement(lua_State* state, void* data, std::size_t index, int valueIndex) {
	E& element = static_cast<E*>(data)[index];
	if constexpr (std::is_same_v<E, bool>) {
		element = arrayElementBoolean(state, valueIndex);
	} else if constexpr (std::is_floating_point_v<E>) {
		// long double: Lua numbers are doubles, every one fits.
		constexpr double max = sizeof(E) < sizeof(double)
			? static_cast<double>(std::numeric_limits<E>::max())
			: std::numeric_limits<double>::max();
		element = static_cast<E>(arrayElementNumber(state, valueIndex, max));
	} else {
		// The range Stack<E> reads: a 64-bit unsigned E takes the whole
		// int64_t range and wraps, matching how its elements are pushed, so
		// v[i] = v[i] works for every element (#76).
		constexpr IntegerRange range = integerRange<E>();
		element = static_cast<E>(arrayElementInteger(state, valueIndex, range.min, range.max));
	}
}

template <typename C, typename T, typename = void>
struct is_contiguous_of : std::false_type {};

// C is the (possibly const) container type; its data() must give a T*.
template <typename C, typename T>
struct is_contiguous_of<C, T, std::void_t<decltype(std::declval<C&>().data()),
                                          decltype(std::declval<C&>().size())>>
	: std::is_convertible<decltype(std::declval<C&>().data()), T*> {};

} // namespace detail

/**
 * @brief Zero-copy view of a contiguous C++ buffer for Lua, read-only or
 *        writable like std::span: `ArrayView<const double>` reads,
 *        `ArrayView<double>` also writes.
 *
 * Lua sees a userdata indexed like an array: `v[1]` .. `v[#v]`, `ipairs(v)`;
 * indices outside the range give nil. Elements are read from (and, for a
 * writable view, written to) the buffer on access, nothing is copied. A
 * write must stay within `1..#v` and fit the element type (no truncation:
 * 300 into a uint8_t, 2.5 into an int raise an error); a read-only view
 * raises on any write.
 *
 * The view is valid while any C++ copy of it exists; after that, every
 * access from Lua raises an error instead of touching freed memory. Passed
 * as a temporary, it lives exactly as long as the call:
 *
 * @code
 * std::vector<double> curve = measure();
 * lua.executeFunction("analyze", Lua::ArrayView<const double>(curve));
 * lua.executeFunction("smooth", Lua::ArrayView<double>(curve));   // writes back
 * @endcode
 *
 * The buffer itself must outlive every C++ copy of the view.
 */
template <typename T>
class ArrayView {
public:
	using element_type = T;
	using value_type = std::remove_cv_t<T>;

	static_assert(std::is_arithmetic_v<value_type> && !std::is_volatile_v<T>,
	              "luaembed: ArrayView<T> needs an arithmetic element type");

	ArrayView(T* data, std::size_t size)
		: m_source(std::make_shared<detail::ArrayViewSource>(detail::ArrayViewSource{
			  const_cast<value_type*>(data), size, &detail::pushArrayElement<value_type>,
			  std::is_const_v<T> ? nullptr : &detail::storeArrayElement<value_type>})) {}

	/// Any contiguous container with data()/size() (std::vector, std::array,
	/// ...); a writable view needs a non-const container.
	template <typename Container,
	          typename = std::enable_if_t<!detail::is_array_view_v<Container> &&
	                                      detail::is_contiguous_of<std::remove_reference_t<Container>, T>::value>>
	ArrayView(Container&& container) : ArrayView(container.data(), container.size()) {}

	template <std::size_t N>
	ArrayView(T (&array)[N]) : ArrayView(array, N) {}

	/// A writable view converts to a read-only one; both share the lifetime.
	template <typename U, typename = std::enable_if_t<std::is_same_v<const U, T> && !std::is_const_v<U>>>
	ArrayView(const ArrayView<U>& other) : m_source(other.m_source) {}

	T* data() const noexcept { return static_cast<T*>(m_source->data); }
	std::size_t size() const noexcept { return m_source->size; }

private:
	template <typename> friend class ArrayView;
	friend class AnyArrayView;
	friend struct Stack<ArrayView<T>>;
	std::shared_ptr<const detail::ArrayViewSource> m_source;
};

/// Element type of an AnyArrayView, known only at runtime.
enum class ElementType {
	Bool,
	Int8,
	UInt8,
	Int16,
	UInt16,
	Int32,
	UInt32,
	Int64,
	UInt64,
	Float,
	Double
};

namespace detail {

// The tag of an arithmetic T (char and long by size and signedness).
template <typename T>
constexpr ElementType elementTypeOf() noexcept {
	static_assert(std::is_arithmetic_v<T> && !std::is_same_v<T, long double>,
	              "luaembed: AnyArrayView has no element type for long double");
	if constexpr (std::is_same_v<T, bool>) {
		return ElementType::Bool;
	} else if constexpr (std::is_same_v<T, float>) {
		return ElementType::Float;
	} else if constexpr (std::is_same_v<T, double>) {
		return ElementType::Double;
	} else {
		static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);
		constexpr bool s = std::is_signed_v<T>;
		switch (sizeof(T)) {
		case 1: return s ? ElementType::Int8 : ElementType::UInt8;
		case 2: return s ? ElementType::Int16 : ElementType::UInt16;
		case 4: return s ? ElementType::Int32 : ElementType::UInt32;
		default: return s ? ElementType::Int64 : ElementType::UInt64;
		}
	}
}

// The source of a read-only view over (data, size) of @p type; defined in
// src/ArrayView.cpp. Throws std::invalid_argument for a value outside ElementType.
std::shared_ptr<const ArrayViewSource> makeArrayViewSource(const void* data, std::size_t size,
                                                           ElementType type);

} // namespace detail

/**
 * @brief Read-only ArrayView whose element type is known only at runtime.
 *
 * Lua sees the same as for `ArrayView<const T>`: `v[i]`, `#v`, `ipairs(v)`,
 * every write raises an error, and every access raises an error once the
 * last C++ copy is gone. The tag says how the buffer is read:
 *
 * @code
 * Lua::AnyArrayView channel(buffer.data(), buffer.size(), Lua::ElementType::Int16);
 * lua.executeFunction("analyze", channel);
 * @endcode
 *
 * Any ArrayView converts to one (sharing its lifetime). The buffer must
 * outlive every C++ copy of the view.
 */
class AnyArrayView {
public:
	AnyArrayView(const void* data, std::size_t size, ElementType type)
		: m_source(detail::makeArrayViewSource(data, size, type)), m_type(type) {}

	template <typename T>
	AnyArrayView(const ArrayView<T>& view)
		: m_source(view.m_source), m_type(detail::elementTypeOf<std::remove_cv_t<T>>()) {}

	const void* data() const noexcept { return m_source->data; }
	std::size_t size() const noexcept { return m_source->size; }
	ElementType type() const noexcept { return m_type; }

private:
	friend struct Stack<AnyArrayView>;
	std::shared_ptr<const detail::ArrayViewSource> m_source;
	ElementType m_type;
};

/// Pushes the view read-only (see AnyArrayView). Reading it back is not supported.
template <>
struct Stack<AnyArrayView> {
	static void push(lua_State* state, const AnyArrayView& view) {
		detail::pushArrayView(state, view.m_source, false);
	}
	template <typename U = AnyArrayView>
	static U get(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: an AnyArrayView cannot be read back from Lua");
	}
	template <typename U = AnyArrayView>
	static std::optional<U> tryGet(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: an AnyArrayView cannot be read back from Lua");
	}
};

/// Pushes the view (see ArrayView). Reading a view back from Lua is not supported.
template <typename T>
struct Stack<ArrayView<T>> {
	static void push(lua_State* state, const ArrayView<T>& view) {
		detail::pushArrayView(state, view.m_source, !std::is_const_v<T>);
	}
	template <typename U = T>
	static ArrayView<U> get(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: an ArrayView cannot be read back from Lua");
	}
	template <typename U = T>
	static std::optional<ArrayView<U>> tryGet(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luaembed: an ArrayView cannot be read back from Lua");
	}
};

} // namespace Lua

#endif // LUAEMBED_ARRAYVIEW_HPP
