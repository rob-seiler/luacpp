#ifndef LUACPP_ARRAYVIEW_HPP
#define LUACPP_ARRAYVIEW_HPP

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

// Pushes the Lua side of a view (userdata, metatable "luacpp.arrayview").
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
		// Lua integers are 64-bit: a wider unsigned range is capped there.
		constexpr std::int64_t min = std::is_signed_v<E>
			? static_cast<std::int64_t>(std::numeric_limits<E>::min()) : 0;
		constexpr std::int64_t max =
			static_cast<std::uint64_t>(std::numeric_limits<E>::max()) >
			static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
				? std::numeric_limits<std::int64_t>::max()
				: static_cast<std::int64_t>(std::numeric_limits<E>::max());
		element = static_cast<E>(arrayElementInteger(state, valueIndex, min, max));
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
	              "luacpp: ArrayView<T> needs an arithmetic element type");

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
	friend struct Stack<ArrayView<T>>;
	std::shared_ptr<const detail::ArrayViewSource> m_source;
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
		              "luacpp: an ArrayView cannot be read back from Lua");
	}
	template <typename U = T>
	static std::optional<ArrayView<U>> tryGet(lua_State*, int) {
		static_assert(detail::dependent_false_v<U>,
		              "luacpp: an ArrayView cannot be read back from Lua");
	}
};

} // namespace Lua

#endif // LUACPP_ARRAYVIEW_HPP
