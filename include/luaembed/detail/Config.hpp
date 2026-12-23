#ifndef LUAEMBED_DETAIL_CONFIG_HPP
#define LUAEMBED_DETAIL_CONFIG_HPP

// Capability detection for the optional, additively-gated modern-C++ surface.
//
// Policy: C++17 is luaembed's mandatory baseline and never moves. Newer
// language/library features are NEVER required to build or use the library.
// They light up automatically when the *consumer's* compile mode provides
// them — detected here via standard feature-test macros, not via a manual
// opt-in flag the user could set inconsistently with their actual toolchain.
//
// "detect, don't declare": nothing here asks the consumer to switch a feature
// on. The only user-facing knob is the negative override LUAEMBED_NO_MODERN,
// which force-disables every gated path regardless of detection — an escape
// hatch for a toolchain whose stdlib advertises a feature but ships it broken.
// Define it before including any luaembed header.
//
// Each capability is exposed as an always-defined LUAEMBED_HAS_* macro (1/0) so
// consumer code can branch on it with #if without worrying about whether the
// macro exists.

#if defined(__has_include)
#  if __has_include(<version>)
#    include <version>   // canonical home of the __cpp_lib_* macros (C++20+)
#  endif
#endif

// std::span — C++20 (P0122, __cpp_lib_span). Gates the span-based overloads of
// the array-argument call entry points in State, which let callers pass a
// contiguous range instead of a (pointer, length) pair.
#if defined(__cpp_lib_span) && __cpp_lib_span >= 202002L && !defined(LUAEMBED_NO_MODERN)
#  define LUAEMBED_HAS_SPAN 1
#else
#  define LUAEMBED_HAS_SPAN 0
#endif

// Lua version luaembed is built against: 504 or 505, as LUA_VERSION_NUM. Set by
// CMake (LUAEMBED_LUA_VERSION) on the luaembed target, so the headers need not
// include lua.h; src/LuaCompat.hpp checks that it matches the Lua headers.
#ifndef LUAEMBED_LUA_VERSION_NUM
#  define LUAEMBED_LUA_VERSION_NUM 505
#endif

// lua_pushexternalstring — Lua 5.5. Gates State::pushExternalString and
// Basics::pushExternalString (transferOwnership works on both versions).
#if LUAEMBED_LUA_VERSION_NUM >= 505
#  define LUAEMBED_HAS_EXTERNAL_STRINGS 1
#else
#  define LUAEMBED_HAS_EXTERNAL_STRINGS 0
#endif

#endif // LUAEMBED_DETAIL_CONFIG_HPP
