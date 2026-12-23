#include <gtest/gtest.h>

#include <luaembed/PoolAllocator.hpp>
#include <luaembed/State.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace Lua;
using Status = LuaError::Status;

namespace {

void* alloc(PoolAllocator& pool, void* ptr, std::size_t osize, std::size_t nsize) {
	return PoolAllocator::allocate(&pool, ptr, osize, nsize);
}

void fill(void* block, std::size_t size, unsigned char seed) {
	auto* bytes = static_cast<unsigned char*>(block);
	for (std::size_t i = 0; i < size; ++i) bytes[i] = static_cast<unsigned char>(seed + i);
}

bool holds(const void* block, std::size_t size, unsigned char seed) {
	const auto* bytes = static_cast<const unsigned char*>(block);
	for (std::size_t i = 0; i < size; ++i) {
		if (bytes[i] != static_cast<unsigned char>(seed + i)) return false;
	}
	return true;
}

const char* kWorkload = R"(
	local keep = {}
	for i = 1, 20000 do
		local t = {i, tostring(i), x = i}
		local f = function() return t end
		if i % 10 == 0 then keep[#keep + 1] = f end
	end
	local sum = 0
	for _, f in ipairs(keep) do sum = sum + f()[1] end
	result = sum
)";

} // namespace

TEST(PoolAllocatorTest, SmallBlocksAreAlignedAndDistinct) {
	PoolAllocator pool;
	std::vector<void*> blocks;
	for (std::size_t size = 1; size <= PoolAllocator::kMaxBlock; ++size) {
		void* block = alloc(pool, nullptr, 0, size);
		ASSERT_NE(block, nullptr);
		EXPECT_EQ(reinterpret_cast<std::uintptr_t>(block) % 16, 0u) << size;
		fill(block, size, static_cast<unsigned char>(size));
		blocks.push_back(block);
	}
	for (std::size_t size = 1; size <= PoolAllocator::kMaxBlock; ++size) {
		EXPECT_TRUE(holds(blocks[size - 1], size, static_cast<unsigned char>(size))) << size;
		EXPECT_EQ(alloc(pool, blocks[size - 1], size, 0), nullptr);
	}
}

TEST(PoolAllocatorTest, NullPointerTreatsOldSizeAsATypeTag) {
	PoolAllocator pool;
	void* block = alloc(pool, nullptr, 5 /* LUA_TTABLE */, 40);
	ASSERT_NE(block, nullptr);
	fill(block, 40, 1);
	EXPECT_TRUE(holds(block, 40, 1));
	alloc(pool, block, 40, 0);
}

TEST(PoolAllocatorTest, FreedBlocksAreReused) {
	PoolAllocator pool;
	void* first = alloc(pool, nullptr, 0, 48);
	alloc(pool, first, 48, 0);
	EXPECT_EQ(alloc(pool, nullptr, 0, 40), first); // same 48-byte class
}

TEST(PoolAllocatorTest, ResizeKeepsTheContents) {
	PoolAllocator pool;
	// Within a class, across classes, into and out of the large path, and
	// large to large.
	const std::size_t sizes[] = {10, 16, 17, 100, 256, 257, 4000, 9000, 300, 200, 8, 1};
	std::size_t size = 4;
	void* block = alloc(pool, nullptr, 0, size);
	ASSERT_NE(block, nullptr);
	fill(block, size, 7);
	for (const std::size_t next : sizes) {
		block = alloc(pool, block, size, next);
		ASSERT_NE(block, nullptr) << next;
		EXPECT_TRUE(holds(block, std::min(size, next), 7)) << size << " -> " << next;
		fill(block, next, 7);
		size = next;
	}
	alloc(pool, block, size, 0);
}

TEST(PoolAllocatorTest, SameClassResizeKeepsTheBlock) {
	PoolAllocator pool;
	void* block = alloc(pool, nullptr, 0, 33);
	EXPECT_EQ(alloc(pool, block, 33, 48), block);
	EXPECT_EQ(alloc(pool, block, 48, 40), block);
	alloc(pool, block, 40, 0);
}

TEST(PoolAllocatorTest, PreallocationReservesUpFront) {
	PoolAllocator pool(1 << 20);
	const std::size_t reserved = pool.reservedBytes();
	EXPECT_GE(reserved, std::size_t{1} << 20);
	EXPECT_EQ(reserved % PoolAllocator::kRegionSize, 0u);
	std::vector<void*> blocks;
	for (int i = 0; i < 1000; ++i) blocks.push_back(alloc(pool, nullptr, 0, 64));
	EXPECT_EQ(pool.reservedBytes(), reserved); // served from the reservation
	for (void* block : blocks) alloc(pool, block, 64, 0);
}

TEST(PoolAllocatorTest, RegionsGrowOnDemand) {
	PoolAllocator pool;
	EXPECT_EQ(pool.reservedBytes(), 0u);
	std::vector<void*> blocks;
	for (int i = 0; i < 5000; ++i) {
		void* block = alloc(pool, nullptr, 0, 200);
		ASSERT_NE(block, nullptr);
		fill(block, 200, static_cast<unsigned char>(i));
		blocks.push_back(block);
	}
	EXPECT_GE(pool.reservedBytes(), 5000u * 208);
	for (std::size_t i = 0; i < blocks.size(); ++i) {
		EXPECT_TRUE(holds(blocks[i], 200, static_cast<unsigned char>(i)));
		alloc(pool, blocks[i], 200, 0);
	}
}

TEST(PoolAllocatorTest, RunsAState) {
	PoolAllocator pool;
	{
		State lua(State::LibBase | State::LibString | State::LibTable, &PoolAllocator::allocate, &pool);
		ASSERT_EQ(lua.loadAndExecuteScript(kWorkload), Status::Ok);
		ASSERT_EQ(lua.loadAndExecuteScript("assert(result == 20010000)"), Status::Ok);
		// Freed blocks are reused: running the workload again after a full
		// collection needs (almost) no new regions.
		ASSERT_EQ(lua.loadAndExecuteScript("collectgarbage()"), Status::Ok);
		const std::size_t reserved = pool.reservedBytes();
		for (int i = 0; i < 3; ++i) {
			ASSERT_EQ(lua.loadAndExecuteScript(kWorkload), Status::Ok);
			ASSERT_EQ(lua.loadAndExecuteScript("collectgarbage()"), Status::Ok);
		}
		EXPECT_LE(pool.reservedBytes(), reserved + 4 * PoolAllocator::kRegionSize);
	}
}

TEST(PoolAllocatorTest, MemoryLimitWorksOnTop) {
	PoolAllocator pool;
	State lua(State::LibBase | State::LibString, &PoolAllocator::allocate, &pool);
	lua.limits.setMemoryLimit(lua.limits.memoryUsed() + 256 * 1024);
	EXPECT_EQ(lua.loadAndExecuteScript(R"(
		t = {}
		for i = 1, 1e7 do t[i] = string.rep("x", 100) .. i end
	)"), Status::MemoryError);
	EXPECT_EQ(lua.loadAndExecuteScript("t = nil collectgarbage() x = 1"), Status::Ok);
	EXPECT_LE(lua.limits.memoryUsed(), lua.limits.memoryLimit());
}
