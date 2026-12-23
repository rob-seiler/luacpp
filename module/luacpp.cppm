// C++20 named-module wrapper for luacpp.
//
// All public headers are pulled in via the global module fragment so that
// internal cyclic dependencies (State <-> Table <-> Registry) keep working
// through forward-declares — exactly as in the static-library build. The
// module surface below re-exports only what consumers are meant to reach.
//
// Build only when LUACPP_BUILD_MODULE=ON is passed to CMake (requires a
// CMake >= 3.28 toolchain with C++20 module support). The default static
// library at include/luacpp/*.hpp remains unchanged and authoritative.

module;

#include <luacpp/ArrayView.hpp>
#include <luacpp/Options.hpp>
#include <luacpp/Basics.hpp>
#include <luacpp/Bind.hpp>
#include <luacpp/Debug.hpp>
#include <luacpp/ErrorHandling.hpp>
#include <luacpp/File.hpp>
#include <luacpp/Function.hpp>
#include <luacpp/Generic.hpp>
#include <luacpp/IsolatedRun.hpp>
#include <luacpp/FieldProxy.hpp>
#include <luacpp/LuaRef.hpp>
#include <luacpp/Metatable.hpp>
#include <luacpp/PoolAllocator.hpp>
#include <luacpp/Registry.hpp>
#include <luacpp/ScriptError.hpp>
#include <luacpp/Stack.hpp>
#include <luacpp/StackGuard.hpp>
#include <luacpp/State.hpp>
#include <luacpp/Synchronize.hpp>
#include <luacpp/Table.hpp>
#include <luacpp/Type.hpp>
#include <luacpp/Validity.hpp>
#include <luacpp/TypeMismatchException.hpp>
#include <luacpp/Version.hpp>
#include <luacpp/WarningHandling.hpp>

export module luacpp;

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
using ::Lua::LuaCppVersion;

// Debug
using ::Lua::Debug;
using ::Lua::DebugInfo;
using ::Lua::EventCodes;
using ::Lua::MaskCall;
using ::Lua::MaskReturn;
using ::Lua::MaskLine;
using ::Lua::MaskCount;

} // namespace Lua
