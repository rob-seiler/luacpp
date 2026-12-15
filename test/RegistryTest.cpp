#include <gtest/gtest.h>

#include <luacpp/Registry.hpp>

#include <lua/lua.hpp>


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
	m_registry.setElement(42, "test");
	m_registry.setElement(43.0, true);

	EXPECT_EQ(m_registry.getElement("test"), Type::Number);
	EXPECT_EQ(Stack<int>::get(m_state, -1), 42);
	
	EXPECT_EQ(m_registry.getElement(42), Type::String);
	EXPECT_EQ(Stack<std::string>::get(m_state, -1), "test");

	EXPECT_EQ(m_registry.getElement(43.0), Type::Boolean);
	EXPECT_EQ(Stack<bool>::get(m_state, -1), true);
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
	m_registry.setElement(42, "test"); // integer keys are Lua's (luaL_ref): not copied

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