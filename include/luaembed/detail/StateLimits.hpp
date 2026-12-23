#ifndef LUAEMBED_DETAIL_STATELIMITS_HPP
#define LUAEMBED_DETAIL_STATELIMITS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Lua {

class State;

/**
 * @brief Construction-time rules for a State (see the State constructors).
 *
 * No field is a sandbox by itself; see docs/untrusted-scripts.md for what
 * else running untrusted code needs.
 */
struct StatePolicy {
	/// Whether precompiled (binary) chunks may be loaded. false restricts
	/// luaembed's loaders (loadAndExecuteScript, loadScript, Registry) and the
	/// base library's load/loadfile/dofile to text; crafted bytecode can
	/// crash the VM. Not covered: package searchers (require).
	bool binaryChunks = true;

	/// Open the base library without dofile and loadfile (file access), and
	/// with load restricted to text chunks.
	bool restrictedBaseLibrary = false;

	/// The base library's setmetatable refuses a metatable with __gc. Lua
	/// runs finalizers with hooks disabled, so no instruction budget or
	/// interrupt stops one that loops: refuse them when scripts must not be
	/// able to hang the thread that collects or closes the State. Metatables
	/// set from C++ (bound classes) are not affected.
	bool refuseFinalizers = false;

	/// Library functions removed whenever their library is opened:
	/// "math.random", "os.execute", or a base-library name without prefix
	/// ("collectgarbage"). Opening a library that lacks a listed function,
	/// or a name whose prefix is not a standard library, throws
	/// std::invalid_argument. preloadLibrary leaves an affected library out,
	/// as require would open it without the exclusions.
	std::vector<std::string> excludedFunctions;
};

/**
 * @brief Execution limits: instruction budget, memory limit, interrupt.
 *
 * Reached as the @c limits member of a State:
 *   state.limits.setInstructionBudget(1'000'000);
 *   state.limits.setMemoryLimit(8 << 20);
 *   state.limits.setInterruptible(true);
 *   state.limits.interrupt();             // from any thread
 *
 * A call stopped by a limit fails with LuaError::Status::Interrupted,
 * BudgetExceeded or MemoryError. The limits apply to protected execution
 * (executeScript, executeFunction, loadAndExecuteScript, ...). Host-side API
 * calls are never refused, but their allocations are counted.
 */
class Limits {
public:
	explicit Limits(State& owner) : m_state(owner) {}

	Limits(const Limits&) = delete;
	Limits& operator=(const Limits&) = delete;
	Limits(Limits&&) = delete;
	Limits& operator=(Limits&&) = delete;

	/**
	 * @brief Maximum number of VM instructions per outermost call (0 = off).
	 *
	 * Counted across nested calls and coroutines created while it is set;
	 * enforced in steps of up to 1000 instructions. Once exceeded, the call
	 * keeps failing even if the script catches the error with pcall. Its
	 * count hook costs roughly 25-35 % on tight loops (see
	 * setInterruptible) and also serves interrupt().
	 */
	void setInstructionBudget(std::uint64_t instructions);
	std::uint64_t instructionBudget() const noexcept;

	/**
	 * @brief Maximum bytes the VM may hold (0 = unlimited).
	 *
	 * An allocation inside protected execution that would exceed it fails
	 * (after an emergency garbage collection) with MemoryError. Host-side
	 * API calls are never refused, so usage can exceed the limit.
	 */
	void setMemoryLimit(std::size_t bytes);
	std::size_t memoryLimit() const noexcept;

	/// Bytes currently allocated by the VM.
	std::size_t memoryUsed() const noexcept;

	/**
	 * @brief Make protected calls stoppable by interrupt() (default false).
	 *
	 * Installs a count hook that checks the interrupt flag every 1000
	 * instructions. Any count hook makes Lua check every instruction,
	 * whatever the interval: expect roughly 25-35 % on tight loops. An
	 * instruction budget costs the same and also serves interrupt(). Call it
	 * from the thread that runs the State.
	 */
	void setInterruptible(bool on);
	bool interruptible() const noexcept;

	/**
	 * @brief Stop the running call with LuaError::Status::Interrupted.
	 *
	 * Thread-safe: it only sets a flag; the State must outlive the call.
	 * The flag is checked by luaembed's hook, so the State has to be
	 * interruptible (setInterruptible) or have an instruction budget; the
	 * call then stops within 1000 instructions. A coroutine is reached only
	 * if it was created while that hook was active. Without a running call
	 * it does nothing: each outermost call starts uninterrupted. A script
	 * cannot catch it with pcall.
	 */
	void interrupt() noexcept;

private:
	State& m_state;
};

} // namespace Lua

#endif // LUAEMBED_DETAIL_STATELIMITS_HPP
