#ifndef LUACPP_DETAIL_PROJECTVERSION_HPP
#define LUACPP_DETAIL_PROJECTVERSION_HPP

// luacpp's version: the single source. CMakeLists.txt reads these three
// lines for project(luacpp VERSION ...) and the package version file.
// Macros on purpose: usable in #if, and CMake parses these lines.
// NOLINTBEGIN(*-macro-to-enum)
#define LUACPP_VERSION_MAJOR 0
#define LUACPP_VERSION_MINOR 4
#define LUACPP_VERSION_PATCH 2
// NOLINTEND(*-macro-to-enum)

#endif // LUACPP_DETAIL_PROJECTVERSION_HPP
