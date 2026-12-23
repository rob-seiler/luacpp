#ifndef LUAEMBED_DETAIL_PROJECTVERSION_HPP
#define LUAEMBED_DETAIL_PROJECTVERSION_HPP

// luaembed's version: the single source. CMakeLists.txt reads these three
// lines for project(luaembed VERSION ...) and the package version file.
// Macros on purpose: usable in #if, and CMake parses these lines.
// NOLINTBEGIN(*-macro-to-enum)
#define LUAEMBED_VERSION_MAJOR 0
#define LUAEMBED_VERSION_MINOR 4
#define LUAEMBED_VERSION_PATCH 2
// NOLINTEND(*-macro-to-enum)

#endif // LUAEMBED_DETAIL_PROJECTVERSION_HPP
