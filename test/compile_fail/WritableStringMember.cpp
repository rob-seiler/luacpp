// Compile-fail check (CMakeLists.txt, luacpp_compile_fail_*): a writable
// data-member property whose type would keep a pointer into a Lua string must
// not compile. LUACPP_MEMBER_TYPE picks the member type; std::string is the
// control that has to compile.

#include <luacpp/Bind.hpp>

#include <string>
#include <string_view>

namespace {

struct Holder {
	LUACPP_MEMBER_TYPE value{};
};

} // namespace

void bindWritableMember(Lua::State& lua) {
	Lua::Metatable<Holder>::registerMetatable(lua);
	lua.binding.property<Holder, &Holder::value>("value");
}
