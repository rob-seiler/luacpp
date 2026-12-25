#ifndef LUAEMBED_METATABLE_HPP
#define LUAEMBED_METATABLE_HPP

#include "State.hpp"
#include "Table.hpp"
#include "Basics.hpp"
#include "detail/CallGuard.hpp"
#include "detail/PushResult.hpp"
#include "detail/TypeName.hpp"
#include "detail/UserDataRef.hpp"
#include "Synchronize.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <utility>
#include <string>
#include <string_view>
#include <stdexcept>
#include "detail/OperatorTraits.hpp"

namespace Lua {


namespace detail {
/**
 * @brief Safely retrieves and validates typed userdata from the Lua stack
 * @tparam T The expected userdata type
 * @param lvm The Lua state
 * @param index Stack index of the value to check
 * @return Pointer to the validated userdata of type T
 *
 * @note This function does a keyed lookup of T's type (not a name-based
 *       luaL_checkudata), then accepts registered derived types via the
 *       inheritance cast (Bind::base):
 *       - Validates the value is userdata of T or of a type derived from T
 *       - On success: returns a valid pointer (NEVER nullptr)
 *       - On failure: raises a Lua error via longjmp (NEVER returns)
 *
 * @note Therefore, nullptr checks after calling this function are unnecessary.
 *       If the function returns, the pointer is guaranteed to be valid.
 *
 * @note Error Handling: Type mismatches automatically generate Lua errors with
 *       descriptive messages. These errors propagate through Lua's error handling
 *       system and can be caught at the script level with pcall() or will be
 *       returned as error codes from State::loadAndExecuteScript().
 *
 * Example:
 * @code
 * // In C++ callback:
 * T* obj = checkUserData<T>(lvm, 1);
 * // No null check needed - if we reach here, obj is valid
 * obj->doSomething();
 *
 * // In Lua (error handling):
 * local success, err = pcall(function()
 *     myCppFunction(wrongType) -- Will error if types don't match
 * end)
 * if not success then
 *     print("Type error: " .. err)
 * end
 * @endcode
 */
template <typename T>
T* checkUserData(lua_State* lvm, int index) {
	// Exact type first, then registered derived types (Bind::base). Resolves
	// owned and reference layouts alike; never nullptr (raises instead).
	return checkUserDataAs<T>(lvm, index, Metatable<T>::metatableName());
}

// pushResult lives in detail/PushResult.hpp — included above so the operator
// wrappers below can use it without a Metatable<T>-self-include cycle.

// ----------------------------------------------------------------------------
// Binary arithmetic operator dispatch
// ----------------------------------------------------------------------------
// Each Op tag bundles three pieces:
//   - a SFINAE-friendly templated apply(a, b),
//   - the metatable slot to register on,
//   - the error message for "no matching operand types".
//
// registerBinaryOp<T, Op> generates a single lua_CFunction that dispatches
// among the three runtime operand-type combinations (T,T / T,Scalar /
// Scalar,T), enabling each branch only if the corresponding C++ expression
// is well-formed at compile time. Scalar is the Lua number operand's C++
// type: double for arithmetic, int64_t for bitwise operators (Lua's bitwise
// operators work on integers; a float with an exact integer value converts).

struct AddOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a + b) { return a + b; }
	using Scalar = double;
	static constexpr const char* slot = State::MetaTable::Addition;
	static constexpr const char* errorMsg = "operator+: invalid operand types";
};

struct SubOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a - b) { return a - b; }
	using Scalar = double;
	static constexpr const char* slot = State::MetaTable::Subtraction;
	static constexpr const char* errorMsg = "operator-: invalid operand types";
};

struct MulOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a * b) { return a * b; }
	using Scalar = double;
	static constexpr const char* slot = State::MetaTable::Multiplication;
	static constexpr const char* errorMsg = "operator*: invalid operand types";
};

struct DivOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a / b) { return a / b; }
	using Scalar = double;
	static constexpr const char* slot = State::MetaTable::Division;
	static constexpr const char* errorMsg = "operator/: invalid operand types";
};

// Bitwise operators (Lua 5.3+ integer semantics on the Lua side).
struct BandOp {
	using Scalar = std::int64_t;
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a & b) { return a & b; }
	static constexpr const char* slot = State::MetaTable::BitwiseAnd;
	static constexpr const char* errorMsg = "operator&: invalid operand types";
};

struct BorOp {
	using Scalar = std::int64_t;
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a | b) { return a | b; }
	static constexpr const char* slot = State::MetaTable::BitwiseOr;
	static constexpr const char* errorMsg = "operator|: invalid operand types";
};

struct BxorOp {
	using Scalar = std::int64_t;
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a ^ b) { return a ^ b; }
	static constexpr const char* slot = State::MetaTable::BitwiseXor;
	static constexpr const char* errorMsg = "operator^ (Lua ~): invalid operand types";
};

struct ShlOp {
	using Scalar = std::int64_t;
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a << b) { return a << b; }
	static constexpr const char* slot = State::MetaTable::LeftShift;
	static constexpr const char* errorMsg = "operator<<: invalid operand types";
};

struct ShrOp {
	using Scalar = std::int64_t;
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a >> b) { return a >> b; }
	static constexpr const char* slot = State::MetaTable::RightShift;
	static constexpr const char* errorMsg = "operator>>: invalid operand types";
};

// Reads the Lua number operand at @p index as Scalar. For integers, a float
// without an exact integer representation raises Lua's usual error.
template <typename Scalar>
Scalar readScalarOperand(lua_State* lvm, int index) {
	if constexpr (std::is_floating_point_v<Scalar>) {
		return static_cast<Scalar>(Basics::asNumber(lvm, index));
	} else {
		if (Basics::isInteger(lvm, index)) return Basics::asInteger(lvm, index);
		const double d = Basics::asNumber(lvm, index);
		// Same range check as Lua's float->integer conversion.
		if (d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
			const auto i = static_cast<std::int64_t>(d);
			if (static_cast<double>(i) == d) return i;
		}
		Basics::error(lvm, "number has no integer representation");
		return 0;
	}
}

// Integer operand handed to an arithmetic operator that takes only an
// integral parameter (the int64_t read of a Lua number). The narrowing to the
// operator's own parameter type happens here, explicitly and range-checked,
// so no implicit int64_t -> int conversion (MSVC C4244) occurs in apply().
struct IntegerOperand {
	std::int64_t value;
	template <typename U, typename = std::enable_if_t<std::is_integral_v<U>>>
	operator U() const {
		const auto r = static_cast<U>(value);
		bool ok = static_cast<std::int64_t>(r) == value;
		if constexpr (std::is_unsigned_v<U>) ok = ok && value >= 0;
		if (!ok)
			throw std::range_error("number has no integer representation in operator parameter type");
		return r;
	}
};

template <typename A, typename B, typename Op, typename = void>
struct can_apply : std::false_type { };

// Cross-type guard: for A != B, require that neither operand is implicitly
// convertible to the other. This blocks the case where a user type with an
// implicit constructor (e.g. `Vector(float,float)`) makes `Vector + double`
// well-formed only via `double -> Vector` conversion. Such a branch would
// silently construct a Vector from a number and also surface as a C4244
// narrowing warning inside the apply body. Users who want a real mixed-type
// operator should either mark their ctor `explicit` or specialize Metatable.
template <typename A, typename B, typename Op>
struct can_apply<A, B, Op,
                 std::void_t<decltype(Op::apply(std::declval<A>(), std::declval<B>()))>>
	: std::bool_constant<
		std::is_same_v<A, B>
		|| (!std::is_convertible_v<B, A> && !std::is_convertible_v<A, B>)
	  > { };

// Probes converting only to a floating-point / integral type (never across the
// two): `can_apply` with a probe tells whether the operator takes that kind of
// scalar parameter directly, not through a double -> int conversion.
struct FloatProbe {
	template <typename U, typename = std::enable_if_t<std::is_floating_point_v<U>>>
	operator U() const;
};
struct IntProbe {
	template <typename U, typename = std::enable_if_t<std::is_integral_v<U>>>
	operator U() const;
};

// C++ type the Lua number operand is read as: Op::Scalar when the operator
// takes that kind of parameter; for arithmetic ops on an operator taking only
// an integral type, int64_t (checked read: 2.5 raises instead of truncating).
// void if the operator takes no scalar.
template <typename T, typename Op, bool TLeft>
struct scalar_operand {
	template <typename P>
	static constexpr bool ok = TLeft ? can_apply<T, P, Op>::value : can_apply<P, T, Op>::value;
	static auto pick() {
		if constexpr (std::is_floating_point_v<typename Op::Scalar>) {
			// Several floating-point overloads (float and double) make
			// FloatProbe ambiguous; Op::Scalar itself still selects one.
			if constexpr (ok<FloatProbe> || (!ok<IntProbe> && ok<typename Op::Scalar>))
				return typename Op::Scalar{};
			else if constexpr (ok<IntProbe>) return std::int64_t{};
		} else {
			if constexpr (ok<typename Op::Scalar>) return typename Op::Scalar{};
		}
	}
	using type = decltype(pick());
};

template <typename T, typename Op, bool TLeft>
inline constexpr bool has_scalar_operand_v =
	!std::is_void_v<typename scalar_operand<T, Op, TLeft>::type>;

// Converts to nothing: an operator accepting it is a template (or takes any
// type), so an IntegerOperand would be deduced as its parameter type.
struct OpaqueProbe {};

// Hands the int64_t read of a Lua number to the operator. When the operator's
// parameter is integral it goes through IntegerOperand, so a narrower type
// (int, uint32_t) is range-checked instead of silently truncated
// (`f << 0x100000001` must not shift by 1). Raw int64_t when the parameter
// is not a single integral type (template operator, several integral
// overloads — then int64_t itself must match exactly).
template <typename Op, typename T, bool TLeft, typename Scalar>
auto wrapScalarOperand(Scalar v) {
	using Probe = scalar_operand<T, Op, TLeft>;
	// A float Op::Scalar reads an integer only for an operator taking an
	// integral type (scalar_operand); an integral one needs the probes.
	if constexpr (std::is_integral_v<Scalar> &&
	              (std::is_floating_point_v<typename Op::Scalar> ||
	               (Probe::template ok<IntProbe> && !Probe::template ok<OpaqueProbe>))) {
		return IntegerOperand{v};
	} else {
		return v;
	}
}

template <typename T, typename Op>
void registerBinaryOp(Table& mt) {
	static constexpr bool hasRhs = has_scalar_operand_v<T, Op, true>;
	static constexpr bool hasLhs = has_scalar_operand_v<T, Op, false>;
	if constexpr (can_apply<T, T, Op>::value || hasRhs || hasLhs) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			return detail::callCatching(lvm, [lvm]() -> int {
				detail::CallState L(lvm);
				Type t1 = Basics::getType(lvm, 1);
				Type t2 = Basics::getType(lvm, 2);
				if constexpr (can_apply<T, T, Op>::value) {
					if (t1 == Type::UserData && t2 == Type::UserData) {
						T* a = checkUserData<T>(lvm, 1);
						T* b = checkUserData<T>(lvm, 2);
						[[maybe_unused]] auto lock = lockObjects(*a, *b);
						pushResult(L, Op::apply(*a, *b));
						return 1;
					}
				}
				if constexpr (hasRhs) {
					if (t1 == Type::UserData && t2 == Type::Number) {
						using Scalar = typename scalar_operand<T, Op, true>::type;
						T* a = checkUserData<T>(lvm, 1);
						Scalar b = readScalarOperand<Scalar>(lvm, 2);
						[[maybe_unused]] auto lock = lockObject(*a);
						pushResult(L, Op::apply(*a, wrapScalarOperand<Op, T, true>(b)));
						return 1;
					}
				}
				if constexpr (hasLhs) {
					if (t1 == Type::Number && t2 == Type::UserData) {
						using Scalar = typename scalar_operand<T, Op, false>::type;
						Scalar a = readScalarOperand<Scalar>(lvm, 1);
						T* b = checkUserData<T>(lvm, 2);
						[[maybe_unused]] auto lock = lockObject(*b);
						pushResult(L, Op::apply(wrapScalarOperand<Op, T, false>(a), *b));
						return 1;
					}
				}
				return Basics::error(lvm, Op::errorMsg);
			});
		};
		mt.setElement(Op::slot, func);
	}
}

template <typename T>
void registerBitwiseNot(Table& mt) {
	if constexpr (has_bitwise_not_operator<T>::value) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			return detail::callCatching(lvm, [lvm]() -> int {
				T* obj = checkUserData<T>(lvm, 1);
				[[maybe_unused]] auto lock = lockObject(*obj);
				detail::CallState L(lvm);
				pushResult(L, ~(*obj));
				return 1;
			});
		};
		mt.setElement(State::MetaTable::BitwiseNot, func);
	}
}

template <typename T>
void registerUnaryMinus(Table& mt) {
	if constexpr (has_unary_minus_operator<T>::value) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			return detail::callCatching(lvm, [lvm]() -> int {
				State L(lvm);
				T* obj = checkUserData<T>(lvm, 1);
				[[maybe_unused]] auto lock = lockObject(*obj);
				T result = -(*obj);
				Metatable<T>::create(L, result);
				return 1;
			});
		};
		mt.setElement(State::MetaTable::UnaryMinus, func);
	}
}

// ----------------------------------------------------------------------------
// Comparison operator dispatch
// ----------------------------------------------------------------------------
// Same Op-tag pattern as the binary arithmetic ops, but the result is always
// pushed as a Lua boolean and only the (T, T) operand combination is dispatched.
// Lua 5.5 calls __eq for any two userdata (the first operand's metamethod,
// else the second's): a value of another class compares unequal. __lt/__le
// are called for any operand types: a mismatch raises from checkUserData<T>.
// The tags' `errorMsg` is not surfaced; it keeps the tag shape uniform.
struct EqOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a == b) { return a == b; }
	static constexpr const char* slot = State::MetaTable::Equal;
	static constexpr const char* errorMsg = "operator==: invalid operand types";
};

struct LtOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a < b) { return a < b; }
	static constexpr const char* slot = State::MetaTable::LessThan;
	static constexpr const char* errorMsg = "operator<: invalid operand types";
};

struct LeOp {
	template <typename A, typename B>
	static auto apply(const A& a, const B& b) -> decltype(a <= b) { return a <= b; }
	static constexpr const char* slot = State::MetaTable::LessThanOrEqual;
	static constexpr const char* errorMsg = "operator<=: invalid operand types";
};

template <typename T, typename Op>
void registerComparison(Table& mt) {
	if constexpr (can_apply<T, T, Op>::value) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			return detail::callCatching(lvm, [lvm]() -> int {
				if constexpr (std::is_same_v<Op, EqOp>) {
					// Lua calls __eq for any two userdata (the first operand's,
					// else the second's): another class is simply not equal.
					const char* name = Metatable<T>::metatableName();
					if (testUserDataAs<T>(lvm, 1, name) == nullptr ||
					    testUserDataAs<T>(lvm, 2, name) == nullptr) {
						Basics::pushBoolean(lvm, false);
						return 1;
					}
				}
				T* lhs = checkUserData<T>(lvm, 1);
				T* rhs = checkUserData<T>(lvm, 2);
				[[maybe_unused]] auto lock = lockObjects(*lhs, *rhs);
				Basics::pushBoolean(lvm, static_cast<bool>(Op::apply(*lhs, *rhs)));
				return 1;
			});
		};
		mt.setElement(Op::slot, func);
	}
}

template <typename T>
void registerToString(Table& mt) {
	if constexpr (has_to_string<T>::value) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			return detail::callCatching(lvm, [lvm]() -> int {
				State L(lvm);
				T* obj = checkUserData<T>(lvm, 1);
				[[maybe_unused]] auto lock = lockObject(*obj);
				std::string result = obj->toString();
				L.pushToStack(result.c_str());
				return 1;
			});
		};
		mt.setElement(State::MetaTable::Tostring, func);
	}
}

/**
 * @brief Register __gc metamethod for types with non-trivial destructors
 * @tparam T The type to register destructor for
 * @param mt The metatable to register in
 *
 * This function automatically registers a garbage collection handler that
 * properly calls the C++ destructor when Lua's garbage collector runs.
 * Only registers for types that need explicit destruction.
 */
template <typename T>
void registerGC(Table& mt) {
	// Only register __gc for types with non-trivial destructors
	if constexpr (!std::is_trivially_destructible_v<T>) {
		int (*func)(lua_State*) = [](lua_State* lvm) -> int {
			// A script can reach this function (getmetatable(obj).__gc) and
			// call it with any value, or twice: destroy only when Lua's GC
			// finalizes a userdata of this type. Reference userdata share
			// this metatable but own nothing — only the owned layout runs the
			// destructor.
			if (!calledAsFinalizer(lvm) || !hasMetatable(lvm, 1, Metatable<T>::metatableName()) ||
			    !ownsObject<T>(lvm, 1)) {
				return 0;
			}
			T* obj = static_cast<T*>(Basics::asUserData(lvm, 1));
			if (obj != nullptr) {
				// Explicitly call destructor (placement delete)
				obj->~T();
			}
			// A finalizer that runs later (Lua finalizes newest first) can
			// still reach this userdata: without its metatable every access
			// is a Lua error instead of a call on the destroyed object.
			Basics::removeMetatable(lvm, 1);
			return 0;
		};
		mt.setElement(State::MetaTable::GC, func);
	}
}

template <typename T>
void registerOperators(Table& mt) {
	registerBinaryOp<T, AddOp>(mt);
	registerBinaryOp<T, SubOp>(mt);
	registerBinaryOp<T, MulOp>(mt);
	registerBinaryOp<T, DivOp>(mt);
	registerUnaryMinus<T>(mt);
	registerBinaryOp<T, BandOp>(mt);
	registerBinaryOp<T, BorOp>(mt);
	registerBinaryOp<T, BxorOp>(mt);
	registerBinaryOp<T, ShlOp>(mt);
	registerBinaryOp<T, ShrOp>(mt);
	registerBitwiseNot<T>(mt);
	registerComparison<T, EqOp>(mt);
	registerComparison<T, LtOp>(mt);
	registerComparison<T, LeOp>(mt);
	registerToString<T>(mt);
}

// Whether a default metatable name names a type in an anonymous namespace,
// in the spelling of each compiler: Clang and demangled typeid names
// "(anonymous namespace)", GCC's __PRETTY_FUNCTION__ "{anonymous}", MSVC's
// typeid "`anonymous namespace'" and __FUNCSIG__ "`anonymous-namespace'",
// and "_GLOBAL__N" in a mangled typeid name. A name
// that merely contains "anonymous" (ns::anonymous_id) is a named type.
inline bool namesAnonymousNamespace(std::string_view name) noexcept {
	constexpr std::string_view markers[] = {
	    "(anonymous namespace)", "{anonymous}", "`anonymous namespace'", "`anonymous-namespace'",
	    "_GLOBAL__N"};
	return std::any_of(std::begin(markers), std::end(markers), [name](std::string_view marker) {
		return name.find(marker) != std::string_view::npos;
	});
}

template <typename T>
void registerDefaultMetatable(State& state) {
	// Types in anonymous namespaces of different translation units get the
	// same default name; a shared metatable would mix up their userdata and
	// destructors. (Other same-name/different-key cases are the same type in
	// host and plugin binaries and are fine.)
	if (namesAnonymousNamespace(Metatable<T>::metatableName()) &&
	    !claimMetatableName(state.getState(), Metatable<T>::metatableName(), typeKey<T>())) {
		throw std::logic_error(
			std::string("luaembed: metatable name '") + Metatable<T>::metatableName() +
			"' is already registered for a different type (types in anonymous namespaces "
			"share a name). Specialize Lua::Metatable<T> with an explicit metatableName().");
	}
	state.createMetaTable(Metatable<T>::metatableName(), [](Table& mt) {
		registerOperators<T>(mt);
		registerGC<T>(mt);
		// getmetatable(obj) returns false: a script cannot edit the class's
		// methods for every later script (debug.getmetatable still can).
		mt.setElement("__metatable", false);
	});
}
} // namespace detail

template <typename T>
struct Metatable;

/**
 * @brief What LuaEmbed does for a bound class unless told otherwise, and the
 *        base for a binding class that describes one:
 *
 *     struct VecBinding : Lua::DefaultMetatable<Vec> {
 *         static void registerMetatable(Lua::State& lua) {
 *             DefaultMetatable::registerMetatable(lua); // operators, destructor
 *             lua.binding.constructor<Vec, double, double>("Vec");
 *             lua.binding.method<Vec, &Vec::length>("length");
 *         }
 *     };
 *     lua.binding.add<VecBinding>();
 *
 * A binding class is an ordinary class: only the code that registers it has to
 * see it. Everything else finds the class through the VM.
 */
template <typename T>
struct DefaultMetatable {
	static const char* metatableName() { return detail::metatableNameFor<T>(); }

	/// Create the metatable: the operators T has, toString(), the destructor.
	static void registerMetatable(State& state) {
		detail::registerDefaultMetatable<T>(state);
	}

	/// Construct a T in a new userdata on the stack, with its metatable.
	/// Throws std::logic_error if T's metatable is not registered.
	template <typename... Args>
	static T* create(State& state, Args&&... args) {
		// Metatable first: an object that exists has its __gc (#73).
		const int base = state.getStackSize();
		detail::pushMetatableForNew(state.getState(), detail::typeKey<T>(), Metatable<T>::metatableName());
		T* obj = nullptr;
		try {
			obj = state.createUserData<T>(std::forward<Args>(args)...);
		} catch (...) {
			// T's constructor threw: drop the metatable and the empty userdata.
			state.popStack(state.getStackSize() - base);
			throw;
		}
		detail::attachPushedMetatable(state.getState());
		return obj;
	}
};

/**
 * @brief Customization point of a bound class: its metatable name.
 *
 * Specialize it, deriving from DefaultMetatable<T>, to give the class another
 * @c metatableName(). LuaEmbed consults it wherever a T goes to or comes from
 * Lua, so the specialization must be visible in every translation unit that
 * does so. To add members to a class, write a binding class instead (see
 * DefaultMetatable).
 *
 * The default metatable name is "luaembed." + the qualified C++ type name
 * (e.g. "luaembed.myns::Grid"), identical across MSVC/GCC/Clang for named,
 * non-template types — so hosts and plugins built with different compilers
 * agree on the registry key. Template instantiations and anonymous-namespace
 * types are deterministic per compiler only; registering two different
 * anonymous-namespace types under the same name in one lua_State throws
 * std::logic_error (give them a Metatable<T> specialization with a name). See docs/class-binding.md.
 */
template <typename T>
struct Metatable : DefaultMetatable<T> {};

namespace detail {

// Specialization that satisfies the marker trait declared in Stack.hpp.
// Visible only in translation units that have included Metatable.hpp, so
// the static_assert in Stack<T*>::get fires with a precise message when
// the include is missing.
template <typename T>
struct metatable_visible<T, std::void_t<decltype(Metatable<T>::metatableName())>>
	: std::true_type {};

} // namespace detail

} // namespace Lua

#endif // LUAEMBED_METATABLE_HPP
