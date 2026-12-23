#include <gtest/gtest.h>

#include <luaembed/Registry.hpp>

#include <lua/lua.hpp>

#include <map>
#include <optional>
#include <stdexcept>
#include <string>


namespace Lua {

class RegistryTest : public ::testing::Test {
public:
	RegistryTest() : m_state(luaL_newstate()), m_registry(m_state) {
		luaL_openlibs(m_state);
	}
	~RegistryTest() override { lua_close(m_state); }
	RegistryTest(const RegistryTest&) = delete;
	RegistryTest& operator=(const RegistryTest&) = delete;
protected:
	lua_State* m_state;
	Registry m_registry;
};

TEST_F(RegistryTest, setElement_getElement) {
	m_registry.setElement("test", 42);
	m_registry.setElement(43.5, true);

	EXPECT_EQ(m_registry.getElement("test"), Type::Number);
	EXPECT_EQ(Stack<int>::get(m_state, -1), 42);

	EXPECT_EQ(m_registry.getElement(43.5), Type::Boolean);
	EXPECT_EQ(Stack<bool>::get(m_state, -1), true);
}

// Integer keys of the registry belong to luaL_ref and Lua itself:
// LUA_RIDX_GLOBALS (2) is the globals table.
TEST_F(RegistryTest, integerKeysAreRefused) {
	const int top = lua_gettop(m_state);
	EXPECT_THROW(m_registry.setElement(LUA_RIDX_GLOBALS, "x"), std::invalid_argument);
	EXPECT_THROW(m_registry.setElement(2.0, "x"), std::invalid_argument); // stored as integer 2
	EXPECT_THROW(m_registry.setElement(Generic(2), "x"), std::invalid_argument);
	EXPECT_THROW(m_registry.write(std::map<int, int>{{7, 1}}), std::invalid_argument);
	EXPECT_THROW(m_registry.writeGeneric({{Generic(7), Generic(1)}}), std::invalid_argument);
	EXPECT_EQ(lua_gettop(m_state), top);
	EXPECT_EQ(lua_rawgeti(m_state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS), LUA_TTABLE);
	lua_pop(m_state, 1);
	EXPECT_EQ(lua_rawgeti(m_state, LUA_REGISTRYINDEX, 7), LUA_TNIL);
	lua_pop(m_state, 1);
}

TEST_F(RegistryTest, nullStringScriptKeyIsInvalid) {
	const char* key = nullptr;
	EXPECT_EQ(m_registry.loadScript(key, "x = 1"), LuaError::Status::InvalidKey);
	EXPECT_EQ(m_registry.loadScript(Generic(key), "x = 1"), LuaError::Status::InvalidKey);
	EXPECT_EQ(lua_gettop(m_state), 0);
}

// A key that pushes nil (an empty optional) would make the unprotected
// rawset raise; it is refused, and the loaded chunk does not stay behind.
TEST_F(RegistryTest, scriptKeyPushingNilIsInvalid) {
	EXPECT_EQ(m_registry.loadScript(std::optional<std::string>{}, "x = 1"), LuaError::Status::InvalidKey);
	EXPECT_EQ(lua_gettop(m_state), 0);
	EXPECT_EQ(m_registry.loadScript(std::optional<std::string>{"k"}, "x = 1"), LuaError::Status::Ok);
	EXPECT_EQ(lua_gettop(m_state), 0);
}

TEST_F(RegistryTest, copyContentWithinOneVmIsANoOp) {
	m_registry.setElement("test", 42);
	Registry sameVm(m_state);
	EXPECT_TRUE(sameVm.copyContent(m_registry));
	EXPECT_EQ(m_registry.getElement("test"), Type::Number);
	EXPECT_EQ(Stack<int>::get(m_state, -1), 42);
	lua_pop(m_state, 1);
}

TEST_F(RegistryTest, loadScript) {
	const char* script = "print(\"Hello, World!\")";
	LuaError::Status res = m_registry.loadScript(1, script);
	ASSERT_EQ(res, LuaError::Status::Ok);

	res = m_registry.getScript(1);
	ASSERT_EQ(res, LuaError::Status::Ok);

	//just test if the function gets executed
	EXPECT_EQ(lua_pcall(m_state, 0, 0, 0), 0);
}

TEST_F(RegistryTest, loadScript_invalidSyntax) {
	const char* script = "print(\"Hello, World!\"";
	LuaError::Status res = m_registry.loadScript(1, script);
	EXPECT_EQ(res, LuaError::Status::SyntaxError);

	res = m_registry.getScript(1);
	EXPECT_EQ(res, LuaError::Status::RuntimeError);
}

// Generic-key overloads must return InvalidKey for unsupported key types
// (Nil, LightUserData, Table, ...). MsgHandlerError would be a dishonest
// classification — it means "error in the error handler", nothing about
// keys.
TEST_F(RegistryTest, loadScriptWithNilKeyReturnsInvalidKey) {
	LuaError::Status res = m_registry.loadScript(Generic(nullptr), "x = 1");
	EXPECT_EQ(res, LuaError::Status::InvalidKey);
}

TEST_F(RegistryTest, getScriptWithLightUserdataKeyReturnsInvalidKey) {
	int dummy = 0;
	LuaError::Status res = m_registry.getScript(Generic(static_cast<void*>(&dummy)));
	EXPECT_EQ(res, LuaError::Status::InvalidKey);
}

TEST_F(RegistryTest, copyContent) {
	m_registry.setElement("test", 42);
	m_registry.setElement("bytes", std::string("a\0b", 3));
	m_registry.setElement("big", (std::int64_t{1} << 53) + 1); // not exact as a double
	m_registry.setElement(43.5, true);
	lua_pushstring(m_state, "test"); // integer keys are Lua's (luaL_ref): not copied
	lua_rawseti(m_state, LUA_REGISTRYINDEX, 42);

	lua_State* otherState = luaL_newstate();
	Registry cpy(otherState);
	cpy.copyContent(m_registry);

	EXPECT_EQ(m_registry.getElement("test"), Type::Number);
	EXPECT_EQ(Stack<int>::get(m_state, -1), 42);
	EXPECT_EQ(cpy.getElement("test"), Type::Number);
	EXPECT_EQ(Stack<int>::get(otherState, -1), 42);

	EXPECT_EQ(cpy.getElement("bytes"), Type::String);
	EXPECT_EQ(Stack<std::string>::get(otherState, -1), std::string("a\0b", 3));
	EXPECT_EQ(cpy.getElement("big"), Type::Number);
	EXPECT_EQ(Stack<std::int64_t>::get(otherState, -1), (std::int64_t{1} << 53) + 1);

	EXPECT_EQ(m_registry.getElement(43.5), Type::Boolean);
	EXPECT_EQ(Stack<bool>::get(m_state, -1), true);
	EXPECT_EQ(cpy.getElement(43.5), Type::Boolean);
	EXPECT_EQ(Stack<bool>::get(otherState, -1), true);

	EXPECT_EQ(cpy.getElement(42), Type::Nil);

	lua_close(otherState);
}

} // namespace Lua
