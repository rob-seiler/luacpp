// Host -> Lua call cost: many short executeFunction calls from C++.
//
// Build in Release:
//   cmake -DLUAEMBED_BUILD_BENCHMARKS=ON ..  &&  cmake --build . --config Release --target luaembed_bench_hostcall

#include <luaembed/State.hpp>

#include <lua/lua.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace Lua;

namespace {

constexpr int kIterations = 1'000'000;
constexpr int kRuns = 7;
const char* g_filter = nullptr; // argv[1]: run only cases whose label contains it

template <typename F>
void runCase(const char* label, F&& call) {
	if (g_filter != nullptr && std::strstr(label, g_filter) == nullptr) return;
	double best = 1e300;
	for (int run = 0; run < kRuns; ++run) {
		const auto start = std::chrono::steady_clock::now();
		for (int i = 0; i < kIterations; ++i) call(i);
		const auto end = std::chrono::steady_clock::now();
		best = std::min(best, std::chrono::duration<double, std::nano>(end - start).count());
	}
	std::printf("%-34s %7.1f ns/op\n", label, best / kIterations);
}

} // namespace

int main(int argc, char** argv) {
	if (argc > 1) g_filter = argv[1];
	State lua(State::LibBase);
	if (lua.loadAndExecuteScript("function noop() end function add(a, b) return a + b end") !=
	    LuaError::Status::Ok) {
		return 1;
	}
	// Floor: the bare C API calls a host call cannot avoid.
	lua_State* L = lua.getState();
	runCase("raw lua_getglobal+pcall noop()", [&](int) {
		lua_getglobal(L, "noop");
		lua_pcall(L, 0, 0, 0);
	});
	runCase("raw lua_getglobal+pcall add(i, 1)", [&](int i) {
		lua_getglobal(L, "add");
		lua_pushinteger(L, i);
		lua_pushinteger(L, 1);
		lua_pcall(L, 2, 0, 0);
	});
	runCase("raw ... add(i, 1) + read int", [&](int i) {
		lua_getglobal(L, "add");
		lua_pushinteger(L, i);
		lua_pushinteger(L, 1);
		lua_pcall(L, 2, 1, 0);
		int isInteger = 0;
		volatile lua_Integer r = lua_tointegerx(L, -1, &isInteger);
		(void)r;
		lua_pop(L, 1);
	});
	runCase("executeFunction noop()", [&](int) { lua.executeFunction("noop"); });
	runCase("executeFunction add(i, 1)", [&](int i) { lua.executeFunction("add", i, 1); });
	runCase("executeFunctionReturning<int>", [&](int i) {
		volatile auto r = lua.executeFunctionReturning<int>("add", i, 1);
		(void)r;
	});
	return 0;
}
