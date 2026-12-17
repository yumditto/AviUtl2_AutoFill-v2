// キャッシュのキー用の64bitハッシュ（暗号用ではない）
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace af2 {

uint64_t hash_bytes(const void* data, size_t size, uint64_t seed = 0);

class Hasher {
public:
	explicit Hasher(uint64_t seed = 0) : state_(seed ^ 0x51a7e0f1c2d3b4a5ull) {}

	void add_bytes(const void* data, size_t size);

	template <typename T>
	void add(const T& value) {
		static_assert(std::is_trivially_copyable<T>::value, "trivially copyable only");
		add_bytes(&value, sizeof(T));
	}

	uint64_t value() const;

private:
	uint64_t state_;
	uint64_t length_ = 0;
};

} // namespace af2
