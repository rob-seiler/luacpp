#ifndef LUACPP_ARRAYVIEW_HPP
#define LUACPP_ARRAYVIEW_HPP

#include "Stack.hpp"
#include "detail/TypeTraits.hpp"

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

struct lua_State;

namespace Lua {

namespace detail {

// State shared by all C++ copies of an ArrayView. Lua holds it weakly: when
// the last C++ copy is gone, every access from Lua raises an error.
struct ArrayViewSource {
	const void* data;
	std::size_t size;
	void (*pushAt)(lua_State*, const void* data, std::size_t index);
};

// Pushes the Lua side of a view (userdata, metatable "luacpp.arrayview").
// Defined in src/ArrayView.cpp.
void pushArrayView(lua_State* state, const std::shared_ptr<const ArrayViewSource>& source);

template <typename T>
void pushArrayElement(lua_State* state, const void* data, std::size_t index) {
	Stack<T>::push(state, static_cast<const T*>(data)[index]);
}

template <typename C, typename T, typename = void>
struct is_contiguous_of : std::false_type {};

template <typename C, typename T>
struct is_contiguous_of<C, T, std::void_t<decltype(std::declval<const C&>().data()),
                                          decltype(std::declval<const C&>().size())>>
	: std::is_convertible<decltype(std::declval<const C&>().data()), const T*> {};

} // namespace detail

/**
 * @brief Read-only, zero-copy view of a contiguous C++ buffer for Lua.
 *
 * Lua sees a userdata indexed like an array: `v[1]` .. `v[#v]`, `ipairs(v)`;
 * indices outside the range give nil, assignments raise an error. Elements
 * are read from the buffer on access, nothing is copied.
 *
 * The view is valid while any C++ copy of it exists; after that, every
 * access from Lua raises an error instead of reading freed memory. Passed as
 * a temporary, it lives exactly as long as the call:
 *
 * @code
 * std::vector<double> curve = measure();
 * lua.executeFunction("analyze", Lua::ArrayView<double>(curve));
 * // Lua: function analyze(c) for i, y in ipairs(c) do ... end end
 * @endcode
 *
 * The buffer itself must outlive every C++ copy of the view.
 */
template <typename T>
class ArrayView {
	static_assert(std::is_arithmetic_v<T>,
	              "luacpp: ArrayView<T> needs an arithmetic element type");

public:
	ArrayView(const T* data, std::size_t size)
		: m_source(std::make_shared<detail::ArrayViewSource>(
			  detail::ArrayViewSource{data, size, &detail::pushArrayElement<T>})) {}

	/// Any contiguous container with data()/size() (std::vector, std::array, ...).
	template <typename Container,
	          typename = std::enable_if_t<detail::is_contiguous_of<Container, T>::value>>
	ArrayView(const Container& container) : ArrayView(container.data(), container.size()) {}

	template <std::size_t N>
	ArrayView(const T (&array)[N]) : ArrayView(array, N) {}

	const T* data() const noexcept { return static_cast<const T*>(m_source->data); }
	std::size_t size() const noexcept { return m_source->size; }

private:
	friend struct Stack<ArrayView<T>>;
	std::shared_ptr<const detail::ArrayViewSource> m_source;
};

/// Pushes the view (see ArrayView). Reading a view back from Lua is not supported.
template <typename T>
struct Stack<ArrayView<T>> {
	static void push(lua_State* state, const ArrayView<T>& view) {
		detail::pushArrayView(state, view.m_source);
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
