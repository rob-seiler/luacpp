// Allocation-heavy scripts under Lua's default allocator and PoolAllocator.
//
// Build in Release:
//   cmake -DLUAEMBED_BUILD_BENCHMARKS=ON ..  &&  cmake --build . --config Release --target luaembed_bench_alloc

#include <luaembed/PoolAllocator.hpp>
#include <luaembed/State.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace Lua;

namespace {

constexpr int kRuns = 5;

const char* kSetup = R"(
	function fib(n) if n < 2 then return n end return fib(n-1) + fib(n-2) end
	function hashes(n) local t = {} for i = 1, n do t["k" .. (i % 1000)] = i end return t end
	function smalltabs(n) local last for i = 1, n do last = {i, i, x = i} end return last end
	function strings(n) local parts = {} for i = 1, n do parts[#parts + 1] = tostring(i) end return table.concat(parts) end
	function closures(n) local s = 0 for i = 1, n do local f = function() return i end s = s + f() end return s end
	function tree(d) if d == 0 then return {} end return {tree(d-1), tree(d-1)} end
	function trees(n) for i = 1, n do tree(12) end end
)";

struct Case {
	const char* label;
	const char* call;
};

const Case kCases[] = {
	{"fib(30) (no allocation)", "fib(30)"},
	{"hash keys + concat 1M", "hashes(1000000)"},
	{"small tables 2M", "smalltabs(2000000)"},
	{"tostring + table.concat 1M", "strings(1000000)"},
	{"closures 2M", "closures(2000000)"},
	{"binary trees depth 12 x100", "trees(100)"},
};

double measure(State& lua, const char* call) {
	double best = 1e300;
	for (int run = 0; run < kRuns; ++run) {
		const auto start = std::chrono::steady_clock::now();
		if (lua.loadAndExecuteScript(call) != LuaError::Status::Ok) return -1;
		const auto end = std::chrono::steady_clock::now();
		best = std::min(best, std::chrono::duration<double, std::milli>(end - start).count());
	}
	return best;
}

} // namespace

int main() {
	const auto libs = State::LibBase | State::LibString | State::LibTable;
	State standard(libs);
	PoolAllocator pool;
	State pooled(libs, &PoolAllocator::allocate, &pool);
	if (standard.loadAndExecuteScript(kSetup) != LuaError::Status::Ok ||
	    pooled.loadAndExecuteScript(kSetup) != LuaError::Status::Ok) {
		return 1;
	}
	std::printf("%-30s %12s %12s %8s\n", "", "default ms", "pool ms", "change");
	for (const Case& c : kCases) {
		const double a = measure(standard, c.call);
		const double b = measure(pooled, c.call);
		std::printf("%-30s %12.1f %12.1f %+7.0f%%\n", c.label, a, b, (b - a) / a * 100);
	}
	return 0;
}
