#ifndef LUAEMBED_STATE_HPP
#define LUAEMBED_STATE_HPP

#include "Basics.hpp"
#include "Table.hpp"
#include "Registry.hpp"
#include "ScriptError.hpp"
#include "Generic.hpp"
#include "Debug.hpp"
#include "File.hpp"
#include "LuaRef.hpp"
#include "Stack.hpp"
#include "StackGuard.hpp"
#include "ErrorHandling.hpp"
#include "WarningHandling.hpp"
#include "detail/Bind.hpp"
#include "detail/CallGuard.hpp"
#include "detail/CString.hpp"
#include "detail/Config.hpp"
#include "detail/StateRegistry.hpp"
#include "detail/StateVariables.hpp"
#include "detail/StateBinding.hpp"
#include "detail/StateDiagnostics.hpp"
#include "detail/StateLimits.hpp"
#include "detail/TypeTraits.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <deque>
#include <vector>
#include <functional>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#if LUAEMBED_HAS_SPAN
#include <span>
#endif

struct lua_State;
struct lua_Debug;

namespace Lua {

namespace detail {
void masterHook(lua_State* L, lua_Debug* ar); // src/Limits.cpp
class CallbackCall; // Function.hpp
}

constexpr uint32_t bit(uint32_t n) { return 1 << n; }

class State {
public:
	using NativeFunction = Basics::NativeFunction;
	using Method = std::function<int(State&)>;
	using DebugHook = std::function<void(State&, const DebugInfo&)>;

	typedef std::function<void(Table&)> TableFunction;
	typedef uint32_t Library;

	/// Construction-time rules (binary chunks, restricted base library).
	using Policy = StatePolicy;
	/// Signature of lua_Alloc, for the custom-allocator constructor.
	using Allocator = void* (*)(void* ud, void* ptr, std::size_t osize, std::size_t nsize);

	// Library bits intentionally match Lua 5.5's LUA_*K constants (lualib.h)
	// so that the enum value can be passed directly to luaL_openselectedlibs
	// (on Lua 5.4 an equivalent in src/LuaCompat.hpp).
	// Reordering here is a breaking change from the pre-5.5 layout.
	constexpr static const Library LibNone      = 0;
	constexpr static const Library LibBase      = bit(0); // LUA_GLIBK
	constexpr static const Library LibPackage   = bit(1); // LUA_LOADLIBK
	constexpr static const Library LibCoroutine = bit(2); // LUA_COLIBK
	constexpr static const Library LibDebug     = bit(3); // LUA_DBLIBK
	constexpr static const Library LibIO        = bit(4); // LUA_IOLIBK
	constexpr static const Library LibMath      = bit(5); // LUA_MATHLIBK
	constexpr static const Library LibOS        = bit(6); // LUA_OSLIBK
	constexpr static const Library LibString    = bit(7); // LUA_STRLIBK
	constexpr static const Library LibTable     = bit(8); // LUA_TABLIBK
	constexpr static const Library LibUTF8      = bit(9); // LUA_UTF8LIBK
	constexpr static const Library LibAll       = 0xFFFFFFFF;
	constexpr static size_t LibraryCount = 10;

	struct MetaTable {
		constexpr static const char* const Addition = "__add"; ///< addition operator (+)
		constexpr static const char* const Subtraction = "__sub"; ///< subtraction operator (-)
		constexpr static const char* const Multiplication = "__mul"; ///< multiplication operator (*)
		constexpr static const char* const Division = "__div"; ///< division operator (/)
		constexpr static const char* const Modulo = "__mod"; ///< modulo operator (%)
		constexpr static const char* const Power = "__pow"; ///< power operator (^)
		constexpr static const char* const UnaryMinus = "__unm"; ///< unary minus operator (-)
		constexpr static const char* const FloorDivision = "__idiv"; ///< floor division operator (//)
		constexpr static const char* const BitwiseAnd = "__band"; ///< bitwise and operator (&)
		constexpr static const char* const BitwiseOr = "__bor"; ///< bitwise or operator (|)
		constexpr static const char* const BitwiseXor = "__bxor"; ///< bitwise xor operator (~)
		constexpr static const char* const BitwiseNot = "__bnot"; ///< bitwise not operator (~)
		constexpr static const char* const LeftShift = "__shl"; ///< left shift operator (<<)
		constexpr static const char* const RightShift = "__shr"; ///< right shift operator (>>)
		constexpr static const char* const Concatenation = "__concat"; ///< concatenation operator (..)
		constexpr static const char* const Length = "__len"; ///< length operator (#)
		constexpr static const char* const Equal = "__eq"; ///< equal operator (==)
		constexpr static const char* const LessThan = "__lt"; ///< less than operator (<)
		constexpr static const char* const LessThanOrEqual = "__le"; ///< less than or equal operator (<=)
		constexpr static const char* const Index = "__index"; ///< index operator ([])
		constexpr static const char* const NewIndex = "__newindex"; ///< new index operator ([])
		constexpr static const char* const Call = "__call"; ///< call operator (function call)

		constexpr static const char* const Mode = "__mode"; ///< mode for weak tables
		constexpr static const char* const GC = "__gc"; ///< garbage collection
		constexpr static const char* const Tostring = "__tostring"; ///< tostring operator (tostring())
		constexpr static const char* const Name = "__name"; ///< name of the metatable
		constexpr static const char* const Close = "__close"; ///< close operator (close())
	};

	/**
	 * @brief Create a VM, open @p libraries and apply @p policy.
	 *
	 * The policy applies to libraries opened now and later (openLibrary).
	 */
	State(Library libraries = LibNone, const Policy& policy = {});

	/**
	 * @brief Create a VM that allocates through @p allocator (a lua_Alloc)
	 *        with user data @p allocatorData, e.g. a fixed memory pool.
	 *
	 * @p allocatorData must stay valid until the VM is closed (the last
	 * State for it is destroyed). A null @p allocator uses Lua's default.
	 */
	State(Library libraries, Allocator allocator, void* allocatorData, const Policy& policy = {});

	/**
	 * @brief Wrap an existing lua_State, joining its shared per-VM context
	 *        if known, otherwise taking ownership of a foreign main thread.
	 *
	 * Foreign main-thread case is an ownership transfer: the wrapper (or its
	 * last co-wrapper) closes the VM. **Do not lua_close `state` yourself.**
	 * A foreign coroutine (sub-thread) only borrows its VM: the last wrapper
	 * detaches luaembed's hook, warning function and allocator wrapper and
	 * leaves the VM open. LuaRefs made through such a State become unusable
	 * when its last wrapper goes (they throw std::logic_error, and their
	 * registry slots stay until the VM closes): keep the wrapper alive as
	 * long as its refs. registerMethod is refused on a borrowed VM. Construction throws (registry-insert OOM): the main
	 * thread is closed before propagating; sub-threads are left untouched.
	 */
	State(lua_State* state);

private:
	// Internal: borrowed wrapper from a pre-resolved context. Skips
	// StateRegistry::acquire's registry lookup by retaining the given
	// ctx directly. Used by Lua trampolines that already called find().
	// The caller MUST pass a ctx whose lua_State matches `state` (the
	// trampoline got both from find on the same incoming pointer).
	State(detail::StateContext* ctx, lua_State* state);

public:
	State(const State&) = delete;
	// Move is deleted on purpose. registerMethod() captures `this` as an
	// upvalue inside a Lua C-closure; once moved, every previously registered
	// closure still points at the moved-from State, so dispatching any Lua-
	// registered method would access a stale object. Fixing that correctly
	// would require re-binding every closure on move — out of scope for the
	// resource-owning API. Wrap in std::unique_ptr<State> if movability is
	// needed.
	State(State&&) = delete;
	State& operator=(const State&) = delete;
	State& operator=(State&&) = delete;

	~State();

	/**
	 * @brief Open the selected libraries immediately.
	 *
	 * Each set bit names a standard Lua library to open right now: its
	 * open-function runs and its global table becomes available.
	 *
	 * @note Same semantics as Lua 5.5's luaL_openselectedlibs (also on 5.4); Library bits are
	 *       chosen to match LUA_*K so the value is forwarded directly.
	 */
	void openLibrary(Library library);

	/**
	 * @brief Register the selected libraries for lazy loading via require().
	 *
	 * Each set bit names a standard Lua library to add to package.preload.
	 * Scripts can then bring it in on demand with require("name"); until
	 * that call the library's globals are not present in the state.
	 *
	 * @note Requires LibPackage to be open (otherwise require() is not
	 *       reachable from scripts).
	 * @note With a restrictive Policy (binaryChunks false or
	 *       restrictedBaseLibrary) LibBase is never preloaded: require("_G")
	 *       would open it without the policy. Use openLibrary for it.
	 */
	void preloadLibrary(Library library);

	/**
	 * @brief Prepend a search pattern to Lua's module path.
	 *
	 * The pattern uses Lua's '?'-substitution to locate modules. For
	 * example, addModuleSearchPath("/opt/myapp/scripts/?.lua") makes
	 * require("foo") look for "/opt/myapp/scripts/foo.lua". The new
	 * pattern wins over existing ones because it is prepended.
	 *
	 * Typical use: extend Lua's defaults to find application-specific or
	 * non-standard LuaRocks tree locations.
	 *
	 * @param pattern         Lua module-search pattern (with '?').
	 * @param forNativeModule If true, modifies package.cpath (for native
	 *                        .so/.dll/.dylib modules); otherwise
	 *                        package.path (for .lua modules).
	 *
	 * @note Silent no-op when LibPackage is not open — without that
	 *       library there is no package table to modify.
	 */
	void addModuleSearchPath(const std::string& pattern, bool forNativeModule = false);


	/**
	 * @brief Global-variable and global-table access.
	 *
	 * Reach via the @ref variables member: `state.variables.read<int>("x")`,
	 * `state.variables.write("x", 10)`, `state.variables.readTable<...>(...)`.
	 * See the Variables facade in detail/StateVariables.hpp.
	 */

	/**
	 * @brief Register a native function to be callable from Lua
	 *
	 * @p func must not throw: a C++ exception escaping it bypasses Lua's
	 * error handling, loses its message (the call fails as RuntimeError
	 * "C++ exception escaped a native function") and can leave a coroutine
	 * it ran in unusable. For a function known at compile time, prefer
	 * registerNativeFunction<&f>(name), which catches.
	*/
	void registerNativeFunction(const char* name, NativeFunction func, int numUpValues = 0);

	/**
	 * @brief Register @p Func, known at compile time, so that a C++ exception
	 *        it throws becomes a Lua error with the exception's message
	 *        (as for bound functions and registerMethod).
	 *
	 * Upvalues work as for the runtime overload: lua_upvalueindex(1) is the
	 * first of @p numUpValues pushed before the call.
	 */
	template <NativeFunction Func>
	void registerNativeFunction(const char* name, int numUpValues = 0) {
		registerNativeFunction(name, &catchingNative<Func>, numUpValues);
	}

	/**
	 * @brief Register a native function with upvalues. The upvalues are pushed
	 *        onto the Lua stack and consumed by lua_pushcclosure.
	*/
	template <typename... Args>
	void registerNativeFunctionWithUpvalues(const char* name, NativeFunction func, Args... args) {
		(pushToStack(args), ...);  // Push all arguments to the Lua stack
		registerNativeFunction(name, func, sizeof...(args));
	}

	/**
	 * @brief Register a C++ callable to be callable from Lua under `name`.
	 *
	 * \throws std::logic_error if called on a borrowed State (one constructed
	 *         from an existing lua_State*). The closure captures `this` and the
	 *         callback list is instance-local, so only the State that owns the
	 *         lua_State may register methods. Also if this State only borrows
	 *         its VM (wraps a coroutine of a VM luaembed did not create): the VM
	 *         would keep the function after the State and its callback died.
	 *
	 * If this State is destroyed while another wrapper keeps the VM running,
	 * calling the function from Lua raises a Lua error instead.
	 *
	 * The callback gets this State, or, when called from a coroutine, a
	 * State for that coroutine (its arguments are on the coroutine's stack).
	 */
	void registerMethod(const char* name, Method method);

	/**
	 * @brief Override an existing lua function with the given native function to be callable from Lua
	*/
	void overrideLuaFunction(const char* name, NativeFunction func);

	/**
	 * @brief Load a script into the registry
	 * @param key  Registry key under which the loaded chunk is stored
	 * @param code The source code of the script
	 * @param chunkName Name in error messages, as for load() ("=evaluation");
	 *        null names the chunk after its source
	 *
	 * Reports a Load-category error via the configured handler on failure.
	*/
	template <typename T>
	LuaError::Status loadScript(T key, const char* code, const char* chunkName = nullptr) {
		return reportLoadStatus(m_registry.loadScript<T>(key, code, chunkName));
	}

	template <typename T>
	LuaError::Status loadScript(T key, const std::string& code, const char* chunkName = nullptr) {
		return loadScript<T>(key, code.c_str(), chunkName);
	}

	/**
	 * @brief Load a Lua script from a file into the registry
	 *
	 * Resolved by the overload set when @p path is a Lua::File (see File.hpp).
	 * The chunk is named after the file, so Lua tracebacks reference
	 * the actual file path instead of "[string \"...\"]".
	 *
	 * @param key  Registry key under which the loaded chunk is stored
	 * @param path Filesystem path to the .lua source file
	 *
	 * Reports a Load-category error via the configured handler and returns
	 * the status. Status::Ok on success.
	 */
	template <typename T>
	LuaError::Status loadScript(T key, const File& path) {
		return reportLoadStatus(m_registry.loadScriptFromFile<T>(key, path));
	}

	/**
	 * @brief Execute a script previously loaded into the registry.
	 *
	 * Reports a Runtime-category error via the configured handler on failure
	 * (including a missing or non-function registry key) and returns the
	 * status. Status::Ok on success.
	 */
	template <typename T>
	LuaError::Status executeScript(T key) {
		const auto rc = m_registry.getScript(key);
		if (rc != LuaError::Status::Ok) {
			// getScript reports two distinct conditions and we must preserve
			// the distinction:
			//  - RuntimeError: the key resolved but the stored value isn't a
			//                  function (or nothing is stored under it).
			//  - InvalidKey:   the Generic key carries an unsupported type.
			// Both are luaembed-side detections, not real pcall failures.
			const auto status = (rc == LuaError::Status::RuntimeError)
			    ? LuaError::Status::RegistryKeyNotFound
			    : rc;
			reportError(LuaError{
			    LuaError::Category::Runtime, status,
			    status == LuaError::Status::InvalidKey
			        ? "executeScript: registry key has an unsupported type"
			        : "executeScript: registry key is missing or not a function"});
			return status;
		}
		return finishCall(callFunction(0, 0));
	}

	/**
	 * @brief Load and execute a script. Reports Load or Runtime errors via
	 *        the configured handler and returns the status. Status::Ok on success.
	*/
	LuaError::Status loadAndExecuteScript(const char* code);

	LuaError::Status loadAndExecuteScript(const std::string& code) { return loadAndExecuteScript(code.c_str()); }

	/**
	 * @brief Load and execute a Lua script from a file
	 *
	 * Resolved by the overload set when the argument is a Lua::File (see
	 * File.hpp). Reports Load (including FileError) or
	 * Runtime errors via the configured handler and returns the status.
	 *
	 * @param path Filesystem path to the .lua source file
	 */
	LuaError::Status loadAndExecuteScript(const File& path);

	/**
	 * @brief Compile a chunk without running it and return a reference to
	 *        the resulting function; run it with executeFunction(ref).
	 *
	 * @p chunkName follows Lua's convention ("=name" is shown as is, "@path"
	 * as a file); without one the source itself names the chunk, as for
	 * loadAndExecuteScript. @p mode is Lua's ("t" text, "b" binary, "bt"
	 * both; null for both), narrowed to text by StatePolicy::binaryChunks.
	 * Reports a Load-category error via the configured handler and returns
	 * nullopt on failure.
	 *
	 * To run the chunk repeatedly with runs kept apart, see IsolatedRun;
	 * LuaRef::setEnvironment only replaces its globals.
	 */
	[[nodiscard]] std::optional<LuaRef> load(const char* code, const char* chunkName = nullptr,
	                                         const char* mode = nullptr);
	/// load for a string of known length: binary chunks (string.dump), which
	/// hold NUL bytes, load whole.
	[[nodiscard]] std::optional<LuaRef> load(const std::string& code, const char* chunkName = nullptr,
	                                         const char* mode = nullptr);
	/// load() for a Lua source file (see loadAndExecuteScript(const File&)).
	[[nodiscard]] std::optional<LuaRef> load(const File& path);

	/// A new, empty table; build it with LuaRef::set. The sizes preallocate
	/// the array and hash parts (lua_createtable).
	[[nodiscard]] LuaRef newTable(int arraySize = 0, int fieldCount = 0);

	/// Reference the value at stack @p index (stack unchanged); see LuaRef.
	[[nodiscard]] LuaRef makeRef(int index) const { return LuaRef::fromStack(m_state, index); }

	/**
	 * @brief Call a Lua function by name. Reports a Runtime-category error
	 *        if the name is not a function or if the call fails, and returns
	 *        the status. Status::Ok on success.
	 */
	template <int NumRet = 0, typename... Args>
	LuaError::Status executeFunction(const detail::CString& name, const Args&... args) {
		const auto rc = prepareCall("executeFunction", name, sizeof...(args), NumRet);
		if (rc != LuaError::Status::Ok) return rc;
		return pushArgumentsAndCall<NumRet>(args...);
	}

	/**
	 * @brief Call the function @p fn refers to, as executeFunction by name:
	 *        the same error reporting, limits and result handling. Reports
	 *        FunctionNotFound if @p fn is not a function.
	 *
	 * Throws std::logic_error if @p fn belongs to another VM or its VM is gone.
	 */
	template <int NumRet = 0, typename... Args>
	LuaError::Status executeFunction(const LuaRef& fn, const Args&... args) {
		const auto rc = prepareCall("executeFunction", fn, sizeof...(args), NumRet);
		if (rc != LuaError::Status::Ok) return rc;
		return pushArgumentsAndCall<NumRet>(args...);
	}

	template <int NumRet = 0, typename T>
	LuaError::Status executeFunctionWithArgsArray(const detail::CString& name, const T* args, size_t numArgs) {
		const auto rc = prepareCall("executeFunctionWithArgsArray", name, numArgs, NumRet);
		if (rc != LuaError::Status::Ok) return rc;
		if constexpr (detail::is_nothrow_push_v<T>) {
			for (size_t i = 0; i < numArgs; ++i) {
				pushToStack<T>(args[i]);
			}
		} else {
			StackGuard pushGuard(m_state); // see executeFunction
			for (size_t i = 0; i < numArgs; ++i) {
				pushToStack<T>(args[i]);
			}
			pushGuard.release();
		}
		return finishCall(callFunction(static_cast<int>(numArgs), NumRet));
	}

	/**
	 * @brief Call a Lua function and read its return value(s) as T. Returns
	 *        nullopt when the call failed (in which case the handler was
	 *        also invoked) or when a returned value's type does not match.
	 *
	 * T may be a std::tuple or std::pair to read multiple return values:
	 * `executeFunctionReturning<std::tuple<int, std::string>>("f")`. Missing
	 * trailing values read as nil, so declare an element std::optional<U> to
	 * accept "U or nothing"; a plain element requires the value to be present.
	 * Read strings as std::string: the return slots are popped before this
	 * returns, so std::string_view / const char* are rejected at compile time.
	 */
	template <typename T, typename... Args>
	[[nodiscard]] std::optional<T> executeFunctionReturning(const detail::CString& name, const Args&... args) {
		if (executeFunction<detail::resultCount<T>()>(name, args...) != LuaError::Status::Ok) {
			return std::nullopt;
		}
		return popTypedReturn<T>("executeFunctionReturning", &name);
	}

	/// executeFunctionReturning for the function @p fn refers to.
	template <typename T, typename... Args>
	[[nodiscard]] std::optional<T> executeFunctionReturning(const LuaRef& fn, const Args&... args) {
		if (executeFunction<detail::resultCount<T>()>(fn, args...) != LuaError::Status::Ok) {
			return std::nullopt;
		}
		return popTypedReturn<T>("executeFunctionReturning", nullptr);
	}

	/// Array-argument variant of executeFunctionReturning. The return type
	/// equals the argument element type; it may be neither a tuple nor a
	/// borrowed string (std::string_view / const char*).
	template <typename T>
	[[nodiscard]] std::optional<T> executeFunctionWithArgsArrayReturning(const detail::CString& name, const T* args, size_t numArgs) {
		if (executeFunctionWithArgsArray<1>(name, args, numArgs) != LuaError::Status::Ok) {
			return std::nullopt;
		}
		return popTypedReturn<T>("executeFunctionWithArgsArrayReturning", &name);
	}

#if LUAEMBED_HAS_SPAN
	/**
	 * @brief std::span overload of executeFunctionWithArgsArray (C++20+).
	 *
	 * Additive convenience that supersedes the (pointer, length) signature: the
	 * caller passes a single std::span instead of splitting a range into a
	 * pointer and a length. CTAD makes building one from any contiguous
	 * container a one-liner — e.g. executeFunctionWithArgsArray(name,
	 * std::span(vec)). Element type is deduced; a span of const elements is
	 * accepted (the values are only read and pushed).
	 *
	 * Only declared when the consumer compiles with C++20 and <span> support
	 * (LUAEMBED_HAS_SPAN). The C++17 (pointer, length) overload above is always
	 * present and unaffected. Forced off by defining LUAEMBED_NO_MODERN.
	 */
	template <int NumRet = 0, typename T, std::size_t Extent>
	LuaError::Status executeFunctionWithArgsArray(const detail::CString& name, std::span<T, Extent> args) {
		return executeFunctionWithArgsArray<NumRet, std::remove_const_t<T>>(
		    name, args.data(), args.size());
	}

	/// std::span overload of executeFunctionWithArgsArrayReturning (C++20+).
	/// See the span overload of executeFunctionWithArgsArray for the rationale.
	/// Templated on Extent so both fixed-extent (e.g. from std::array) and
	/// dynamic-extent spans bind without an explicit conversion.
	template <typename T, std::size_t Extent>
	[[nodiscard]] std::optional<std::remove_const_t<T>>
	executeFunctionWithArgsArrayReturning(const detail::CString& name, std::span<T, Extent> args) {
		return executeFunctionWithArgsArrayReturning<std::remove_const_t<T>>(
		    name, args.data(), args.size());
	}
#endif // LUAEMBED_HAS_SPAN

	template <typename... Args>
	int setReturnValue(Args... args) {
		(pushToStack(args), ...);  // Push all arguments to the Lua stack
		return sizeof...(args);
	}

	/**
	 * @brief Create a new userdata object managed by lua
	 * The userdata object is allocated on the lua stack and can be accessed by the script. It is automatically freed when it
	 * is not used anymore (garbage collection).
	 * 
	 * @tparam T The type of the userdata object
	 * @tparam Args Constructor argument types
	 * @return The userdata object
	*/
	template <class T, typename... Args>
	T* createUserData(Args&&... args) {
		// Lua aligns userdata memory only for LUAI_MAXALIGN (lua_Number,
		// double, void*, lua_Integer, long): 8 bytes, less than
		// std::max_align_t on most 64-bit ABIs. Placement new of a more
		// strictly aligned T there would be misaligned.
		union LuaMaxAlign { double n; void* p; long long i; long l; };
		static_assert(alignof(T) <= alignof(LuaMaxAlign),
		              "luaembed: over-aligned types (alignment beyond Lua's userdata alignment, 8 bytes) "
		              "cannot live in a Lua userdata by value; bind them through "
		              "std::shared_ptr<T> (or std::unique_ptr<T>) instead");
		void* userData = Basics::allocateUserData(m_state, sizeof(T)); //allocate the userdata on the lua stack
		StackGuard guard(m_state); // T's constructor throws: drop the empty userdata
		T* obj = new (userData) T(std::forward<Args>(args)...); //call constructor via placement new
		guard.release();
		return obj;
	}

	/**
	 * @brief Get the type of a value on the stack
	*/
	Type getType(int index = -1) const;

	/**
	 * @brief Access a global scope variable from the script and push it to the stack
	 * @param name The name of the variable
	 * @return The type of the variable
	*/
	Type pushGlobalToStack(const char* name);

	/**
	 * @brief Writes the stack value into the global variable given by name
	 * @param name The name of the variable to write into
	*/
	void setGlobalFromStack(const char* name);

	/**
	 * @brief Get the number of values on the stack
	*/
	int getStackSize() const;

	/**
	 * @brief Run a full garbage collection cycle, finalizers (__gc) included.
	 *
	 * For determinism, not safety: finalizers of objects a run left behind
	 * otherwise run during a later run and spend its instruction budget. The
	 * collection itself is host-side (no budget); an error in a finalizer
	 * becomes a warning, as Lua does. Collecting frees only what is already
	 * unreachable; it does not drop references.
	 */
	void collectGarbage();

	/// One incremental step (lua_gc LUA_GCSTEP with @p kilobytes); true if
	/// it finished a cycle.
	bool collectGarbageStep(int kilobytes = 0);
	
	/**
	 * @brief Pop a number of values from the stack
	*/
	void popStack(int numValues) { return Basics::popStack(m_state, numValues); }

	/**
	 * @brief Get a value from the stack
	 * @param index The index of the value on the stack
	 * @return The value
	*/
	template <typename T>
	T getStackValue(int index) const { return Stack<T>::get(m_state, index); }
	template <typename T>
	T getArgument(int index) const { return Stack<T>::get(m_state, index); }

	/**
	 * @brief Get a value from the upvalue list
	 * @param index The index of the value in the upvalue list
	 * @return The value
	*/
	template <typename T>
	T getUpValue(int index) const { return getStackValue<T>(Basics::calcUpValueIndex(index)); }

	/**
	 * @brief check if the value on the stack is of the given type
	 * @param t The type to check against
	 * @param index The index of the value on the stack
	 * @return true if the value is of the given type, false otherwise
	*/
	bool isOfType(Type t, int index) const { return Basics::isOfType(m_state, t, index); }


	/**
	 * \brief create a new table with the given name
	 * This method pushes a new table onto the stack and calls the given function.
	 * If name is not null, the table will be added to the global scope with the given name.
	 * If name is null, the table will be left on the stack.
	 * @param name The name of the table in the global scope (if null the table will be left on the stack)
	 * @param workOnTable The function to call
	*/
	void createTable(const char* name, TableFunction workOnTable);

	/**
	 * \brief create a new metatable with the given name
	 * This method pushes a new table onto the stack and calls the given function.
	 * @param name The name of the metatable (may not be null)
	 * @param workOnTable The function to call
	*/
	void createMetaTable(const char* name, TableFunction workOnTable);

	/**
	 * \brief assign a metatable to the table on top of the stack
	 * This method assumes the table to work on is on top of the stack.
	 * @param name The name of the metatable
	 * @return true if the metatable was found and assigned, false otherwise
	*/
	bool assignMetaTable(const char* name);

	/**
	 * @brief Push a value to the stack
	 * @param value The value to push
	*/
	template <typename T>
	void pushToStack(T value) { return Stack<T>::push(m_state, value); }

	/**
	 * @brief Push a string by reference, without copying its bytes.
	 *
	 * The caller MUST guarantee that the buffer behind @p s outlives every Lua
	 * reference to it — i.e. either until lua_close, or until transferOwnership
	 * has handed the holding container to Lua's GC.
	 *
	 * @note Lua 5.5 only (lua_pushexternalstring; LUAEMBED_HAS_EXTERNAL_STRINGS).
	 * @note Mutating @p s while Lua holds a reference is undefined behavior;
	 *       Lua relies on string immutability for hash caching and interning.
	 */
#if LUAEMBED_HAS_EXTERNAL_STRINGS
	void pushExternalString(const std::string& s);
	void pushExternalString(std::string&&) = delete;
#endif

	/**
	 * @brief Anchor a C++ object in this state's registry, transferring its
	 *        lifetime to the Lua GC.
	 *
	 * The object is move-constructed onto the heap and held by a Lua userdata
	 * whose __gc deletes it. The userdata is anchored in the registry so the
	 * object survives until lua_close (or until you explicitly release the
	 * registry reference, which this API does not currently expose).
	 *
	 * Intended use: keep a container alive whose elements were previously
	 * published via pushExternalString. After this call the original is
	 * moved-from; do not access it.
	 *
	 * @note @p T must not relocate its elements when move-constructed
	 *       (std::vector, std::map, std::unordered_map, std::list,
	 *       std::deque; not std::array).
	 *       std::string is supported as a special case: the SBO/heap branch
	 *       in pushExternalString and here keeps the contract consistent
	 *       (SBO strings are copied at push time and need no anchoring;
	 *       heap strings are pointer-swapped into a registry-anchored holder).
	 */
	template <typename T>
	void transferOwnership(T&& obj) {
		// An lvalue would be copied: the caller's original keeps the buffer
		// pushExternalString published and frees it, leaving Lua dangling.
		static_assert(!std::is_lvalue_reference_v<T> && !std::is_const_v<std::remove_reference_t<T>>,
		              "luaembed: transferOwnership takes an rvalue — pass std::move(obj); "
		              "a copy would not keep the pushed external strings alive");
		using Owned = std::decay_t<T>;
		if constexpr (std::is_same_v<Owned, std::string> && LUAEMBED_HAS_EXTERNAL_STRINGS) {
			transferStringOwnership(std::forward<T>(obj));
		} else {
			auto* raw = new Owned(std::forward<T>(obj));
			anchorOwned(raw, &State::deleteTyped<Owned>);
		}
	}


	/**
	 * @brief reads the complete stack
	 * This method returns a simple list of all values on the stack. The values
	 * are not removed from the stack and provided in the order they are on the stack.
	 * 
	 * @return A list of all values on the stack (given as Generic objects)
	*/
	std::vector<Generic> getStack() {
		return Debug::readStack(m_state);
	}

	/**
	 * \brief returns the internal lua state
	*/

	lua_State* getState() const { return m_state; }

	/**
	 * \brief Get the registry for direct access
	 */
	Registry& getRegistry() { return m_registry; }

	/**
	 * @brief Class binding — register constructors, methods, properties, statics.
	 *
	 * Reach via the @ref binding member: `state.binding.constructor<Vec, ...>(...)`,
	 * `state.binding.method<Vec, &Vec::f>(...)`. See detail/StateBinding.hpp.
	 */

	/**
	 * @brief Limits — instruction budget, memory limit, interrupt: reach via
	 *        the @ref limits member. See detail/StateLimits.hpp.
	 */

	/**
	 * @brief Diagnostics — error logger / handler, warning sink, debug hook.
	 *
	 * Reach via the @ref diagnostics member: `state.diagnostics.setLogger(...)`,
	 * `state.diagnostics.installLogger<MemoryLogger>()`,
	 * `state.diagnostics.registerDebugHook(...)`. See detail/StateDiagnostics.hpp.
	 *
	 * @note The facade members (@ref variables, @ref binding, @ref diagnostics)
	 *       are declared at the very end of the class so they can be initialized
	 *       from the already-constructed VM members.
	 */

private:
	friend class Diagnostics; // reaches m_context and installDebugHook
	friend class Limits;      // reaches m_context
	friend void detail::masterHook(lua_State*, lua_Debug*); // borrowed-view ctor for the debug hook
	friend class detail::CallbackCall; // callFunction and the error helpers, unreported

	// Shared body of the VM-creating constructors.
	void initOwned(Library libraries, const Policy& policy);
	constexpr static const char* const HandleName = "StateHandle";

	static int dispatchMethod(lua_State* state);

	// Owner-only debug-hook plumbing behind Diagnostics::registerDebugHook.
	// Kept on State because the hook trampoline builds a borrowed-view State
	// through the private (StateContext*, lua_State*) constructor and the hook
	// slot's lifetime is tied to the owning State's destructor.
	void installDebugHook(DebugHook hook, int mask, int count);

	void anchorOwned(void* ptr, void (*deleter)(void*));
	void transferStringOwnership(std::string s);

	// Pops the error message from the top of the Lua stack (if any) and
	// returns it packaged as a LuaError. Made explicit so the stack effect
	// is visible at the call site: pair it with reportError(LuaError) for
	// the Lua-status path.
	LuaError popErrorFromStack(LuaError::Category category, LuaError::Status status);

	// Fans a LuaError out to the configured logger and handler. The logger
	// runs first so a throwing handler does not erase the log. No Lua-stack
	// side effects — use popErrorFromStack() to construct an error from the
	// stack, or construct a LuaError directly for synthetic failures.
	void reportError(LuaError err);

	// Choke-point for the "Lua API returned a status code" pattern. On Ok
	// this is a no-op that returns Ok; on any error status it pops the error
	// from the stack and dispatches to logger/handler. Both overloads exist
	// so callers that already hold a Status don't round-trip through int.
	LuaError::Status reportStatus(LuaError::Category category, int rawStatus);
	LuaError::Status reportStatus(LuaError::Category category, LuaError::Status status);
	template <NativeFunction Func>
	static int catchingNative(lua_State* state) {
		return detail::callCatching(state, [state]() -> int { return Func(state); });
	}

	// loadScript's result: a Load error from the stack, or InvalidKey
	// (nothing on the stack) reported with its own message.
	LuaError::Status reportLoadStatus(LuaError::Status status);

	// reportStatus for the status of callFunction, with the Ok path inline:
	// a host call that succeeds does not leave the header.
	LuaError::Status finishCall(int rawStatus) {
		const auto status = static_cast<LuaError::Status>(rawStatus);
		if (status == LuaError::Status::Ok) return status;
		return reportStatus(LuaError::Category::Runtime, status);
	}

	// Throws std::logic_error if this State does not own its lua_State.
	// `api` is the method name embedded in the message; each call site
	// documents the specific owner-only reason.
	void requireOwnedState(const char* api) const;

	template <typename U>
	static void deleteTyped(void* p) noexcept { delete static_cast<U*>(p); }

	// Shared tail for the *Returning overloads: read the top stack value via
	// Stack<T>::tryGet (which handles both class-pointer userdata and value
	// types correctly), then always pop the one return slot the caller's
	// pcall(..., 1) reserved. The earlier `getTypeFor<T>() == getType(-1)`
	// gate was broken for class pointers — every T* mapped to LightUserData
	// while bound objects live as full userdata, so the optional was always
	// nullopt for bound returns.
	//
	// Tuple/pair T: the call reserved one slot per element; each is read with
	// its own Stack<E>::tryGet and all slots are popped regardless of outcome.
	//
	// A result of the wrong type is reported as ResultTypeMismatch through
	// the handler, after the results are popped, (@p api and the function: @p name, or a reference when
	// null) and yields nullopt.
	template <typename T>
	std::optional<T> popTypedReturn(const char* api, const detail::CString* name) {
		static_assert(!detail::is_borrowed_string_v<T>,
		              "luaembed: std::string_view / const char* cannot be a return "
		              "type here — the Lua string is popped before you can read it. "
		              "Use std::string.");
		if constexpr (detail::is_tuple_like_v<T>) {
			constexpr int count = detail::resultCount<T>();
			std::optional<LuaError> error;
			std::optional<T> result = readTupleFromTop<T>(
				api, name, error, std::make_index_sequence<static_cast<std::size_t>(count)>{});
			popStack(count); // before the report: a throwing handler leaves the stack clean
			if (error) reportError(std::move(*error));
			return result;
		} else {
			std::optional<T> result = Stack<T>::tryGet(m_state, -1);
			if (result) {
				popStack(1);
				return result;
			}
			reportResultMismatch(api, name, &describeReadFailure<T>);
			return std::nullopt;
		}
	}

	template <typename T, std::size_t... I>
	std::optional<T> readTupleFromTop(const char* api, const detail::CString* name,
	                                  std::optional<LuaError>& error, std::index_sequence<I...>) {
		constexpr int count = static_cast<int>(sizeof...(I));
		// Element I sits at stack index -(count - I).
		std::tuple<std::optional<std::tuple_element_t<I, T>>...> parts{
			Stack<std::tuple_element_t<I, T>>::tryGet(m_state, static_cast<int>(I) - count)...};
		if (!(std::get<I>(parts).has_value() && ...)) {
			const bool ok[] = {std::get<I>(parts).has_value()...};
			constexpr NativeFunction describers[] = {&describeReadFailure<std::tuple_element_t<I, T>>...};
			int first = 0;
			while (ok[first]) ++first;
			error = resultTypeMismatch(api, name, first + 1, count - first, describers[first]);
			return std::nullopt;
		}
		return T(std::move(*std::get<I>(parts))...);
	}

	// Raises the Lua error Stack<T>::get gives for the value on top; run
	// protected by resultTypeMismatch only to obtain its message.
	template <typename T>
	static int describeReadFailure(lua_State* state) {
		(void)Stack<T>::get(state, -1);
		return 0;
	}

	/// Why the value at @p slot is not of the type @p describer reads (the
	/// message Stack<T>::get raises, "number expected, got nil"). Stack unchanged.
	std::string readFailureReason(int slot, NativeFunction describer);
	/// The ResultTypeMismatch error for result @p position (1-based), found
	/// @p depth slots below the top, with the message @p describer raises.
	/// Stack unchanged.
	LuaError resultTypeMismatch(const char* api, const detail::CString* name, int position,
	                            int depth, NativeFunction describer);
	/// The single-result failure path, out of line to keep the read inline:
	/// pops the result, then reports its resultTypeMismatch.
	void reportResultMismatch(const char* api, const detail::CString* name, NativeFunction describer);

	/**
	 * @brief loads a function from the global scope onto the stack
	 * @param funcName The name of the function
	 * @return true if the function was found and loaded, false otherwise
	*/
	bool loadFunction(const detail::CString& funcName);

	/**
	 * @brief First half of the executeFunction* calls: reserve Lua stack room
	 *        for @p numArgs arguments and @p numResults results, then push the
	 *        function @p name.
	 *
	 * Reports FunctionNotFound or StackOverflow itself (with @p api in the
	 * message) and leaves the stack unchanged on failure. On Ok the function
	 * is on top.
	 */
	LuaError::Status prepareCall(const char* api, const detail::CString& name,
	                             std::size_t numArgs, int numResults);
	/// prepareCall for a referenced function; throws std::logic_error (stack
	/// unchanged) if @p fn belongs to another VM or its VM is gone.
	LuaError::Status prepareCall(const char* api, const LuaRef& fn,
	                             std::size_t numArgs, int numResults);
	// Shared by both prepareCall overloads: the stack room check, and its
	// error report (with @p callee in the message).
	bool hasCallStackRoom(std::size_t numArgs, int numResults);
	LuaError::Status reportCallStackOverflow(const char* api, std::string_view callee,
	                                         std::size_t numArgs, int numResults);

	/// Second half of executeFunction: push the arguments above the function
	/// prepareCall left on top, then call it.
	template <int NumRet, typename... Args>
	LuaError::Status pushArgumentsAndCall(const Args&... args) {
		if constexpr ((detail::is_nothrow_push_v<std::decay_t<const Args>> && ...)) {
			(Stack<std::decay_t<const Args>>::push(m_state, args), ...);
		} else {
			// A throwing push (e.g. a non-owning shared_ptr) must not leave the
			// function and the earlier arguments behind.
			StackGuard pushGuard(m_state);
			(Stack<std::decay_t<const Args>>::push(m_state, args), ...);
			pushGuard.release();
		}
		return finishCall(callFunction(sizeof...(args), NumRet));
	}

	/**
	 * @brief calls a function that is on the stack
	 * @param numArgs The number of arguments that are on the stack
	 * @param numResults The number of results that are expected
	 * @return The status of the lua virtual machine
	*/
	int callFunction(int numArgs, int numResults);

	using StateContext = detail::StateContext;

	// m_isMain MUST stay declared before m_context: m_context's initializer
	// writes m_isMain via a bool& out-param, and a default-init that runs
	// AFTER would silently clobber the write (every State becomes non-main).
	lua_State*          m_state;
	bool                m_isMain = false;
	StateContext*       m_context;
	Registry            m_registry;
	// A deque: a callback may register further methods while it runs, and
	// push_back must not move the one being called.
	std::deque<Method>  m_callbacks;

public:
	// Facade sub-objects. Declared last so their initializers see the already-
	// constructed VM members: `variables` copies m_state by value, so it must
	// outlive nothing but be constructed after it; `binding`/`diagnostics` bind
	// to *this. None are copyable or movable.
	Variables   variables{m_state};
	Binding     binding{*this};
	Diagnostics diagnostics{*this};
	Limits      limits{*this};
};

} // namespace Lua

// NOTE: the Bind template implementations are intentionally NOT included here.
// State.hpp stays free of binding implementation; the binding facade members
// (state.binding.*) are dependent forwarders that only need Bind's declaration.
// Translation units that actually register classes include <luaembed/Bind.hpp>,
// which pulls in this header and then defines the Bind templates against a
// complete State.

#endif // LUAEMBED_STATE_HPP