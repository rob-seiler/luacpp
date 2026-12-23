// luacpp's side of LuaBridge3's binding benchmarks (Benchmarks/ in
// https://github.com/kunitoki/LuaBridge3, MIT, inspired by ThePhD's
// lua-bindings-shootout): the same scenarios, types (benchmark_common.hpp)
// and scripts, written the way a luacpp user would write them.
//
// Where luacpp has no direct counterpart the choice is noted at the scenario:
// - free functions are bound with binding.staticFunction on a table and
//   aliased to a global once in setup, so scripts call them as in the others;
// - callables with state (a function object, a capturing lambda) go through
//   registerMethod, luacpp's binding for those;
// - a constructor is `c()`, as in LuaBridge (sol: `c.new()`).

#include "benchmark_common.hpp"

#include <luacpp/Bind.hpp>
#include <luacpp/LuaRef.hpp>
#include <luacpp/Metatable.hpp>

#include <benchmark/benchmark.h>

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>

namespace {

using namespace lbsbench;
using Status = Lua::LuaError::Status;

std::tuple<double, double> luacpp_multi_return(double value) {
	return {value, value * 2.0};
}

double identity(double value) {
	return value;
}

double call_a(ComplexBaseA* obj) {
	return obj->a_func();
}

// basic_return hands out a pointer to an object C++ keeps; a T* result of a
// free function is a copy in luacpp, a reference is std::reference_wrapper.
std::reference_wrapper<Basic> basic_return_ref() {
	return std::ref(*basic_return());
}

void exec(Lua::State& lua, const char* code) {
	if (lua.loadAndExecuteScript(code) != Status::Ok) throw std::runtime_error(code);
}

// A free function as a global: bound on the table `bench`, then aliased.
template <auto Fn>
void bindGlobal(Lua::State& lua, const char* name) {
	exec(lua, "bench = bench or {}");
	lua.binding.staticFunction<Fn>("bench", name);
	exec(lua, (std::string(name) + " = bench." + name).c_str());
}

// Calls the global Lua function @p fn every iteration, as the others do with
// lua_getglobal + lua_pcall / lua["fn"]().
void callEachIteration(benchmark::State& state, Lua::State& lua, const char* fn) {
	for ([[maybe_unused]] auto _ : state) {
		if (lua.executeFunction(fn) != Status::Ok) {
			setSkipped(state, fn);
			break;
		}
	}
}

void registerBasic(Lua::State& lua) {
	Lua::Metatable<Basic>::registerMetatable(lua);
	lua.binding.constructor<Basic>("c");
	lua.binding.method<Basic, &Basic::set>("set");
	lua.binding.method<Basic, &Basic::get>("get");
	lua.binding.property<Basic, &Basic::var>("var");
}

#define LUACPP_LARGE_VARS(X)                                                                                   \
	X(var) X(var0) X(var1) X(var2) X(var3) X(var4) X(var5) X(var6) X(var7) X(var8) X(var9) X(var10) X(var11) \
	X(var12) X(var13) X(var14) X(var15) X(var16) X(var17) X(var18) X(var19) X(var20) X(var21) X(var22)       \
	X(var23) X(var24) X(var25) X(var26) X(var27) X(var28) X(var29) X(var30) X(var31) X(var32) X(var33)       \
	X(var34) X(var35) X(var36) X(var37) X(var38) X(var39) X(var40) X(var41) X(var42) X(var43) X(var44)       \
	X(var45) X(var46) X(var47) X(var48) X(var49)

void registerBasicLarge(Lua::State& lua) {
	Lua::Metatable<BasicLarge>::registerMetatable(lua);
	lua.binding.constructor<BasicLarge>("cl");
#define LUACPP_LARGE_PROPERTY(name) lua.binding.property<BasicLarge, &BasicLarge::name>(#name);
	LUACPP_LARGE_VARS(LUACPP_LARGE_PROPERTY)
#undef LUACPP_LARGE_PROPERTY
}

void registerBasicGetterSetter(Lua::State& lua) {
	Lua::Metatable<Basic>::registerMetatable(lua);
	lua.binding.constructor<Basic>("c");
	lua.binding.property<Basic, &Basic::get, &Basic::set>("val");
}

void registerCounter(Lua::State& lua) {
	Lua::Metatable<Counter>::registerMetatable(lua);
	lua.binding.constructor<Counter>("Counter");
	lua.binding.method<Counter, &Counter::get>("get");
	lua.binding.staticFunction<&Counter::static_add>("Counter", "static_add");
}

void registerSharedObject(Lua::State& lua) {
	Lua::Metatable<SharedObject>::registerMetatable(lua);
	lua.binding.sharedConstructor<SharedObject>("SharedObject");
	lua.binding.method<SharedObject, &SharedObject::get>("get");
	bindGlobal<&shared_object_return>(lua, "get_shared");
	bindGlobal<&shared_object_get_value>(lua, "use_shared");
}

void registerComplex(Lua::State& lua) {
	Lua::Metatable<ComplexBaseA>::registerMetatable(lua);
	Lua::Metatable<ComplexBaseB>::registerMetatable(lua);
	Lua::Metatable<ComplexAB>::registerMetatable(lua);
	lua.binding.base<ComplexAB, ComplexBaseA>();
	lua.binding.base<ComplexAB, ComplexBaseB>();
	lua.binding.method<ComplexBaseA, &ComplexBaseA::a_func>("a_func");
	lua.binding.property<ComplexBaseA, &ComplexBaseA::a>("a");
	lua.binding.method<ComplexBaseB, &ComplexBaseB::b_func>("b_func");
	lua.binding.property<ComplexBaseB, &ComplexBaseB::b>("b");
	lua.binding.constructor<ComplexAB>("ComplexAB");
	lua.binding.method<ComplexAB, &ComplexAB::ab_func>("ab_func");
	lua.binding.property<ComplexAB, &ComplexAB::ab>("ab");
}

void table_global_string_get_measure(benchmark::State& state) {
	Lua::State lua;
	lua.variables.write("value", kMagicValue);

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *lua.variables.read<double>("value");
	}
	benchmark::DoNotOptimize(x);
}

void table_global_string_set_measure(benchmark::State& state) {
	Lua::State lua;

	double v = 0;
	for ([[maybe_unused]] auto _ : state) {
		v += kMagicValue;
		lua.variables.write("value", v);
	}
	benchmark::DoNotOptimize(v);
}

void table_get_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "warble = { value = 24.0 }");
	const Lua::LuaRef t = lua.variables.ref("warble");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *t.field<double>("value");
	}
	benchmark::DoNotOptimize(x);
}

void table_set_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "warble = { value = 24.0 }");
	const Lua::LuaRef t = lua.variables.ref("warble");

	double v = 0;
	for ([[maybe_unused]] auto _ : state) {
		v += kMagicValue;
		t.setField("value", v);
	}
	benchmark::DoNotOptimize(v);
}

void table_chained_get_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "ulahibe = { warble = { value = 24.0 } }");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *lua.variables.ref("ulahibe").field("warble").field<double>("value");
	}
	benchmark::DoNotOptimize(x);
}

void table_chained_set_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "ulahibe = { warble = { value = 24.0 } }");

	double v = 0;
	for ([[maybe_unused]] auto _ : state) {
		v += kMagicValue;
		lua.variables.ref("ulahibe").field("warble").setField("value", v);
	}
	benchmark::DoNotOptimize(v);
}

void c_function_measure(benchmark::State& state) {
	Lua::State lua;
	bindGlobal<&identity>(lua, "f");
	exec(lua, "function invoke_f() return f(24.0) end");
	callEachIteration(state, lua, "invoke_f");
}

void lua_function_in_c_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "function f(i) return i end");
	const Lua::LuaRef f = lua.variables.ref("f");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *lua.executeFunctionReturning<double>(f, kMagicValue);
	}
	benchmark::DoNotOptimize(x);
}

void c_function_through_lua_in_c_measure(benchmark::State& state) {
	Lua::State lua;
	bindGlobal<&identity>(lua, "f");
	const Lua::LuaRef f = lua.variables.ref("f");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *lua.executeFunctionReturning<double>(f, kMagicValue);
	}
	benchmark::DoNotOptimize(x);
}

void member_function_call_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasic(lua);
	exec(lua, "b = c()\nfunction call_member() b:set(b:get() + 1.0) end");
	callEachIteration(state, lua, "call_member");
}

void userdata_variable_access_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasic(lua);
	exec(lua, "b = c()\nfunction access_var() b.var = b.var + 1.0 return b.var end");
	callEachIteration(state, lua, "access_var");
}

void userdata_variable_access_large_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasicLarge(lua);
	exec(lua, "b = cl()\nfunction access_var_large() b.var0 = b.var0 + 1 return b.var0 end");
	callEachIteration(state, lua, "access_var_large");
}

void userdata_variable_access_last_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasicLarge(lua);
	exec(lua, "b = cl()\nfunction access_var_last() b.var49 = b.var49 + 1 return b.var49 end");
	callEachIteration(state, lua, "access_var_last");
}

// A function object with state: registerMethod.
void stateful_function_object_measure(benchmark::State& state) {
	Lua::State lua;
	lua.registerMethod("f", [fn = StatefulFunction{}](Lua::State& s) {
		return s.setReturnValue(fn(s.getArgument<double>(1)));
	});
	const Lua::LuaRef f = lua.variables.ref("f");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += *lua.executeFunctionReturning<double>(f, kMagicValue);
	}
	benchmark::DoNotOptimize(x);
}

void multi_return_lua_measure(benchmark::State& state) {
	Lua::State lua;
	bindGlobal<&luacpp_multi_return>(lua, "f");
	exec(lua, "function invoke_multi() local a,b=f(24.0) return a+b end");
	callEachIteration(state, lua, "invoke_multi");
}

void multi_return_measure(benchmark::State& state) {
	Lua::State lua;
	bindGlobal<&luacpp_multi_return>(lua, "f");
	const Lua::LuaRef f = lua.variables.ref("f");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		const auto values = *lua.executeFunctionReturning<std::tuple<double, double>>(f, kMagicValue);
		x += std::get<0>(values);
		x += std::get<1>(values);
	}
	benchmark::DoNotOptimize(x);
}

void derived_base_measure(benchmark::State& state) {
	Lua::State lua;
	registerComplex(lua);
	ComplexAB ab;
	lua.variables.write("b", std::ref(ab)); // non-owning, as sol's `lua["b"] = &ab`
	exec(lua, "function call_base() return b:a_func() + b:b_func() end");
	callEachIteration(state, lua, "call_base");
}

// sol::optional<double> v = lua["warble"]["value"] reads nil for a missing
// table; a LuaRef field of a non-table throws, so the type is checked.
std::optional<double> optionalValue(Lua::State& lua) {
	const Lua::LuaRef warble = lua.variables.ref("warble");
	if (warble.type() != Lua::Type::Table) return std::nullopt;
	return warble.field<double>("value");
}

void optional_success_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "warble = { value = 24.0 }");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += optionalValue(lua).value_or(1.0);
	}
	benchmark::DoNotOptimize(x);
}

void optional_half_failure_measure(benchmark::State& state) {
	Lua::State lua;
	exec(lua, "warble = { value = 'x' }");

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += optionalValue(lua).value_or(1.0);
	}
	benchmark::DoNotOptimize(x);
}

void optional_failure_measure(benchmark::State& state) {
	Lua::State lua;

	double x = 0;
	for ([[maybe_unused]] auto _ : state) {
		x += optionalValue(lua).value_or(1.0);
	}
	benchmark::DoNotOptimize(x);
}

void return_userdata_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasic(lua);
	bindGlobal<&basic_return_ref>(lua, "f");
	bindGlobal<&basic_get_var>(lua, "h");
	exec(lua, "function invoke_userdata() return h(f()) end");
	callEachIteration(state, lua, "invoke_userdata");
}

void userdata_variable_write_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasic(lua);
	exec(lua, "b = c()\nfunction write_var() b.var = 24.0 end");
	callEachIteration(state, lua, "write_var");
}

void userdata_property_getter_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasicGetterSetter(lua);
	exec(lua, "b = c()\nfunction read_getter() return b.val end");
	callEachIteration(state, lua, "read_getter");
}

void userdata_property_setter_measure(benchmark::State& state) {
	Lua::State lua;
	registerBasicGetterSetter(lua);
	exec(lua, "b = c()\nfunction write_setter() b.val = 24.0 end");
	callEachIteration(state, lua, "write_setter");
}

// A capturing lambda: registerMethod.
void lambda_capture_measure(benchmark::State& state) {
	Lua::State lua;
	const double extra = kMagicValue;
	lua.registerMethod("f", [extra](Lua::State& s) { return s.setReturnValue(s.getArgument<double>(1) + extra); });
	exec(lua, "function invoke_lambda() return f(24.0) end");
	callEachIteration(state, lua, "invoke_lambda");
}

void shared_ptr_return_measure(benchmark::State& state) {
	Lua::State lua;
	registerSharedObject(lua);
	exec(lua, "function invoke_shared() return get_shared():get() end");
	callEachIteration(state, lua, "invoke_shared");
}

void shared_ptr_pass_measure(benchmark::State& state) {
	Lua::State lua;
	registerSharedObject(lua);
	exec(lua, "obj = SharedObject()\nfunction invoke_pass_shared() return use_shared(obj) end");
	callEachIteration(state, lua, "invoke_pass_shared");
}

void static_member_function_call_measure(benchmark::State& state) {
	Lua::State lua;
	registerCounter(lua);
	exec(lua, "function invoke_static() return Counter.static_add(10, 32) end");
	callEachIteration(state, lua, "invoke_static");
}

void derived_method_call_measure(benchmark::State& state) {
	Lua::State lua;
	registerComplex(lua);
	exec(lua, "obj = ComplexAB()\nfunction call_derived() return obj:ab_func() end");
	callEachIteration(state, lua, "call_derived");
}

void implicit_inheritance_measure(benchmark::State& state) {
	Lua::State lua;
	registerComplex(lua);
	bindGlobal<&call_a>(lua, "call_a");
	exec(lua, "obj = ComplexAB()\nfunction test_implicit() return call_a(obj) end");
	callEachIteration(state, lua, "test_implicit");
}

} // namespace

BENCHMARK(table_global_string_get_measure)->Name("table_global_string_get_measure");
BENCHMARK(table_global_string_set_measure)->Name("table_global_string_set_measure");
BENCHMARK(table_get_measure)->Name("table_get_measure");
BENCHMARK(table_set_measure)->Name("table_set_measure");
BENCHMARK(table_chained_get_measure)->Name("table_chained_get_measure");
BENCHMARK(table_chained_set_measure)->Name("table_chained_set_measure");
BENCHMARK(c_function_measure)->Name("c_function_measure");
BENCHMARK(c_function_through_lua_in_c_measure)->Name("c_function_through_lua_in_c_measure");
BENCHMARK(lua_function_in_c_measure)->Name("lua_function_in_c_measure");
BENCHMARK(member_function_call_measure)->Name("member_function_call_measure");
BENCHMARK(userdata_variable_access_measure)->Name("userdata_variable_access_measure");
BENCHMARK(userdata_variable_access_large_measure)->Name("userdata_variable_access_large_measure");
BENCHMARK(userdata_variable_access_last_measure)->Name("userdata_variable_access_last_measure");
BENCHMARK(multi_return_lua_measure)->Name("multi_return_lua_measure");
BENCHMARK(multi_return_measure)->Name("multi_return_measure");
BENCHMARK(stateful_function_object_measure)->Name("stateful_function_object_measure");
BENCHMARK(derived_base_measure)->Name("derived_base_measure");
BENCHMARK(return_userdata_measure)->Name("return_userdata_measure");
BENCHMARK(optional_success_measure)->Name("optional_success_measure");
BENCHMARK(optional_half_failure_measure)->Name("optional_half_failure_measure");
BENCHMARK(optional_failure_measure)->Name("optional_failure_measure");
BENCHMARK(implicit_inheritance_measure)->Name("implicit_inheritance_measure");
BENCHMARK(userdata_variable_write_measure)->Name("userdata_variable_write_measure");
BENCHMARK(userdata_property_getter_measure)->Name("userdata_property_getter_measure");
BENCHMARK(userdata_property_setter_measure)->Name("userdata_property_setter_measure");
BENCHMARK(lambda_capture_measure)->Name("lambda_capture_measure");
BENCHMARK(shared_ptr_return_measure)->Name("shared_ptr_return_measure");
BENCHMARK(shared_ptr_pass_measure)->Name("shared_ptr_pass_measure");
BENCHMARK(static_member_function_call_measure)->Name("static_member_function_call_measure");
BENCHMARK(derived_method_call_measure)->Name("derived_method_call_measure");
