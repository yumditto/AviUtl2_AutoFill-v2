#include "hash.h"

namespace af2 {

namespace {

constexpr uint64_t kMul1 = 0x9e3779b97f4a7c15ull;
constexpr uint64_t kMul2 = 0xbf58476d1ce4e5b9ull;
constexpr uint64_t kMul3 = 0x94d049bb133111ebull;

inline uint64_t mix64(uint64_t x) {
	x ^= x >> 30;
	x *= kMul2;
	x ^= x >> 27;
	x *= kMul3;
	x ^= x >> 31;
	return x;
}

inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }

inline uint64_t load64(const unsigned char* p) {
	uint64_t v;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

} // namespace

void Hasher::add_bytes(const void* data, size_t size) {
	const auto* p = static_cast<const unsigned char*>(data);
	uint64_t h = state_;
	size_t i = 0;
	for (; i + 8 <= size; i += 8) {
		h = rotl(h ^ mix64(load64(p + i) * kMul1), 27) * kMul1 + 0x52dce729ull;
	}
	if (i < size) {
		uint64_t tail = 0;
		std::memcpy(&tail, p + i, size - i);
		h = rotl(h ^ mix64((tail ^ (static_cast<uint64_t>(size - i) << 56)) * kMul1), 31) * kMul1 + 0x38495ab5ull;
	}
	state_ = h;
	length_ += size;
}

uint64_t Hasher::value() const { return mix64(state_ ^ (length_ * kMul2)); }

uint64_t hash_bytes(const void* data, size_t size, uint64_t seed) {
	Hasher h(seed);
	h.add_bytes(data, size);
	return h.value();
}

} // namespace af2
