// Per-run isolation (#106): a fresh State per run against an IsolatedRun on a
// kept State and a plain call on a kept State. Each run evaluates the same
// small script; the fresh State also opens its libraries, binds a class and
// compiles the script.
//
// Build in Release:
//   cmake -DLUACPP_BUILD_BENCHMARKS=ON ..  &&  cmake --build . --config Release --target luacpp_bench_isolation

#include <luacpp/Bind.hpp>
#include <luacpp/IsolatedRun.hpp>
#include <luacpp/Metatable.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>

using namespace Lua;

namespace {
constexpr int kRuns = 2000;
constexpr int kRepeats = 5;
constexpr State::Library kLibraries =
    State::LibBase | State::LibMath | State::LibString | State::LibTable | State::LibUTF8;

const char* const kScript = R"(
	local sum = 0
	for i = 1, 50 do sum = sum + math.floor(i * station:factor()) end
	return sum + #string.format("%d", sum)
)";

struct Station {
	double factor() const { return 1.5; }
};

void bind(State& lua) {
	Metatable<Station>::registerMetatable(lua);
	lua.binding.method<Station, &Station::factor>("factor");
}

template <typename Body>
void measure(const char* label, Body body) {
	double best = 1e300;
	for (int repeat = 0; repeat < kRepeats; ++repeat) {
		const auto start = std::chrono::steady_clock::now();
		for (int run = 0; run < kRuns; ++run) {
			if (!body()) {
				std::printf("%-40s FAILED\n", label);
				return;
			}
		}
		const auto end = std::chrono::steady_clock::now();
		best = std::min(best, std::chrono::duration<double, std::micro>(end - start).count());
	}
	std::printf("%-40s %8.1f us/run\n", label, best / kRuns);
}
} // namespace

int main() {
	Station station;

	measure("fresh State (open, bind, compile)", [&] {
		State lua(kLibraries);
		bind(lua);
		lua.variables.write("station", std::ref(station));
		const std::optional<LuaRef> chunk = lua.load(kScript, "=eval");
		return chunk && lua.executeFunctionReturning<int>(*chunk).has_value();
	});

	State kept(kLibraries);
	bind(kept);
	const std::optional<LuaRef> chunk = kept.load(kScript, "=eval");
	if (!chunk) return 1;

	measure("IsolatedRun on a kept State (with GC)", [&] {
		IsolatedRun run(kept);
		run.environment().setField("station", std::ref(station));
		return run.executeReturning<int>(*chunk).has_value();
	});

	kept.variables.write("station", std::ref(station));
	measure("plain call on a kept State", [&] {
		return kept.executeFunctionReturning<int>(*chunk).has_value();
	});
	measure("plain call + full GC on a kept State", [&] {
		const bool ok = kept.executeFunctionReturning<int>(*chunk).has_value();
		kept.collectGarbage();
		return ok;
	});
	return 0;
}
