// The core of embedding: run a script, exchange values with it, let it call
// C++ and call it from C++, handle its errors.

#include <luaembed/State.hpp>

#include <cmath>
#include <iostream>
#include <optional>
#include <string>

int main() {
	// No standard library is open by default; this script needs print.
	Lua::State lua(Lua::State::LibBase);

	// C++ -> Lua: globals, and functions the script can call. A capture keeps
	// state on the C++ side.
	int calls = 0;
	lua.variables.write("user", std::string("Ada"));
	lua.registerMethod("hypot", [&calls](Lua::State& s) {
		++calls;
		return s.setReturnValue(std::hypot(s.getArgument<double>(1), s.getArgument<double>(2)));
	});

	const auto status = lua.loadAndExecuteScript(R"(
		print("Hello from Lua, " .. user)
		distance = hypot(3, 4)

		config = { window = { width = 800, title = "Demo" } }

		function greet(name, times)
			return name .. " x" .. times
		end
	)");
	if (status != Lua::LuaError::Status::Ok) return 1; // already logged to std::cerr

	// Lua -> C++: reads are typed; a missing or different value is nullopt.
	const std::optional<double> distance = lua.variables.read<double>("distance");
	std::cout << "distance = " << distance.value_or(-1) << " after " << calls << " call(s)\n";
	std::cout << "a missing global: "
	          << (lua.variables.read<int>("missing") ? "found" : "nullopt") << '\n';

	// Paths into nested tables, to read and to write.
	lua.variables["config"]["window"]["width"] = 1024;
	std::cout << lua.variables["config"]["window"]["title"].get<std::string>() << ": "
	          << lua.variables["config"]["window"]["width"].get<int>() << " wide\n";

	// Call a Lua function and read its result.
	if (const auto greeting = lua.executeFunctionReturning<std::string>("greet", "Bob", 3)) {
		std::cout << "greet returned \"" << *greeting << "\"\n";
	}

	// A failing script returns its status; the message goes to the logger,
	// std::cerr by default. The state stays usable.
	std::cout << "Now a script with an error:\n" << std::flush;
	const auto failed = lua.loadAndExecuteScript("local t = nil; print(t.field)");
	std::cout << "status: " << Lua::describe(failed) << '\n';

	return distance == 5.0 && failed == Lua::LuaError::Status::RuntimeError ? 0 : 1;
}
