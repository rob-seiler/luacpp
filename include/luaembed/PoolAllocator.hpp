#ifndef LUAEMBED_POOL_ALLOCATOR_HPP
#define LUAEMBED_POOL_ALLOCATOR_HPP

#include <cstddef>

namespace Lua {

/**
 * @brief A lua_Alloc that serves small blocks from size-class pools.
 *
 * Lua allocates and frees many small blocks (tables, closures, short
 * strings). This allocator keeps one free list per 16-byte size class up to
 * kMaxBlock bytes and carves new blocks from large regions; bigger blocks go
 * to malloc. Lua passes the old size on every free and realloc, so blocks
 * carry no header. On allocation-heavy scripts this is 2-3x faster than the
 * C runtime's allocator on Windows (see bench/alloc).
 *
 * @code
 * Lua::PoolAllocator pool(1 << 20); // optional: reserve 1 MiB up front
 * Lua::State lua(Lua::State::LibBase, &Lua::PoolAllocator::allocate, &pool);
 * @endcode
 *
 * - The pool must outlive the VM (the last State for it).
 * - One pool per VM, used from one thread at a time, like the VM itself.
 * - Memory of the regions goes back to the system only when the pool is
 *   destroyed; freed blocks are reused for later allocations.
 * - The memory limit (State::limits) works on top of it.
 */
class PoolAllocator {
public:
	/// Blocks up to this size come from the pools, larger ones from malloc.
	static constexpr std::size_t kMaxBlock = 256;
	/// Regions are reserved in multiples of this size.
	static constexpr std::size_t kRegionSize = std::size_t{64} * 1024;

	/**
	 * @brief Create a pool, reserving at least @p preallocate bytes up front
	 *        (rounded up to kRegionSize; 0 reserves nothing).
	 * @throws std::bad_alloc if the reservation fails.
	 */
	explicit PoolAllocator(std::size_t preallocate = 0);
	~PoolAllocator();

	PoolAllocator(const PoolAllocator&) = delete;
	PoolAllocator& operator=(const PoolAllocator&) = delete;
	PoolAllocator(PoolAllocator&&) = delete;
	PoolAllocator& operator=(PoolAllocator&&) = delete;

	/// The lua_Alloc function; @p ud is the PoolAllocator.
	static void* allocate(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept;

	/// Bytes held in regions (not counting blocks larger than kMaxBlock).
	std::size_t reservedBytes() const noexcept { return m_reserved; }

private:
	static constexpr std::size_t kGranule = 16;
	static constexpr std::size_t kClasses = kMaxBlock / kGranule;

	struct Region;

	void* takeSmall(std::size_t sizeClass) noexcept;
	void release(void* block, std::size_t size) noexcept;
	void pushFree(void* block, std::size_t sizeClass) noexcept;
	bool addRegion(std::size_t bytes) noexcept;
	void retireTail() noexcept;

	void* m_free[kClasses] = {};
	Region* m_regions = nullptr;
	char* m_cursor = nullptr;
	std::size_t m_left = 0;
	std::size_t m_reserved = 0;
};

} // namespace Lua

#endif // LUAEMBED_POOL_ALLOCATOR_HPP
