// Conway's Game of Life: the C++ class Grid holds the cells and computes the
// generations, simulation.lua places the patterns and runs the loop.
//
//   LuaExample_gameoflife [--plain]    --plain: print the frames one after
//                                      another instead of animating them

#include <luaembed/Bind.hpp>
#include <luaembed/File.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

#include "Grid.hpp"

#include <chrono>
#include <cstring>
#include <iostream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

// Lets the Windows console interpret the escape sequences of beginFrame.
void enableAnsi() {
#ifdef _WIN32
	HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
	DWORD mode = 0;
	if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
		SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
	}
#endif
}

} // namespace

int main(int argc, char** argv) {
	const bool animate = argc < 2 || std::strcmp(argv[1], "--plain") != 0;
	if (animate) enableAnsi();

	Lua::State lua(Lua::State::LibBase | Lua::State::LibIO);

	// The class. tostring(grid) uses Grid::toString without further ado.
	Lua::Metatable<Grid>::registerMetatable(lua);
	lua.binding.constructor<Grid, int, int>("Grid");
	lua.binding.method<Grid, &Grid::set>("set");
	lua.binding.method<Grid, &Grid::get>("get");
	lua.binding.method<Grid, &Grid::clear>("clear");
	lua.binding.method<Grid, &Grid::countAlive>("countAlive");
	lua.binding.method<Grid, &Grid::step>("step");
	lua.binding.readOnlyProperty<Grid, &Grid::width>("width");
	lua.binding.readOnlyProperty<Grid, &Grid::height>("height");
	lua.binding.readOnlyProperty<Grid, &Grid::generation>("generation");

	lua.registerMethod("beginFrame", [animate](Lua::State&) {
		if (animate) {
			std::this_thread::sleep_for(std::chrono::milliseconds(150));
			std::cout << "\033[2J\033[H" << std::flush;
		} else {
			std::cout << std::endl;
		}
		return 0;
	});

	// The build copies the script next to the executable. An error, a missing
	// file included, is logged to std::cerr with its position in the file.
	const Lua::File script = Lua::File(argv[0]).parent_path() / "simulation.lua";
	return lua.loadAndExecuteScript(script) == Lua::LuaError::Status::Ok ? 0 : 1;
}
