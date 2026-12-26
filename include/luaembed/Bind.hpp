#ifndef LUAEMBED_BIND_HPP
#define LUAEMBED_BIND_HPP

// Public header for class binding. Include this in translation units that
// register C++ classes with Lua (state.binding.*, Lua::Describe<T>). It pulls in
// a complete State first, then defines the binding templates against it — so the
// definitions live in an ordinary header included *after* State, instead of
// being appended to <luaembed/State.hpp> as an .inl. State.hpp itself stays free
// of binding implementation and does not need to be included for class binding
// to work (this header includes it).

#include "State.hpp"
#include "Table.hpp"
#include "Basics.hpp"
#include "Function.hpp"
#include "detail/ArgumentExtractor.hpp"
#include "detail/CallGuard.hpp"
#include "detail/CreateObject.hpp"
#include "detail/Operators.hpp"
#include "detail/Overload.hpp"
#include "detail/PushResult.hpp"
#include "Synchronize.hpp"
#include "Validity.hpp"
#include "ScriptError.hpp"

#include <type_traits>
#include <tuple>
#include <utility>
#include <string>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace Lua {
namespace detail {

// Defined in src/Bind.cpp — keeps the Lua C API out of this header.
void addMethodToMetatable(lua_State* L,
                          const char* metatableName,
                          const char* methodName,
                          Basics::NativeFunction func);

void addPropertyToMetatable(lua_State* L,
                            const char* metatableName,
                            const char* propertyName,
                            Basics::NativeFunction getter,
                            Basics::NativeFunction setter);

// Indexer tables of a bound class (see src/Bind.cpp): kind is "string",
// "integer" or "any"; @p table "__indexers" or "__newindexers".
void addIndexerToMetatable(lua_State* L,
                           const char* metatableName,
                           const char* table,
                           const char* kind,
                           Basics::NativeFunction func);

// Sets metamethod @p event (__len, __pairs) on the class's metatable.
void addMetamethodToMetatable(lua_State* L,
                              const char* metatableName,
                              const char* event,
                              Basics::NativeFunction func);

// pairs support: an empty key list pushed, a key appended (popped from the
// top, at @p position), and with [self ... keyList] the iterator triple
// (iterator, self, nil) pushed: returns 3.
void pushKeyList(lua_State* L);
void appendKey(lua_State* L, std::int64_t position);
int pushPairsIterator(lua_State* L);

// Records Base as a base class of Derived on Derived's metatable (both must be
// registered). See detail/UserDataRef.hpp for the fields it writes.
void addBaseToMetatable(lua_State* L,
                        const char* derivedName,
                        const char* baseName,
                        ResolveFn resolve,
                        UpcastFn upcast);

// Whether Binding::add has completed for a class (by metatable name) or an enum
// (by type key) in this VM, and the note that it has.
bool isClassDescribed(lua_State* L, const char* metatableName);
void markClassDescribed(lua_State* L, const char* metatableName);
bool isEnumDescribed(lua_State* L, const void* key);
void markEnumDescribed(lua_State* L, const void* key);

// Pops the value from the top of the stack and assigns it as a field on the
// global table @p tableName, created if missing. Throws std::runtime_error,
// the value popped, if the global is something else.
void assignTopToTableField(lua_State* L,
                           const char* tableName,
                           const char* fieldName);

// Attaches an anonymous metatable carrying a single __call entry to the
// global table @p tableName, created if missing (throws std::runtime_error if
// the global is something else). The metatable is never registered by name, so
// no entry is added to the Lua registry — keeping the registry clean of
// per-constructor scaffolding metatables.
void setCallMetatableOnGlobal(lua_State* L,
                              const char* tableName,
                              Basics::NativeFunction callFn);

template <typename T, typename... Args, std::size_t... I>
void createInUserdata(lua_State* lvm, int startIdx, std::index_sequence<I...>) {
	constructUserData<T>(lvm, ArgumentExtractor<Args>::extract(lvm, startIdx + static_cast<int>(I))...);
}

template <typename T, typename... Args, std::size_t... I>
std::shared_ptr<T> makeSharedFromStack(lua_State* lvm, int startIdx, std::index_sequence<I...>) {
	return std::make_shared<T>(ArgumentExtractor<Args>::extract(lvm, startIdx + static_cast<int>(I))...);
}

template <typename M> struct MethodTraits;

template <typename T, typename R, typename... Args>
struct MethodTraits<R (T::*)(Args...)> {
	using ClassType  = T;
	using ReturnType = R;
	using ArgsTuple  = std::tuple<Args...>;
};

template <typename T, typename R, typename... Args>
struct MethodTraits<R (T::*)(Args...) const> {
	using ClassType  = T;
	using ReturnType = R;
	using ArgsTuple  = std::tuple<Args...>;
};

template <typename P> struct PropertyTraits;

template <typename T, typename F>
struct PropertyTraits<F T::*> {
	using ClassType = T;
	using FieldType = F;
};

template <auto Method, std::size_t... I>
int invokeMethod(lua_State* lvm, std::index_sequence<I...>) {
	using Traits    = MethodTraits<decltype(Method)>;
	using T         = typename Traits::ClassType;
	using R         = typename Traits::ReturnType;
	using ArgsTuple = typename Traits::ArgsTuple;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);

		if constexpr (std::is_void_v<R>) {
			(self->*Method)(
				ArgumentExtractor<std::tuple_element_t<I, ArgsTuple>>
					::extract(lvm, 2 + static_cast<int>(I))...);
			return 0;
		} else {
			// Declare result with type R so reference-returning methods bind
			// to the original object; std::forward<R> keeps that distinction:
			// class references/pointers become reference userdata anchored to
			// `self` (stack index 1), owned values are moved into new userdata.
			// A tuple/pair result becomes multiple Lua return values.
			R result = (self->*Method)(
				ArgumentExtractor<std::tuple_element_t<I, ArgsTuple>>
					::extract(lvm, 2 + static_cast<int>(I))...);
			return pushResultAnchored(lvm, std::forward<R>(result), 1);
		}
	});
}

template <auto Method>
int methodWrapper(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Method)>;
	constexpr std::size_t N = std::tuple_size_v<typename Traits::ArgsTuple>;
	return invokeMethod<Method>(lvm, std::make_index_sequence<N>{});
}

template <auto Field>
int propertyGetter(lua_State* lvm) {
	using Traits    = PropertyTraits<decltype(Field)>;
	using T         = typename Traits::ClassType;
	using FieldType = typename Traits::FieldType;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);

		static_assert(!is_tuple_like_v<FieldType>,
		              "luaembed: std::tuple/std::pair members cannot be bound as a "
		              "property (a property reads as exactly one Lua value)");

		// The field is an lvalue of `self`: a bound-class field becomes a
		// reference anchored to `self` (stack index 1), so `obj.pos.x = 5` writes
		// through to obj and `obj` outlives `pos`. Everything else — including
		// the contents of a std::optional field — is pushed by value.
		pushResultAnchored(lvm, self->*Field, 1);
		return 1;
	});
}

template <auto Field>
int propertySetter(lua_State* lvm) {
	using Traits    = PropertyTraits<decltype(Field)>;
	using T         = typename Traits::ClassType;
	using FieldType = typename Traits::FieldType;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		self->*Field = ArgumentExtractor<FieldType>::extract(lvm, 2);
		return 0;
	});
}

// Computed property: `Getter` is a member function without parameters.
template <auto Getter>
int computedGetter(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Getter)>;
	using T      = typename Traits::ClassType;
	using R      = typename Traits::ReturnType;
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 0,
	              "luaembed: a property getter takes no parameters");
	static_assert(!std::is_void_v<R>, "luaembed: a property getter must return a value");
	static_assert(!is_tuple_like_v<remove_cvref_t<R>>,
	              "luaembed: a property getter returns exactly one Lua value");

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		R result = (self->*Getter)();
		pushResultAnchored(lvm, std::forward<R>(result), 1);
		return 1;
	});
}

// Computed property: `Setter` is a member function with one parameter.
template <auto Setter>
int computedSetter(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Setter)>;
	using T      = typename Traits::ClassType;
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 1,
	              "luaembed: a property setter takes exactly one parameter");

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		(self->*Setter)(ArgumentExtractor<std::tuple_element_t<0, typename Traits::ArgsTuple>>
			::extract(lvm, 2));
		return 0;
	});
}

template <typename T, auto Getter, auto Setter, bool ForceReadOnly>
void bindProperty(State& state, const char* name) {
	using GetterT = decltype(Getter);
	using SetterT = decltype(Setter);
	Basics::NativeFunction getter = nullptr;
	Basics::NativeFunction setter = nullptr;

	if constexpr (std::is_member_object_pointer_v<GetterT>) {
		using FieldType = typename PropertyTraits<GetterT>::FieldType;
		static_assert(std::is_same_v<typename PropertyTraits<GetterT>::ClassType, T>,
		              "luaembed: not a member of the bound class itself; bind a member of "
		              "a base class on that base (Lua::Describe<T>::Bases)");
		static_assert(std::is_null_pointer_v<SetterT>,
		              "luaembed: a data-member property takes no setter");
		getter = &propertyGetter<Getter>;
		// A unique_ptr member cannot be assigned from Lua (that would take
		// ownership away from Lua): bound read-only, the read is a reference.
		if constexpr (!ForceReadOnly && !std::is_const_v<FieldType> &&
		              !is_unique_ptr_v<FieldType>) {
			// Assigned from Lua, these would point into a Lua string that the
			// collector frees: the member would dangle.
			static_assert(!std::is_same_v<FieldType, const char*> && !std::is_same_v<FieldType, char*> &&
			                  !std::is_same_v<FieldType, std::string_view>,
			              "luaembed: a writable const char* / std::string_view member would keep a "
			              "pointer into a Lua string; use std::string, readOnlyProperty, or a "
			              "setter member function that copies");
			setter = &propertySetter<Getter>;
		}
	} else {
		static_assert(std::is_member_function_pointer_v<GetterT>,
		              "luaembed: a property is a data member or a getter member function");
		static_assert(std::is_same_v<typename MethodTraits<GetterT>::ClassType, T>,
		              "luaembed: not a member of the bound class itself; bind a member of "
		              "a base class on that base (Lua::Describe<T>::Bases)");
		getter = &computedGetter<Getter>;
		if constexpr (!std::is_null_pointer_v<SetterT>) {
			static_assert(!ForceReadOnly);
			static_assert(std::is_member_function_pointer_v<SetterT>,
			              "luaembed: a property setter is a member function");
			static_assert(std::is_same_v<typename MethodTraits<SetterT>::ClassType, T>,
			              "luaembed: not a member of the bound class itself; bind a member of "
			              "a base class on that base (Lua::Describe<T>::Bases)");
			setter = &computedSetter<Setter>;
		}
	}
	addPropertyToMetatable(state.getState(), metatableName<T>(), name,
	                       getter, setter);
}

// Key kinds an indexer serves, chosen by its parameter type.
template <typename K>
constexpr const char* indexKindOf() {
	using P = remove_cvref_t<K>;
	if constexpr (std::is_same_v<P, std::string> || std::is_same_v<P, std::string_view>) {
		return "string";
	} else if constexpr (std::is_integral_v<P> && !std::is_same_v<P, bool>) {
		return "integer";
	} else {
		static_assert(std::is_same_v<P, Generic>,
		              "luaembed: an indexer key is a std::string / std::string_view, an "
		              "integer type or Lua::Generic");
		return "any";
	}
}

template <typename K>
std::optional<remove_cvref_t<K>> readIndexKey(lua_State* lvm, int index) {
	using P = remove_cvref_t<K>;
	if constexpr (std::is_same_v<P, Generic>) {
		return Generic::fromStack(index, lvm);
	} else {
		return Stack<P>::tryGet(lvm, index);
	}
}

template <auto Lookup>
int indexerWrapper(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Lookup)>;
	using T      = typename Traits::ClassType;
	using R      = typename Traits::ReturnType;
	using K      = std::tuple_element_t<0, typename Traits::ArgsTuple>;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		auto key = readIndexKey<K>(lvm, 2);
		if (!key) {
			Basics::pushNil(lvm); // a key of this kind that does not convert
			return 1;
		}
		R result = (self->*Lookup)(*key);
		pushResultAnchored(lvm, std::forward<R>(result), 1);
		return 1;
	});
}

template <auto Assign>
int newIndexerWrapper(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Assign)>;
	using T      = typename Traits::ClassType;
	using K      = std::tuple_element_t<0, typename Traits::ArgsTuple>;
	using V      = std::tuple_element_t<1, typename Traits::ArgsTuple>;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		auto key = readIndexKey<K>(lvm, 2);
		if (!key) throw ScriptError("attempt to set unknown property");
		(self->*Assign)(*key, ArgumentExtractor<V>::extract(lvm, 3));
		return 0;
	});
}

template <auto KeyList>
int keysWrapper(lua_State* lvm) {
	using T = typename MethodTraits<decltype(KeyList)>::ClassType;

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		{
			[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
			checkValid(*self);
			const auto keys = (self->*KeyList)();
			pushKeyList(lvm);
			std::int64_t position = 0;
			for (const auto& key : keys) {
				Stack<remove_cvref_t<decltype(key)>>::push(lvm, key);
				appendKey(lvm, ++position);
			}
		}
		return pushPairsIterator(lvm);
	});
}

template <auto Size>
int lengthWrapper(lua_State* lvm) {
	using Traits = MethodTraits<decltype(Size)>;
	using T      = typename Traits::ClassType;
	using R      = remove_cvref_t<typename Traits::ReturnType>;
	static_assert(std::is_integral_v<R> && !std::is_same_v<R, bool>,
	              "luaembed: a length member returns an integer");

	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		[[maybe_unused]] auto lock = lockObject(*self); // Synchronize<T>, if any
		checkValid(*self);
		Basics::pushInteger(lvm, static_cast<std::int64_t>((self->*Size)()));
		return 1;
	});
}

template <typename T>
int lockGuardWrapper(lua_State* lvm) {
	return callCatching(lvm, [lvm]() -> int {
		T* self = checkUserData<T>(lvm, 1);
		pushLockGuard(lvm, self, &lockErased<T>, &unlockErased<T>, 1);
		return 1;
	});
}

template <typename F> struct FreeFunctionTraits;

template <typename R, typename... Args>
struct FreeFunctionTraits<R (*)(Args...)> {
	using ReturnType = R;
	using ArgsTuple  = std::tuple<Args...>;
};

template <auto Fn, std::size_t... I>
int invokeFreeFunction(lua_State* lvm, std::index_sequence<I...>) {
	using Traits    = FreeFunctionTraits<decltype(Fn)>;
	using R         = typename Traits::ReturnType;
	using ArgsTuple = typename Traits::ArgsTuple;

	return callCatching(lvm, [lvm]() -> int {
		if constexpr (std::is_void_v<R>) {
			Fn(ArgumentExtractor<std::tuple_element_t<I, ArgsTuple>>
				   ::extract(lvm, 1 + static_cast<int>(I))...);
			return 0;
		} else {
			R result = Fn(ArgumentExtractor<std::tuple_element_t<I, ArgsTuple>>
			                  ::extract(lvm, 1 + static_cast<int>(I))...);
			return pushResult(lvm, std::forward<R>(result));
		}
	});
}

template <auto Fn>
int freeFunctionWrapper(lua_State* lvm) {
	using Traits = FreeFunctionTraits<decltype(Fn)>;
	constexpr std::size_t N = std::tuple_size_v<typename Traits::ArgsTuple>;
	return invokeFreeFunction<Fn>(lvm, std::make_index_sequence<N>{});
}

template <typename T, typename... A>
int constructWrapper(lua_State* lvm) {
	return callCatching(lvm, [lvm]() -> int {
		// Exactly one slot per parameter: a missing argument reads as nil,
		// not as the metatable pushed below.
		setArgumentSlots(lvm, 1 + static_cast<int>(sizeof...(A)));
		// Metatable first: an object that exists has its __gc (#73).
		pushMetatableForNew(lvm, typeKey<T>(), metatableName<T>());
		createInUserdata<T, A...>(lvm, 2, std::index_sequence_for<A...>{});
		attachPushedMetatable(lvm);
		return 1;
	});
}

template <typename T, typename... A>
int sharedConstructWrapper(lua_State* lvm) {
	// Stack: [constructorTable, args...]
	return callCatching(lvm, [lvm]() -> int {
		std::shared_ptr<T> object = makeSharedFromStack<T, A...>(lvm, 2, std::index_sequence_for<A...>{});
		Stack<std::shared_ptr<T>>::push(lvm, object);
		return 1;
	});
}

// Overload candidates (detail/Overload.hpp): parameter list and wrapper.
template <auto Method>
struct MethodCandidate {
	using Params = typename MethodTraits<decltype(Method)>::ArgsTuple;
	static int call(lua_State* lvm) { return methodWrapper<Method>(lvm); }
};

template <auto Fn>
struct FunctionCandidate {
	using Params = typename FreeFunctionTraits<decltype(Fn)>::ArgsTuple;
	static int call(lua_State* lvm) { return freeFunctionWrapper<Fn>(lvm); }
};

template <typename T, bool Shared, typename Signature> struct ConstructorCandidate;
template <typename T, bool Shared, typename... A>
struct ConstructorCandidate<T, Shared, ::Lua::Args<A...>> {
	using Params = std::tuple<A...>;
	static int call(lua_State* lvm) {
		if constexpr (Shared) {
			return sharedConstructWrapper<T, A...>(lvm);
		} else {
			return constructWrapper<T, A...>(lvm);
		}
	}
};

template <typename T> struct is_args : std::false_type {};
template <typename... A> struct is_args<::Lua::Args<A...>> : std::true_type {};

// The C function of a constructor: the parameter types of one, or one or
// more Lua::Args<...>.
template <typename T, bool Shared, typename... Sigs>
Basics::NativeFunction constructorFunction() {
	if constexpr (sizeof...(Sigs) > 0 && (is_args<Sigs>::value && ...)) {
		if constexpr (sizeof...(Sigs) == 1) {
			return &ConstructorCandidate<T, Shared, Sigs...>::call;
		} else {
			static_assert(distinctSignatures<typename ConstructorCandidate<T, Shared, Sigs>::Params...>(),
			              "luaembed: two constructors with the same parameter types");
			return &overloadWrapper<2, ConstructorCandidate<T, Shared, Sigs>...>;
		}
	} else {
		static_assert(!(is_args<Sigs>::value || ...),
		              "luaembed: give either the parameter types of one constructor or "
		              "several Lua::Args<...>, not both");
		if constexpr (Shared) {
			return &sharedConstructWrapper<T, Sigs...>;
		} else {
			return &constructWrapper<T, Sigs...>;
		}
	}
}

template <typename... Candidates>
constexpr bool distinctCandidates() {
	return distinctSignatures<typename Candidates::Params...>();
}

// The C function of one free function or an overload set.
template <auto... Fns>
Basics::NativeFunction freeFunction() {
	static_assert(sizeof...(Fns) > 0, "luaembed: name at least one function");
	if constexpr (sizeof...(Fns) == 1) {
		return &freeFunctionWrapper<Fns...>;
	} else {
		static_assert(distinctCandidates<FunctionCandidate<Fns>...>(),
		              "luaembed: two overloads with the same parameter types");
		return &overloadWrapper<1, FunctionCandidate<Fns>...>;
	}
}

template <typename E, typename Values>
void bindEnumeration(State& state, const char* name, const Values& values, EnumCheck check) {
	static_assert(std::is_enum_v<E>, "luaembed: enumeration needs an enum type");
	std::vector<const char*>  names;
	std::vector<std::int64_t> ints;
	names.reserve(std::size(values));
	ints.reserve(std::size(values));
	for (const auto& [valueName, value] : values) {
		names.push_back(valueName);
		ints.push_back(static_cast<std::int64_t>(static_cast<std::underlying_type_t<E>>(value)));
	}
	registerEnum(state.getState(), typeKey<E>(), name,
	             names.data(), ints.data(), names.size(), check == EnumCheck::Values);
}

// What a Lua::Describe<T> specialization has.
template <typename T, typename = void>
struct is_described : std::false_type {};
template <typename T>
struct is_described<T, std::void_t<decltype(sizeof(Describe<T>))>> : std::true_type {};

template <typename T, typename = void>
struct describes_name : std::false_type {};
template <typename T>
struct describes_name<T, std::void_t<decltype(Describe<T>::name)>>
	: std::is_convertible<decltype(Describe<T>::name), const char*> {};

template <typename T, typename = void>
struct describes_members : std::false_type {};
template <typename T>
struct describes_members<T, std::void_t<decltype(Describe<T>::members(std::declval<Metatable<T>&>()))>>
	: std::true_type {};

template <typename T, typename = void>
struct describes_values : std::false_type {};
template <typename T>
struct describes_values<T, std::void_t<decltype(Describe<T>::values)>> : std::true_type {};

template <typename T, typename = void>
struct described_check {
	static constexpr EnumCheck value = EnumCheck::Values;
};
template <typename T>
struct described_check<T, std::void_t<decltype(Describe<T>::check)>> {
	static constexpr EnumCheck value = Describe<T>::check;
};

template <typename B> struct is_bases : std::false_type {};
template <typename... B> struct is_bases<Bases<B...>> : std::true_type {};

template <typename T, typename = void>
struct described_bases {
	using type = Bases<>;
};
template <typename T>
struct described_bases<T, std::void_t<typename Describe<T>::Bases>> {
	using type = typename Describe<T>::Bases;
	static_assert(is_bases<type>::value,
	              "luaembed: Describe<T>::Bases is a Lua::Bases<...> list of base classes");
};

} // namespace detail

// ---------------------------------------------------------------------------
// Metatable<T>
// ---------------------------------------------------------------------------

template <typename T>
Metatable<T>::Metatable(State& state, const char* name) : m_state(state), m_name(name) {
	static_assert(detail::is_bound_class_v<T>,
	              "luaembed: only classes are bound by a metatable (not enums, std::string, "
	              "smart pointers, ...)");
	detail::registerClassMetatable<T>(state);
}

template <typename T>
template <typename... Args>
void Metatable<T>::constructor() {
	detail::setCallMetatableOnGlobal(m_state.getState(), m_name.c_str(),
	                                 detail::constructorFunction<T, false, Args...>());
}

template <typename T>
template <typename... Args>
void Metatable<T>::sharedConstructor() {
	detail::setCallMetatableOnGlobal(m_state.getState(), m_name.c_str(),
	                                 detail::constructorFunction<T, true, Args...>());
}

template <typename T>
void Metatable<T>::lockGuard(const char* name) {
	static_assert(detail::is_synchronized_v<T>,
	              "luaembed: lockGuard needs a Lua::Synchronize<T> specialization");
	detail::addMethodToMetatable(m_state.getState(), detail::metatableName<T>(), name,
	                             &detail::lockGuardWrapper<T>);
}

template <typename T>
template <auto... Methods>
void Metatable<T>::method(const char* name) {
	static_assert(sizeof...(Methods) > 0, "luaembed: method needs a member function");
	static_assert((std::is_same_v<typename detail::MethodTraits<decltype(Methods)>::ClassType, T> && ...),
	              "luaembed: not a member of the bound class itself; bind a member of a base "
	              "class on that base (Lua::Describe<T>::Bases)");
	Basics::NativeFunction function = nullptr;
	if constexpr (sizeof...(Methods) == 1) {
		function = &detail::methodWrapper<Methods...>; // the direct call
	} else {
		static_assert(detail::distinctCandidates<detail::MethodCandidate<Methods>...>(),
		              "luaembed: two overloads with the same parameter types");
		function = &detail::overloadWrapper<2, detail::MethodCandidate<Methods>...>;
	}
	detail::addMethodToMetatable(m_state.getState(), detail::metatableName<T>(), name, function);
}

template <typename T>
template <auto Getter, auto Setter>
void Metatable<T>::property(const char* name) {
	detail::bindProperty<T, Getter, Setter, false>(m_state, name);
}

template <typename T>
template <auto Getter>
void Metatable<T>::readOnlyProperty(const char* name) {
	detail::bindProperty<T, Getter, nullptr, true>(m_state, name);
}

template <typename T>
template <typename Base>
void Metatable<T>::base() {
	static_assert(!std::is_same_v<T, Base>, "luaembed: a class cannot be its own base");
	static_assert(std::is_base_of_v<Base, T>,
	              "luaembed: a declared base must be a base class of the bound class");
	static_assert(detail::is_bound_class_v<Base>, "luaembed: a declared base must be a bound class");
	detail::addBaseToMetatable(
		m_state.getState(),
		detail::metatableName<T>(),
		detail::metatableName<Base>(),
		&detail::resolveErased<T>,
		&detail::upcastErased<T, Base>);
}

template <typename T>
template <auto Lookup>
void Metatable<T>::indexer() {
	using Traits = detail::MethodTraits<decltype(Lookup)>;
	using R      = typename Traits::ReturnType;
	static_assert(std::is_same_v<typename Traits::ClassType, T>,
	              "luaembed: the indexer must be a member function of the bound class");
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 1,
	              "luaembed: an indexer takes exactly one parameter, the key");
	static_assert(!std::is_void_v<R>, "luaembed: an indexer returns the value for the key");
	static_assert(!detail::is_tuple_like_v<detail::remove_cvref_t<R>>,
	              "luaembed: an indexer returns exactly one Lua value");
	using K = std::tuple_element_t<0, typename Traits::ArgsTuple>;
	detail::addIndexerToMetatable(m_state.getState(), detail::metatableName<T>(), "__indexers",
	                              detail::indexKindOf<K>(), &detail::indexerWrapper<Lookup>);
}

template <typename T>
template <auto Assign>
void Metatable<T>::newIndexer() {
	using Traits = detail::MethodTraits<decltype(Assign)>;
	static_assert(std::is_same_v<typename Traits::ClassType, T>,
	              "luaembed: the assigner must be a member function of the bound class");
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 2,
	              "luaembed: an assigner takes the key and the value");
	using K = std::tuple_element_t<0, typename Traits::ArgsTuple>;
	detail::addIndexerToMetatable(m_state.getState(), detail::metatableName<T>(), "__newindexers",
	                              detail::indexKindOf<K>(), &detail::newIndexerWrapper<Assign>);
}

template <typename T>
template <auto KeyList>
void Metatable<T>::keys() {
	using Traits = detail::MethodTraits<decltype(KeyList)>;
	static_assert(std::is_same_v<typename Traits::ClassType, T>,
	              "luaembed: the key list must be a member function of the bound class");
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 0,
	              "luaembed: the key list member takes no parameters");
	detail::addMetamethodToMetatable(m_state.getState(), detail::metatableName<T>(), "__pairs",
	                                 &detail::keysWrapper<KeyList>);
}

template <typename T>
template <auto Size>
void Metatable<T>::length() {
	using Traits = detail::MethodTraits<decltype(Size)>;
	static_assert(std::is_same_v<typename Traits::ClassType, T>,
	              "luaembed: the length must be a member function of the bound class");
	static_assert(std::tuple_size_v<typename Traits::ArgsTuple> == 0,
	              "luaembed: the length member takes no parameters");
	detail::addMetamethodToMetatable(m_state.getState(), detail::metatableName<T>(), "__len",
	                                 &detail::lengthWrapper<Size>);
}

template <typename T>
template <typename V>
void Metatable<T>::staticField(const char* name, V value) {
	static_assert(!detail::is_tuple_like_v<V>,
	              "luaembed: a static field holds exactly one Lua value");
	detail::pushResult(m_state.getState(), std::forward<V>(value));
	detail::assignTopToTableField(m_state.getState(), m_name.c_str(), name);
}

template <typename T>
template <auto... Fns>
void Metatable<T>::staticFunction(const char* name) {
	Basics::pushCFunction(m_state.getState(), detail::freeFunction<Fns...>());
	detail::assignTopToTableField(m_state.getState(), m_name.c_str(), name);
}

// ---------------------------------------------------------------------------
// Binding
// ---------------------------------------------------------------------------

template <typename T>
Metatable<T> Binding::type(const char* name) {
	return Metatable<T>(m_state, name);
}

template <typename E>
void Binding::enumeration(const char* name, std::initializer_list<std::pair<const char*, E>> values,
                          EnumCheck check) {
	detail::bindEnumeration<E>(m_state, name, values, check);
}

template <auto... Fns>
void Binding::function(const char* table, const char* name) {
	Basics::pushCFunction(m_state.getState(), detail::freeFunction<Fns...>());
	detail::assignTopToTableField(m_state.getState(), table, name);
}

template <typename T, typename... B>
void Binding::addBases([[maybe_unused]] Metatable<T>& metatable, Bases<B...>) {
	(addOne<B>(), ...);
	(metatable.template base<B>(), ...);
}

template <typename T>
void Binding::addOne() {
	static_assert(detail::is_described<T>::value,
	              "luaembed: no Lua::Describe<T> for a type passed to binding.add (or for one of "
	              "its Bases); include the header with its specialization");
	if constexpr (detail::is_described<T>::value) {
		static_assert(detail::describes_name<T>::value,
		              "luaembed: Describe<T> needs `static constexpr const char* name`");
		if constexpr (std::is_enum_v<T>) {
			static_assert(detail::describes_values<T>::value,
			              "luaembed: Describe<T> of an enum needs `static constexpr "
			              "std::pair<const char*, T> values[]`");
			lua_State* const lvm = m_state.getState();
			if (detail::isEnumDescribed(lvm, detail::typeKey<T>())) return;
			detail::bindEnumeration<T>(m_state, Describe<T>::name, Describe<T>::values,
			                           detail::described_check<T>::value);
			detail::markEnumDescribed(lvm, detail::typeKey<T>());
		} else {
			static_assert(detail::describes_members<T>::value,
			              "luaembed: Describe<T> of a class needs "
			              "`static void members(Lua::Metatable<T>& mt)`");
			// Before the lookup by name: another type must not pass for T.
			detail::claimClassName<T>(m_state);
			lua_State* const lvm = m_state.getState();
			if (detail::isClassDescribed(lvm, detail::metatableName<T>())) return;
			Metatable<T> metatable(m_state, Describe<T>::name);
			addBases(metatable, typename detail::described_bases<T>::type{});
			Describe<T>::members(metatable);
			detail::markClassDescribed(lvm, detail::metatableName<T>());
		}
	}
}

} // namespace Lua

#endif // LUAEMBED_BIND_HPP
