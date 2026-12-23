// Interpreter- and allocator-bound script workloads: shows what compiler
// options do to Lua itself, not to the binding layer (#89, #92).
//
// Build in Release:
//   cmake -DLUAEMBED_BUILD_BENCHMARKS=ON ..  &&  cmake --build . --config Release --target luaembed_bench_script

#include <luaembed/State.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace Lua;

namespace {
constexpr int kRuns = 5;
const char* g_filter = nullptr; // argv[1]: run only cases whose label contains it

void runCase(State& lua, const char* label, const char* call, double perOps) {
	if (g_filter != nullptr && std::strstr(label, g_filter) == nullptr) return;
	double best = 1e300;
	for (int run = 0; run < kRuns; ++run) {
		const auto start = std::chrono::steady_clock::now();
		if (lua.loadAndExecuteScript(call) != LuaError::Status::Ok) {
			std::printf("%-34s FAILED\n", label);
			return;
		}
		const auto end = std::chrono::steady_clock::now();
		best = std::min(best, std::chrono::duration<double, std::milli>(end - start).count());
	}
	std::printf("%-34s %8.2f ms  (%6.1f ns/op)\n", label, best, best * 1e6 / perOps);
}
} // namespace

int main(int argc, char** argv) {
	if (argc > 1) g_filter = argv[1];
	State lua(State::LibBase | State::LibString | State::LibTable | State::LibMath);
	const char* setup = R"(
		function fib(n) if n < 2 then return n end return fib(n-1) + fib(n-2) end
		function arith(n) local s = 0.0 for i = 1, n do s = s + (i % 7) * 0.5 - i // 3 end return s end
		function tables(n) local t = {} for i = 1, n do t[i] = i end local s = 0 for i = 1, n do s = s + t[i] end return s end
		function hashes(n) local t = {} for i = 1, n do t["k" .. (i % 1000)] = i end return t end
		function smalltabs(n) local last for i = 1, n do last = {i, i, x = i} end return last end
		function strings(n) local parts = {} for i = 1, n do parts[#parts + 1] = tostring(i) end return table.concat(parts) end
		function closures(n) local s = 0 for i = 1, n do local f = function() return i end s = s + f() end return s end
		function methods(n)
			local mt = {} mt.__index = mt
			function mt:inc() self.v = self.v + 1 end
			local o = setmetatable({v = 0}, mt)
			for i = 1, n do o:inc() end return o.v
		end
	)";
	if (lua.loadAndExecuteScript(setup) != LuaError::Status::Ok) return 1;
	runCase(lua, "fib(30) recursive calls", "fib(30)", 1664079);
	runCase(lua, "arith 5M", "arith(5000000)", 5e6);
	runCase(lua, "array write+read 2M", "tables(2000000)", 4e6);
	runCase(lua, "hash keys + concat 1M", "hashes(1000000)", 1e6);
	runCase(lua, "small tables 2M (alloc/GC)", "smalltabs(2000000)", 2e6);
	runCase(lua, "tostring + table.concat 1M", "strings(1000000)", 1e6);
	runCase(lua, "closures 2M (alloc/GC)", "closures(2000000)", 2e6);
	runCase(lua, "metatable methods 3M", "methods(3000000)", 3e6);
	return 0;
}
