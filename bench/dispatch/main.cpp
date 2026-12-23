// Member-access microbenchmark for bound classes (issues #34, call path).
//
// Each case runs a tight Lua loop over one kind of access and reports the
// best-of-N time per iteration. Build in Release:
//   cmake -DLUAEMBED_BUILD_BENCHMARKS=ON ..  &&  cmake --build . --config Release --target luaembed_bench_dispatch

#include <luaembed/State.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/Bind.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

using namespace Lua;

namespace {

struct Counter {            // methods only
	int value = 0;
	void inc() { ++value; }
};

struct Props {              // methods + properties
	int value = 0;
	void inc() { ++value; }
};

struct BaseCounter {
	int value = 0;
	void inc() { ++value; }
};
struct DerivedCounter : BaseCounter {};           // inherits a method-only base

struct BaseProps {
	int value = 0;
	void inc() { ++value; }
};
struct DerivedProps : BaseProps {};               // inherits methods + properties

struct Left  { double pad[2] = {0, 0}; int l = 0; void incL() { ++l; } };
struct Right { int r = 0; void incR() { ++r; } };
struct Both : Left, Right {};                     // multiple inheritance

constexpr int kIterations = 2'000'000;
constexpr int kRuns       = 5;

void bindAll(State& lua) {
	Metatable<Counter>::registerMetatable(lua);
	lua.binding.constructor<Counter>("Counter");
	lua.binding.method<Counter, &Counter::inc>("inc");

	Metatable<Props>::registerMetatable(lua);
	lua.binding.constructor<Props>("Props");
	lua.binding.method<Props, &Props::inc>("inc");
	lua.binding.property<Props, &Props::value>("value");

	Metatable<BaseCounter>::registerMetatable(lua);
	Metatable<DerivedCounter>::registerMetatable(lua);
	lua.binding.base<DerivedCounter, BaseCounter>();
	lua.binding.method<BaseCounter, &BaseCounter::inc>("inc");
	lua.binding.constructor<DerivedCounter>("DerivedCounter");

	Metatable<BaseProps>::registerMetatable(lua);
	Metatable<DerivedProps>::registerMetatable(lua);
	lua.binding.base<DerivedProps, BaseProps>();
	lua.binding.method<BaseProps, &BaseProps::inc>("inc");
	lua.binding.property<BaseProps, &BaseProps::value>("value");
	lua.binding.constructor<DerivedProps>("DerivedProps");

	Metatable<Left>::registerMetatable(lua);
	Metatable<Right>::registerMetatable(lua);
	Metatable<Both>::registerMetatable(lua);
	lua.binding.base<Both, Left>();
	lua.binding.base<Both, Right>();
	lua.binding.method<Left, &Left::incL>("incL");
	lua.binding.method<Right, &Right::incR>("incR");
	lua.binding.constructor<Both>("Both");
}

const char* g_filter = nullptr; // argv[1]: run only cases whose label contains it

void runCase(State& lua, const char* label, const char* setup, const char* body) {
	if (g_filter != nullptr && std::strstr(label, g_filter) == nullptr) return;
	const std::string script =
		std::string(setup) + "\nfor i = 1, " + std::to_string(kIterations) +
		" do " + body + " end";

	double best = 1e300;
	for (int run = 0; run < kRuns; ++run) {
		const auto start = std::chrono::steady_clock::now();
		if (lua.loadAndExecuteScript(script) != LuaError::Status::Ok) {
			std::printf("%-34s FAILED\n", label);
			return;
		}
		const auto end = std::chrono::steady_clock::now();
		best = std::min(best, std::chrono::duration<double, std::nano>(end - start).count());
	}
	std::printf("%-34s %7.1f ns/op\n", label, best / kIterations);
}

} // namespace

int main(int argc, char** argv) {
	if (argc > 1) g_filter = argv[1];
	State lua(State::LibBase);
	bindAll(lua);

	lua.registerNativeFunction("noop", [](lua_State*) -> int { return 0; });
	lua.registerNativeFunction("wrapState", [](lua_State* lvm) -> int {
		State L(lvm);
		return 0;
	});

	lua.registerNativeFunction("checkBase", [](lua_State* lvm) -> int {
		detail::checkUserData<BaseCounter>(lvm, 1);
		return 0;
	});
	lua.binding.constructor<BaseCounter>("BaseCounter");

	runCase(lua, "empty loop",                         "",                       "");
	runCase(lua, "C function, empty",                  "local f = noop",         "f()");
	runCase(lua, "C function, builds State wrapper",   "local f = wrapState",    "f()");
	runCase(lua, "type check, exact",                  "local f, o = checkBase, BaseCounter()",    "f(o)");
	runCase(lua, "type check, via base cast",          "local f, o = checkBase, DerivedCounter()", "f(o)");
	runCase(lua, "lookup only (no call)",              "local o = Counter()",    "local m = o.inc");
	runCase(lua, "method, methods-only class",         "local o = Counter()",    "o:inc()");
	runCase(lua, "method, class with properties",      "local o = Props()",      "o:inc()");
	runCase(lua, "property read",                      "local o = Props()",      "local v = o.value");
	runCase(lua, "property write",                     "local o = Props()",      "o.value = i");
	runCase(lua, "inherited method, methods-only",     "local o = DerivedCounter()", "o:inc()");
	runCase(lua, "inherited method, with properties",  "local o = DerivedProps()",   "o:inc()");
	runCase(lua, "inherited property read",            "local o = DerivedProps()",   "local v = o.value");
	runCase(lua, "multiple inheritance, 2nd base",     "local o = Both()",       "o:incR()");
	return 0;
}
