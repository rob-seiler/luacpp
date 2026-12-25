// C++20 named-module wrapper for luaembed.
//
// All public headers are pulled in via the global module fragment so that
// internal cyclic dependencies (State <-> Table <-> Registry) keep working
// through forward-declares — exactly as in the static-library build. The
// module surface below re-exports only what consumers are meant to reach.
//
// Build only when LUAEMBED_BUILD_MODULE=ON is passed to CMake (requires a
// CMake >= 3.28 toolchain with C++20 module support). The default static
// library at include/luaembed/*.hpp remains unchanged and authoritative.

module;

#include <luaembed/ArrayView.hpp>
#include <luaembed/Options.hpp>
#include <luaembed/Basics.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/Debug.hpp>
#include <luaembed/ErrorHandling.hpp>
#include <luaembed/File.hpp>
#include <luaembed/Function.hpp>
#include <luaembed/Generic.hpp>
#include <luaembed/IsolatedRun.hpp>
#include <luaembed/FieldProxy.hpp>
#include <luaembed/LuaRef.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/PoolAllocator.hpp>
#include <luaembed/Registry.hpp>
#include <luaembed/ScriptError.hpp>
#include <luaembed/Stack.hpp>
#include <luaembed/StackGuard.hpp>
#include <luaembed/State.hpp>
#include <luaembed/Synchronize.hpp>
#include <luaembed/Table.hpp>
#include <luaembed/Type.hpp>
#include <luaembed/Validity.hpp>
#include <luaembed/TypeMismatchException.hpp>
#include <luaembed/Version.hpp>
#include <luaembed/WarningHandling.hpp>

export module luaembed;

export namespace Lua {

// Core state and table abstractions
using ::Lua::State;
using ::Lua::Table;
using ::Lua::Registry;
using ::Lua::File;
using ::Lua::LuaRef;
using ::Lua::FieldProxy;
using ::Lua::IsolatedRun;
using ::Lua::IsolationOptions;

using ::Lua::Variables;
using ::Lua::Binding;
using ::Lua::Diagnostics;
using ::Lua::Limits;
using ::Lua::StatePolicy;
using ::Lua::PoolAllocator;

// Value / type machinery
using ::Lua::Generic;
using ::Lua::Type;
using ::Lua::toString;
using ::Lua::Basics;
using ::Lua::TypeMismatchException;

// Class binding
using ::Lua::Metatable;
using ::Lua::DefaultMetatable;
using ::Lua::Bind;
using ::Lua::EnumCheck;
using ::Lua::Synchronize;
using ::Lua::Validity;
using ::Lua::ArrayView;
using ::Lua::AnyArrayView;
using ::Lua::ElementType;
using ::Lua::Options;
using ::Lua::Args;
using ::Lua::resolve;

// Used by a Metatable<T> specialization (docs/class-binding.md).
namespace detail {
using ::Lua::detail::registerDefaultMetatable;
}

// Stack interface
using ::Lua::Stack;
using ::Lua::pushToStack;
using ::Lua::getStackValue;
using ::Lua::StackGuard;
using ::Lua::AssertionStackGuard;
using ::Lua::DefaultStackGuard;

// Error handling
using ::Lua::LuaError;
using ::Lua::LuaException;
using ::Lua::ScriptError;
using ::Lua::LuaMessage;
using ::Lua::operator<<;
using ::Lua::ErrorPolicy;
using ::Lua::Traceback;
using ::Lua::ErrorLogger;
using ::Lua::StreamLogger;
using ::Lua::MemoryLogger;
using ::Lua::CallbackLogger;
using ::Lua::ErrorHandler;
using ::Lua::ThrowHandler;
using ::Lua::CallbackHandler;
using ::Lua::WarningLogger;
using ::Lua::StreamWarningLogger;
using ::Lua::MemoryWarningLogger;
using ::Lua::CallbackWarningLogger;
using ::Lua::describe;

// Versioning
using ::Lua::Version;
using ::Lua::LuaEmbedVersion;

// Debug
using ::Lua::Debug;
using ::Lua::DebugInfo;
using ::Lua::EventCodes;
using ::Lua::MaskCall;
using ::Lua::MaskReturn;
using ::Lua::MaskLine;
using ::Lua::MaskCount;

} // namespace Lua
