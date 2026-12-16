#include <PoolAllocator.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

#ifdef _WIN32
#include <malloc.h> // _aligned_malloc
#endif

namespace Lua {

// Sits at the start of every region. Regions are aligned to kRegionSize, so a
// later trim() can find a block's region from its address alone.
struct PoolAllocator::Region {
	Region* next;
};

namespace {

constexpr std::size_t roundUp(std::size_t value, std::size_t step) {
	return (value + step - 1) / step * step;
}

void* alignedAlloc(std::size_t alignment, std::size_t size) noexcept {
#ifdef _WIN32
	return _aligned_malloc(size, alignment);
#else
	void* block = nullptr;
	return posix_memalign(&block, alignment, size) == 0 ? block : nullptr; // <cstdlib>
#endif
}

void alignedFree(void* block) noexcept {
#ifdef _WIN32
	_aligned_free(block);
#else
	std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
#endif
}

} // namespace

PoolAllocator::PoolAllocator(std::size_t preallocate) {
	if (preallocate > 0 && !addRegion(preallocate)) throw std::bad_alloc{};
}

PoolAllocator::~PoolAllocator() {
	while (m_regions != nullptr) {
		Region* next = m_regions->next;
		alignedFree(m_regions);
		m_regions = next;
	}
}

void* PoolAllocator::allocate(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept {
	auto* self = static_cast<PoolAllocator*>(ud);
	const std::size_t old = ptr != nullptr ? osize : 0; // ptr == nullptr: osize is a type tag
	if (nsize == 0) {
		if (ptr != nullptr) self->release(ptr, old);
		return nullptr;
	}
	const auto sizeClass = [](std::size_t size) { return (size - 1) / kGranule; };
	if (ptr != nullptr) {
		if (old > kMaxBlock && nsize > kMaxBlock) return std::realloc(ptr, nsize); // NOLINT(cppcoreguidelines-no-malloc): the allocator itself
		if (old <= kMaxBlock && nsize <= kMaxBlock && sizeClass(old) == sizeClass(nsize)) return ptr;
	}
	// A block's home follows from the size Lua reports, so a block that
	// crosses kMaxBlock or changes class moves. Failing here is fine even
	// when shrinking: Lua handles a NULL from any resize.
	void* block = nsize <= kMaxBlock ? self->takeSmall(sizeClass(nsize))
	                                     : std::malloc(nsize); // NOLINT(cppcoreguidelines-no-malloc)
	if (block == nullptr) return nullptr;
	if (ptr != nullptr) {
		std::memcpy(block, ptr, std::min(old, nsize));
		self->release(ptr, old);
	}
	return block;
}

void* PoolAllocator::takeSmall(std::size_t sizeClass) noexcept {
	if (void* block = m_free[sizeClass]) {
		m_free[sizeClass] = *static_cast<void**>(block);
		return block;
	}
	const std::size_t size = (sizeClass + 1) * kGranule;
	if (m_left < size && !addRegion(kRegionSize)) return nullptr;
	void* block = m_cursor;
	m_cursor += size;
	m_left -= size;
	return block;
}

void PoolAllocator::release(void* block, std::size_t size) noexcept {
	if (size > kMaxBlock) {
		std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
		return;
	}
	pushFree(block, (size - 1) / kGranule);
}

void PoolAllocator::pushFree(void* block, std::size_t sizeClass) noexcept {
	*static_cast<void**>(block) = m_free[sizeClass];
	m_free[sizeClass] = block;
}

bool PoolAllocator::addRegion(std::size_t bytes) noexcept {
	const std::size_t header = roundUp(sizeof(Region), kGranule);
	if (bytes > std::numeric_limits<std::size_t>::max() - 2 * kRegionSize) return false;
	const std::size_t total = roundUp(bytes + header, kRegionSize);
	constexpr std::size_t alignment = kRegionSize;
	auto* base = static_cast<char*>(alignedAlloc(alignment, total));
	if (base == nullptr) return false;
	retireTail();
	m_regions = new (base) Region{m_regions};
	m_cursor = base + header;
	m_left = total - header;
	m_reserved += total;
	return true;
}

// The rest of the current region would be lost when a new one starts: hand
// it to the free lists in the largest blocks that fit.
void PoolAllocator::retireTail() noexcept {
	while (m_left >= kGranule) {
		const std::size_t size = std::min(m_left, kMaxBlock) / kGranule * kGranule;
		pushFree(m_cursor, size / kGranule - 1);
		m_cursor += size;
		m_left -= size;
	}
}

} // namespace Lua
