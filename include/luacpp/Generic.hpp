#ifndef GENERIC_HPP
#define GENERIC_HPP

#include "Type.hpp"
#include "Basics.hpp"
#include "detail/Convert.hpp"
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>

struct lua_State;

namespace Lua {

class State;

class Generic {
public:
	using Value = std::variant<std::nullptr_t, bool, int64_t, double, std::string, void*, std::map<Generic, Generic>>;

	enum class ErrorCode {
		NoError,
		NoTable,
		TypeNotSupported
	};

	Generic();

	template<typename T, typename = std::enable_if_t<std::is_integral<T>::value>>
	Generic(T val) : m_value(static_cast<int64_t>(val)), m_type(Type::Number) { }
	Generic(bool val) : m_value(val), m_type(Type::Boolean) { }
	Generic(float val) : m_value(static_cast<double>(val)), m_type(Type::Number) { }
	Generic(double val) : m_value(val), m_type(Type::Number) { }
	/// A null pointer is nil, like Generic(nullptr).
	Generic(const char* val)
	    : m_value(val != nullptr ? Value(std::string(val)) : Value(nullptr)),
	      m_type(val != nullptr ? Type::String : Type::Nil) { }
	Generic(const std::string& val) : m_value(val), m_type(Type::String) { }
	Generic(void* val) : m_value(val), m_type(Type::LightUserData) { }
	Generic(std::nullptr_t) : m_value(nullptr), m_type(Type::Nil) { }
	Generic(std::map<Generic, Generic> val) : m_value(val), m_type(Type::Table) { }
	Generic(const Generic& other) : m_value(other.m_value), m_type(other.m_type) { }

	/**
	 * @brief The value as T. A Lua number keeps its subtype (isInteger /
	 *        isDouble); get converts between them when the value fits: an
	 *        integer to a floating-point T, a float with an exact integer
	 *        value to an integral T. A number that does not fit T throws
	 *        std::out_of_range; any other type mismatch throws
	 *        std::bad_variant_access.
	 */
	template <typename T>
	T get() const {
		if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
			return numberAs<T>();
		} else {
			return std::get<T>(m_value);
		}
	}

	Generic get(Generic key) const {
		if (m_type != Type::Table) {
			return Generic();
		}
		return std::get<std::map<Generic, Generic>>(m_value).at(key);
	}

	template <typename T>
	void set(T val) {
		m_value = val;
		m_type = Basics::getTypeFor<T>();
	}

	Type getType() const { return m_type; }

	std::string toString() const;

	static Generic fromStack(int index, State& state);
	static Generic fromStack(int index, lua_State* state);

	/**
	 * @brief Pushes the Generic object onto the Lua stack; a table as a new
	 *        table (nested tables too). Throws std::invalid_argument for a
	 *        nil or NaN key in a table.
	 */
	static ErrorCode toStack(const Generic& generic, State& state);
	static ErrorCode toStack(const Generic& generic, lua_State* state);

	bool isInteger() const;
	bool isDouble() const;
	bool isTable() const;
	bool operator==(const Generic& other) const;
	bool operator<(const Generic& other) const;
	Generic& operator=(const Generic& other);

private:
	template <typename T>
	T numberAs() const {
		if (const auto* i = std::get_if<int64_t>(&m_value)) {
			if constexpr (std::is_floating_point_v<T>) {
				return static_cast<T>(*i);
			} else {
				constexpr detail::IntegerRange range = detail::integerRange<T>();
				if (*i < range.min || *i > range.max) {
					throw std::out_of_range("Lua::Generic: integer out of range");
				}
				return static_cast<T>(*i);
			}
		}
		const double d = std::get<double>(m_value);
		if constexpr (std::is_floating_point_v<T>) {
			if (std::isfinite(d) && std::fabs(d) > detail::floatLimit<T>()) {
				throw std::out_of_range("Lua::Generic: number out of range");
			}
			return static_cast<T>(d);
		} else {
			std::int64_t i = 0;
			if (!detail::doubleToInteger(d, detail::integerRange<T>(), i)) {
				throw std::out_of_range("Lua::Generic: number has no integer representation in range");
			}
			return static_cast<T>(i);
		}
	}

	Value m_value;
	Type m_type;
};

template <>
inline const std::map<Generic, Generic>& Generic::get<const std::map<Generic, Generic>&>() const {
	return std::get<std::map<Generic, Generic>>(m_value);
}

namespace detail {
/// Copies the table at @p index (nested tables included). Entries with a
/// function, userdata or thread key are skipped (no Generic form); such
/// values read as nil. Throws
/// std::runtime_error for nesting deeper than 100 levels, which covers
/// cycles (t.self = t has no finite copy). @p depth: nesting so far.
std::map<Generic, Generic> readGenericTable(lua_State* state, int index, int depth = 0);
} // namespace detail

} // namespace Lua

#endif // GENERIC_HPP