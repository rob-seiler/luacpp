#pragma once

#include <string>
#include <string_view>

namespace Lua {
namespace detail {

/**
 * @brief A name parameter that reaches the Lua C API NUL-terminated.
 *
 * lua_getglobal / lua_getfield read up to the terminating NUL, but a
 * std::string_view need not have one (substr, a view into a buffer).
 * Converts implicitly from what callers pass: a C string or std::string is
 * used as is (no copy on the hot path), a std::string_view is copied.
 * Lives only as a parameter (bound to a temporary for the call).
 */
class CString {
public:
	CString(const char* text) noexcept : m_ptr(text) {}                // NOLINT(*-explicit-constructor)
	CString(const std::string& text) noexcept : m_ptr(text.c_str()) {} // NOLINT(*-explicit-constructor)
	CString(std::string_view text) : m_copy(text), m_ptr(m_copy.c_str()) {} // NOLINT(*-explicit-constructor)
	CString(const CString&) = delete;
	CString& operator=(const CString&) = delete;
	~CString() = default;

	const char* get() const noexcept { return m_ptr; }
	std::string_view view() const noexcept { return m_ptr; }

private:
	std::string m_copy;
	const char* m_ptr;
};

} // namespace detail
} // namespace Lua
