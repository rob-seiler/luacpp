#ifndef LUAEMBED_DETAIL_TYPENAME_HPP
#define LUAEMBED_DETAIL_TYPENAME_HPP

// Compile-time, compiler-independent type names for metatable registry keys.
//
// The default metatable name used to be typeid(T).name(), which is not
// portable: MSVC yields "struct myns::Grid", GCC/Clang a mangled "N4myns4"
// string. A host and a plugin built with different compilers around the same
// lua_State would then disagree on the registry key and fail to recognize
// each other's bound types. Parsing the compiler's function signature macro
// at compile time (the entt/ctti technique) yields the same qualified name
// ("myns::Grid") on MSVC, GCC and Clang.
//
// Always-defined capability macro in the spirit of Config.hpp: 0 only on
// exotic compilers, where the old typeid behavior is kept (per-compiler
// stable) instead of hard-failing the C++17 baseline promise.
//
// GCC < 9 does not allow __PRETTY_FUNCTION__ in constant expressions, so it
// takes the typeid path too (metatable names are then GCC-specific, which
// only matters when mixing compilers around one lua_State).
#ifndef LUAEMBED_HAS_STABLE_TYPENAME
#	if defined(__GNUC__) && !defined(__clang__) && __GNUC__ < 9
#		define LUAEMBED_HAS_STABLE_TYPENAME 0
#	elif defined(__clang__) || defined(__GNUC__) || defined(_MSC_VER)
#		define LUAEMBED_HAS_STABLE_TYPENAME 1
#	else
#		define LUAEMBED_HAS_STABLE_TYPENAME 0
#	endif
#endif

#include <array>
#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>
#if !LUAEMBED_HAS_STABLE_TYPENAME
#	include <string>
#	include <typeinfo>
#	if defined(__GNUC__) || defined(__clang__)
#		include <cstdlib>
#		include <cxxabi.h>
#	endif
#endif

namespace Lua {

/**
 * @brief Gives a bound class another metatable name than the default.
 *
 * The default is "luaembed." + the qualified C++ type name (e.g.
 * "luaembed.myns::Grid"), identical across MSVC/GCC/Clang for named,
 * non-template types, so hosts and plugins built with different compilers
 * agree on it. Template instantiations and types in anonymous namespaces are
 * named per compiler only; binding two different anonymous-namespace types of
 * the same name in one lua_State throws std::logic_error. Name such types:
 *
 * @code
 * template <>
 * struct Lua::TypeName<myns::Grid> {
 *     static constexpr const char* value = "luaembed.Grid";
 * };
 * @endcode
 *
 * LuaEmbed asks for the name wherever a T goes to or comes from Lua: put the
 * specialization next to the class, visible in every translation unit that
 * does so. See docs/class-binding.md.
 */
template <typename T>
struct TypeName {};

namespace detail {

// Guards the shared Lua registry namespace against collisions with metatables
// users create via State::createMetaTable: with readable default names a
// clash becomes plausible ("Vec"), with the prefix it is not ("luaembed.Vec").
// A dot rather than a colon, so the default tostring output reads
// "luaembed.Vec: 0x..." instead of a double-colon "luaembed:Vec: 0x...".
inline constexpr std::string_view MetatableNamePrefix = "luaembed.";

#if LUAEMBED_HAS_STABLE_TYPENAME

template <typename T>
constexpr std::string_view rawSignature() noexcept {
	// __clang__ first: clang-cl also defines _MSC_VER but produces the
	// clang-shaped "[T = ...]" signature, not MSVC's.
#if defined(__clang__) || defined(__GNUC__)
	return __PRETTY_FUNCTION__;
#else
	return __FUNCSIG__;
#endif
}

// The type name is cut out of the signature purely positionally, with
// `double` as the probe (spelled identically, and exactly once, in all three
// compilers' signature shapes). This sidesteps every per-compiler quirk —
// MSVC's angle brackets in the return type, GCC's trailing alias expansion,
// calling-convention noise — because those are constant across instantiations.
constexpr std::size_t signaturePrefixLength() noexcept {
	return rawSignature<double>().find("double");
}

constexpr std::size_t signatureSuffixLength() noexcept {
	return rawSignature<double>().size() - signaturePrefixLength()
	     - std::string_view("double").size();
}

template <typename T>
constexpr std::string_view typeName() noexcept {
	std::string_view name = rawSignature<T>();
	name.remove_prefix(signaturePrefixLength());
	name.remove_suffix(signatureSuffixLength());
	// MSVC prints elaborated type specifiers ("struct myns::Grid"); strip the
	// leading keyword so all compilers agree. Only at the start — keywords
	// inside template arguments stay, template names are per-compiler only.
	constexpr std::string_view keywords[] = {
	    "enum class ", "enum struct ", "enum ", "class ", "struct ", "union "};
	for (std::string_view kw : keywords) {
		if (name.size() > kw.size() && name.compare(0, kw.size(), kw) == 0) {
			name.remove_prefix(kw.size());
			break;
		}
	}
	return name;
}

// Tripwire: if a future compiler ships an unexpected signature shape, fail
// loudly at compile time instead of silently corrupting registry keys. The
// named probe exercises the fragile paths the `int` case cannot — leading
// keyword stripping (MSVC "struct ...") and "::" qualification.
namespace typename_selftest { struct Probe {}; }

// The exact namespace qualification a compiler prints is NOT portable — GCC
// omits the namespace the type shares with rawSignature (so it emits
// "typename_selftest::Probe", MSVC the fully-qualified name) — so assert the
// invariants that must hold everywhere, not an exact string.
constexpr bool probeExtractionValid(std::string_view n) noexcept {
	return n.find("::") != std::string_view::npos &&           // qualification survived
	       !(n.size() >= 7 && n.substr(0, 7) == "struct ") &&  // leading keyword stripped
	       n.size() >= 7 && n.substr(n.size() - 7) == "::Probe"; // type name intact
}

static_assert(typeName<int>() == std::string_view("int"),
              "luaembed: type-name extraction broke on this compiler");
static_assert(probeExtractionValid(typeName<typename_selftest::Probe>()),
              "luaembed: type-name keyword-stripping/qualification broke on this compiler");

// The Lua C API needs a NUL-terminated const char*, so the prefixed name is
// materialized into per-type static storage at compile time.
template <typename T>
class MetatableNameStorage {
	static constexpr std::string_view name = typeName<T>();

	template <std::size_t... P, std::size_t... N>
	static constexpr std::array<char, sizeof...(P) + sizeof...(N) + 1>
	build(std::index_sequence<P...>, std::index_sequence<N...>) noexcept {
		return {{MetatableNamePrefix[P]..., name[N]..., '\0'}};
	}

public:
	static constexpr auto value =
	    build(std::make_index_sequence<MetatableNamePrefix.size()>{},
	          std::make_index_sequence<name.size()>{});
};

/// Default metatable registry key for T: "luaembed." + qualified type name,
/// identical across MSVC/GCC/Clang for named, non-template types.
template <typename T>
constexpr const char* metatableNameFor() noexcept {
	return MetatableNameStorage<T>::value.data();
}

#else // !LUAEMBED_HAS_STABLE_TYPENAME

// typeid name, made readable (it also appears in error messages): demangled
// on GCC/Clang, MSVC's "struct "/"class "/"enum " prefix dropped. Stable per
// compiler, not across compilers.
inline std::string readableTypeName(const char* raw) {
#if defined(__GNUC__) || defined(__clang__)
	int status = 0;
	char* demangled = abi::__cxa_demangle(raw, nullptr, nullptr, &status);
	if (status == 0 && demangled != nullptr) {
		std::string result(demangled);
		std::free(demangled);
		return result;
	}
#endif
	std::string_view name(raw);
	for (std::string_view prefix : {"class ", "struct ", "enum ", "union "}) {
		if (name.substr(0, prefix.size()) == prefix) {
			name.remove_prefix(prefix.size());
			break;
		}
	}
	return std::string(name);
}

// Compilers without a constexpr function signature (GCC < 9, exotic ones):
// typeid-based, prefixed the same way so observable behavior is uniform.
template <typename T>
const char* metatableNameFor() {
	static const std::string name =
	    std::string(MetatableNamePrefix) + readableTypeName(typeid(T).name());
	return name.c_str();
}

#endif // LUAEMBED_HAS_STABLE_TYPENAME

template <typename T, typename = void>
struct has_type_name : std::false_type {};
template <typename T>
struct has_type_name<T, std::void_t<decltype(TypeName<T>::value)>> : std::true_type {};

/// Metatable registry key of the bound class T: TypeName<T>::value if given,
/// else the default name.
template <typename T>
const char* metatableName() {
	if constexpr (has_type_name<T>::value) {
		return TypeName<T>::value;
	} else {
		return metatableNameFor<T>();
	}
}

} // namespace detail
} // namespace Lua

#endif // LUAEMBED_DETAIL_TYPENAME_HPP
