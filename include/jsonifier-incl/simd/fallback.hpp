/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/simd/fallback.hpp
 */
#pragma once

#include <jsonifier-incl/simd/simd_x.hpp>
#include <jsonifier-incl/simd/simd_config.hpp>
#include <jsonifier-incl/simd/bit_ops.hpp>
#include <jsonifier-incl/simd/compress_tables.hpp>

namespace jsonifier::internal::simd {

#if !JSONIFIER_AVX && !JSONIFIER_AVX2 && !JSONIFIER_AVX512 && !JSONIFIER_NEON && !JSONIFIER_SVE2

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE uint16_t opCmpEq(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		uint16_t result{};
		result |= static_cast<uint16_t>(value.values.xUint8[0] == other.values.xUint8[0]) << 0;
		result |= static_cast<uint16_t>(value.values.xUint8[1] == other.values.xUint8[1]) << 1;
		result |= static_cast<uint16_t>(value.values.xUint8[2] == other.values.xUint8[2]) << 2;
		result |= static_cast<uint16_t>(value.values.xUint8[3] == other.values.xUint8[3]) << 3;
		result |= static_cast<uint16_t>(value.values.xUint8[4] == other.values.xUint8[4]) << 4;
		result |= static_cast<uint16_t>(value.values.xUint8[5] == other.values.xUint8[5]) << 5;
		result |= static_cast<uint16_t>(value.values.xUint8[6] == other.values.xUint8[6]) << 6;
		result |= static_cast<uint16_t>(value.values.xUint8[7] == other.values.xUint8[7]) << 7;
		result |= static_cast<uint16_t>(value.values.xUint8[8] == other.values.xUint8[8]) << 8;
		result |= static_cast<uint16_t>(value.values.xUint8[9] == other.values.xUint8[9]) << 9;
		result |= static_cast<uint16_t>(value.values.xUint8[10] == other.values.xUint8[10]) << 10;
		result |= static_cast<uint16_t>(value.values.xUint8[11] == other.values.xUint8[11]) << 11;
		result |= static_cast<uint16_t>(value.values.xUint8[12] == other.values.xUint8[12]) << 12;
		result |= static_cast<uint16_t>(value.values.xUint8[13] == other.values.xUint8[13]) << 13;
		result |= static_cast<uint16_t>(value.values.xUint8[14] == other.values.xUint8[14]) << 14;
		result |= static_cast<uint16_t>(value.values.xUint8[15] == other.values.xUint8[15]) << 15;
		return result;
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE void storeU(const simd_int_t01 value, void* storageLocation) noexcept {
		pow2_memcpy::template impl<16>(storageLocation, &value.values);
	}

	template<simd_int_128_types simd_int_t01>
	[[maybe_unused]] JSONIFIER_INLINE uint64_t opCompressStore(const simd_int_t01 value, const uint64_t keep, void* __restrict storageLocation) noexcept {
		write_buffer_ptr out{ static_cast<write_buffer_ptr>(storageLocation) };
		uint64_t count{};
		for (uint64_t x{ 0 }; x < 16; ++x) {
			out[count] = value.values.xUint8[x];
			count += (keep >> x) & 1;
		}
		return count;
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE void store(const simd_int_t01 value, void* storageLocation) noexcept {
		pow2_memcpy::template impl<16>(storageLocation, &value.values);
	}

	template<uint16_t alignment, simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opSrLi(const simd_int_t01 value) noexcept {
		simd_int_t01 result;
		result.values.xUint16[0] = static_cast<uint16_t>(value.values.xUint16[0] >> alignment);
		result.values.xUint16[1] = static_cast<uint16_t>(value.values.xUint16[1] >> alignment);
		result.values.xUint16[2] = static_cast<uint16_t>(value.values.xUint16[2] >> alignment);
		result.values.xUint16[3] = static_cast<uint16_t>(value.values.xUint16[3] >> alignment);
		result.values.xUint16[4] = static_cast<uint16_t>(value.values.xUint16[4] >> alignment);
		result.values.xUint16[5] = static_cast<uint16_t>(value.values.xUint16[5] >> alignment);
		result.values.xUint16[6] = static_cast<uint16_t>(value.values.xUint16[6] >> alignment);
		result.values.xUint16[7] = static_cast<uint16_t>(value.values.xUint16[7] >> alignment);
		return result;
	}

	template<uint64_t shift, simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opSrLii32(const simd_int_t01 value) noexcept {
		simd_int_t01 result;
		if constexpr (shift >= 32) {
			result.values.xUint32[0] = 0;
			result.values.xUint32[1] = 0;
			result.values.xUint32[2] = 0;
			result.values.xUint32[3] = 0;
		} else {
			result.values.xUint32[0] = value.values.xUint32[0] >> shift;
			result.values.xUint32[1] = value.values.xUint32[1] >> shift;
			result.values.xUint32[2] = value.values.xUint32[2] >> shift;
			result.values.xUint32[3] = value.values.xUint32[3] >> shift;
		}
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opMulLoi32(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint32[0] = value.values.xUint32[0] * other.values.xUint32[0];
		result.values.xUint32[1] = value.values.xUint32[1] * other.values.xUint32[1];
		result.values.xUint32[2] = value.values.xUint32[2] * other.values.xUint32[2];
		result.values.xUint32[3] = value.values.xUint32[3] * other.values.xUint32[3];
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opMulLoi16(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint16[0] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[0]) * static_cast<uint32_t>(other.values.xUint16[0]));
		result.values.xUint16[1] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[1]) * static_cast<uint32_t>(other.values.xUint16[1]));
		result.values.xUint16[2] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[2]) * static_cast<uint32_t>(other.values.xUint16[2]));
		result.values.xUint16[3] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[3]) * static_cast<uint32_t>(other.values.xUint16[3]));
		result.values.xUint16[4] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[4]) * static_cast<uint32_t>(other.values.xUint16[4]));
		result.values.xUint16[5] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[5]) * static_cast<uint32_t>(other.values.xUint16[5]));
		result.values.xUint16[6] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[6]) * static_cast<uint32_t>(other.values.xUint16[6]));
		result.values.xUint16[7] = static_cast<uint16_t>(static_cast<uint32_t>(value.values.xUint16[7]) * static_cast<uint32_t>(other.values.xUint16[7]));
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opMulHiu16(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint16[0] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[0]) * static_cast<uint32_t>(other.values.xUint16[0])) >> 16);
		result.values.xUint16[1] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[1]) * static_cast<uint32_t>(other.values.xUint16[1])) >> 16);
		result.values.xUint16[2] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[2]) * static_cast<uint32_t>(other.values.xUint16[2])) >> 16);
		result.values.xUint16[3] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[3]) * static_cast<uint32_t>(other.values.xUint16[3])) >> 16);
		result.values.xUint16[4] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[4]) * static_cast<uint32_t>(other.values.xUint16[4])) >> 16);
		result.values.xUint16[5] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[5]) * static_cast<uint32_t>(other.values.xUint16[5])) >> 16);
		result.values.xUint16[6] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[6]) * static_cast<uint32_t>(other.values.xUint16[6])) >> 16);
		result.values.xUint16[7] = static_cast<uint16_t>((static_cast<uint32_t>(value.values.xUint16[7]) * static_cast<uint32_t>(other.values.xUint16[7])) >> 16);
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opAddi64(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint64[0] = value.values.xUint64[0] + other.values.xUint64[0];
		result.values.xUint64[1] = value.values.xUint64[1] + other.values.xUint64[1];
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opAddi16(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint16[0] = static_cast<uint16_t>(value.values.xUint16[0] + other.values.xUint16[0]);
		result.values.xUint16[1] = static_cast<uint16_t>(value.values.xUint16[1] + other.values.xUint16[1]);
		result.values.xUint16[2] = static_cast<uint16_t>(value.values.xUint16[2] + other.values.xUint16[2]);
		result.values.xUint16[3] = static_cast<uint16_t>(value.values.xUint16[3] + other.values.xUint16[3]);
		result.values.xUint16[4] = static_cast<uint16_t>(value.values.xUint16[4] + other.values.xUint16[4]);
		result.values.xUint16[5] = static_cast<uint16_t>(value.values.xUint16[5] + other.values.xUint16[5]);
		result.values.xUint16[6] = static_cast<uint16_t>(value.values.xUint16[6] + other.values.xUint16[6]);
		result.values.xUint16[7] = static_cast<uint16_t>(value.values.xUint16[7] + other.values.xUint16[7]);
		return result;
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE simd_int_t01 gatherValuesU(const void* str) noexcept {
		simd_int_t01 result;
		pow2_memcpy::template impl<16>(&result.values, str);
		return result;
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE simd_int_t01 gatherValues(const void* str) noexcept {
		simd_int_t01 result;
		pow2_memcpy::template impl<16>(&result.values, str);
		return result;
	}

	template<uint16_t alignment, simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opAlignR(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		{
			static constexpr int64_t src{ static_cast<int64_t>(0) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[0] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[0] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[0] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(1) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[1] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[1] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[1] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(2) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[2] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[2] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[2] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(3) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[3] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[3] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[3] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(4) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[4] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[4] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[4] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(5) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[5] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[5] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[5] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(6) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[6] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[6] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[6] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(7) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[7] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[7] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[7] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(8) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[8] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[8] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[8] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(9) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[9] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[9] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[9] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(10) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[10] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[10] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[10] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(11) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[11] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[11] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[11] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(12) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[12] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[12] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[12] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(13) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[13] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[13] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[13] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(14) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[14] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[14] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[14] = 0;
			}
		}
		{
			static constexpr int64_t src{ static_cast<int64_t>(15) + static_cast<int64_t>(alignment) };
			if constexpr (src >= 0 && src < static_cast<int64_t>(simd_int_t01::eightPer)) {
				result.values.xUint8[15] = other.values.xUint8[static_cast<uint64_t>(src)];
			} else if constexpr (src >= static_cast<int64_t>(simd_int_t01::eightPer) && src < static_cast<int64_t>(simd_int_t01::eightPer) * 2) {
				result.values.xUint8[15] = value.values.xUint8[static_cast<uint64_t>(src - static_cast<int64_t>(simd_int_t01::eightPer))];
			} else {
				result.values.xUint8[15] = 0;
			}
		}
		return result;
	}

	template<typename value_type> [[maybe_unused]] JSONIFIER_INLINE uint64_t postCmpTzcntUnsafe(const value_type value) noexcept {
		return countrZeroUnsafe(value);
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE uint16_t opBitMask(const simd_int_t01 value) noexcept {
		uint64_t rawLo{ value.values.xUint64[0] };
		uint64_t rawHi{ value.values.xUint64[1] };
		if constexpr (std::endian::native == std::endian::big) {
			rawLo = std::byteswap(rawLo);
			rawHi = std::byteswap(rawHi);
		}
		uint64_t highBits0{ rawLo & 0x8080808080808080ull };
		uint64_t highBits1{ rawHi & 0x8080808080808080ull };
		uint16_t mask0{ static_cast<uint16_t>((highBits0 * 0x0002040810204081ull) >> 56) };
		uint16_t mask1{ static_cast<uint16_t>((highBits1 * 0x0002040810204081ull) >> 56) };
		return static_cast<uint16_t>(mask0 | (mask1 << 8));
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE uint16_t opBitMaskRaw(const simd_int_t01 value) noexcept {
		return opBitMask(value);
	}

	template<typename value_type> [[maybe_unused]] JSONIFIER_INLINE uint64_t postCmpTzcnt(const value_type value) noexcept {
		return countrZero(value);
	}

	template<simd_int_128_types simd_int_t01> [[maybe_unused]] JSONIFIER_INLINE bool opTest(const simd_int_t01 value) noexcept {
		if (value.values.xUint64[0] != 0) {
			return false;
		}
		if (value.values.xUint64[1] != 0) {
			return false;
		}
		return true;
	}

	template<uint16_t shift, simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opPrev(const simd_int_t01 current, const simd_int_t02 previous) noexcept {
		return opAlignR<shift>(current, previous);
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opCmpEqRaw(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint8[0]	 = (value.values.xUint8[0] == other.values.xUint8[0]) ? 0xFFu : 0x00u;
		result.values.xUint8[1]	 = (value.values.xUint8[1] == other.values.xUint8[1]) ? 0xFFu : 0x00u;
		result.values.xUint8[2]	 = (value.values.xUint8[2] == other.values.xUint8[2]) ? 0xFFu : 0x00u;
		result.values.xUint8[3]	 = (value.values.xUint8[3] == other.values.xUint8[3]) ? 0xFFu : 0x00u;
		result.values.xUint8[4]	 = (value.values.xUint8[4] == other.values.xUint8[4]) ? 0xFFu : 0x00u;
		result.values.xUint8[5]	 = (value.values.xUint8[5] == other.values.xUint8[5]) ? 0xFFu : 0x00u;
		result.values.xUint8[6]	 = (value.values.xUint8[6] == other.values.xUint8[6]) ? 0xFFu : 0x00u;
		result.values.xUint8[7]	 = (value.values.xUint8[7] == other.values.xUint8[7]) ? 0xFFu : 0x00u;
		result.values.xUint8[8]	 = (value.values.xUint8[8] == other.values.xUint8[8]) ? 0xFFu : 0x00u;
		result.values.xUint8[9]	 = (value.values.xUint8[9] == other.values.xUint8[9]) ? 0xFFu : 0x00u;
		result.values.xUint8[10] = (value.values.xUint8[10] == other.values.xUint8[10]) ? 0xFFu : 0x00u;
		result.values.xUint8[11] = (value.values.xUint8[11] == other.values.xUint8[11]) ? 0xFFu : 0x00u;
		result.values.xUint8[12] = (value.values.xUint8[12] == other.values.xUint8[12]) ? 0xFFu : 0x00u;
		result.values.xUint8[13] = (value.values.xUint8[13] == other.values.xUint8[13]) ? 0xFFu : 0x00u;
		result.values.xUint8[14] = (value.values.xUint8[14] == other.values.xUint8[14]) ? 0xFFu : 0x00u;
		result.values.xUint8[15] = (value.values.xUint8[15] == other.values.xUint8[15]) ? 0xFFu : 0x00u;
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opCmpLtRaw(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint8[0]	 = (value.values.xUint8[0] < other.values.xUint8[0]) ? 0xFFu : 0x00u;
		result.values.xUint8[1]	 = (value.values.xUint8[1] < other.values.xUint8[1]) ? 0xFFu : 0x00u;
		result.values.xUint8[2]	 = (value.values.xUint8[2] < other.values.xUint8[2]) ? 0xFFu : 0x00u;
		result.values.xUint8[3]	 = (value.values.xUint8[3] < other.values.xUint8[3]) ? 0xFFu : 0x00u;
		result.values.xUint8[4]	 = (value.values.xUint8[4] < other.values.xUint8[4]) ? 0xFFu : 0x00u;
		result.values.xUint8[5]	 = (value.values.xUint8[5] < other.values.xUint8[5]) ? 0xFFu : 0x00u;
		result.values.xUint8[6]	 = (value.values.xUint8[6] < other.values.xUint8[6]) ? 0xFFu : 0x00u;
		result.values.xUint8[7]	 = (value.values.xUint8[7] < other.values.xUint8[7]) ? 0xFFu : 0x00u;
		result.values.xUint8[8]	 = (value.values.xUint8[8] < other.values.xUint8[8]) ? 0xFFu : 0x00u;
		result.values.xUint8[9]	 = (value.values.xUint8[9] < other.values.xUint8[9]) ? 0xFFu : 0x00u;
		result.values.xUint8[10] = (value.values.xUint8[10] < other.values.xUint8[10]) ? 0xFFu : 0x00u;
		result.values.xUint8[11] = (value.values.xUint8[11] < other.values.xUint8[11]) ? 0xFFu : 0x00u;
		result.values.xUint8[12] = (value.values.xUint8[12] < other.values.xUint8[12]) ? 0xFFu : 0x00u;
		result.values.xUint8[13] = (value.values.xUint8[13] < other.values.xUint8[13]) ? 0xFFu : 0x00u;
		result.values.xUint8[14] = (value.values.xUint8[14] < other.values.xUint8[14]) ? 0xFFu : 0x00u;
		result.values.xUint8[15] = (value.values.xUint8[15] < other.values.xUint8[15]) ? 0xFFu : 0x00u;
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opShuffle(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		uint8_t idx{ other.values.xUint8[0] };
		result.values.xUint8[0]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[1];
		result.values.xUint8[1]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[2];
		result.values.xUint8[2]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[3];
		result.values.xUint8[3]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[4];
		result.values.xUint8[4]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[5];
		result.values.xUint8[5]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[6];
		result.values.xUint8[6]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[7];
		result.values.xUint8[7]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[8];
		result.values.xUint8[8]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[9];
		result.values.xUint8[9]	 = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[10];
		result.values.xUint8[10] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[11];
		result.values.xUint8[11] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[12];
		result.values.xUint8[12] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[13];
		result.values.xUint8[13] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[14];
		result.values.xUint8[14] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		idx						 = other.values.xUint8[15];
		result.values.xUint8[15] = (idx & 0x80u) ? 0x00u : value.values.xUint8[idx & 0x0Fu];
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opSubs(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		uint16_t a{ value.values.xUint8[0] };
		uint16_t b{ other.values.xUint8[0] };
		result.values.xUint8[0]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[1];
		b						 = other.values.xUint8[1];
		result.values.xUint8[1]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[2];
		b						 = other.values.xUint8[2];
		result.values.xUint8[2]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[3];
		b						 = other.values.xUint8[3];
		result.values.xUint8[3]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[4];
		b						 = other.values.xUint8[4];
		result.values.xUint8[4]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[5];
		b						 = other.values.xUint8[5];
		result.values.xUint8[5]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[6];
		b						 = other.values.xUint8[6];
		result.values.xUint8[6]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[7];
		b						 = other.values.xUint8[7];
		result.values.xUint8[7]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[8];
		b						 = other.values.xUint8[8];
		result.values.xUint8[8]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[9];
		b						 = other.values.xUint8[9];
		result.values.xUint8[9]	 = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[10];
		b						 = other.values.xUint8[10];
		result.values.xUint8[10] = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[11];
		b						 = other.values.xUint8[11];
		result.values.xUint8[11] = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[12];
		b						 = other.values.xUint8[12];
		result.values.xUint8[12] = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[13];
		b						 = other.values.xUint8[13];
		result.values.xUint8[13] = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[14];
		b						 = other.values.xUint8[14];
		result.values.xUint8[14] = static_cast<uint8_t>(a > b ? a - b : 0);
		a						 = value.values.xUint8[15];
		b						 = other.values.xUint8[15];
		result.values.xUint8[15] = static_cast<uint8_t>(a > b ? a - b : 0);
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opXor(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint64[0] = value.values.xUint64[0] ^ other.values.xUint64[0];
		result.values.xUint64[1] = value.values.xUint64[1] ^ other.values.xUint64[1];
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opAnd(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint64[0] = value.values.xUint64[0] & other.values.xUint64[0];
		result.values.xUint64[1] = value.values.xUint64[1] & other.values.xUint64[1];
		return result;
	}

	template<simd_int_128_types simd_int_t01, simd_int_128_types simd_int_t02>
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 opOr(const simd_int_t01 value, const simd_int_t02 other) noexcept {
		simd_int_t01 result;
		result.values.xUint64[0] = value.values.xUint64[0] | other.values.xUint64[0];
		result.values.xUint64[1] = value.values.xUint64[1] | other.values.xUint64[1];
		return result;
	}

	template<simd_int_128_types simd_int_t01, uint64_t totalChunks> JSONIFIER_INLINE simd_int_t01 orAll(simd_array<totalChunks> chunks) noexcept {
		return opOr(chunks.template get<0>(), opOr(chunks.template get<1>(), opOr(chunks.template get<2>(), chunks.template get<3>())));
	}

	template<simd_int_128_types simd_int_t01, typename char_t>
		requires(sizeof(char_t) == 8)
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 setValues(const char_t str) noexcept {
		simd_int_t01 result;
		result.values.xUint64[0] = static_cast<uint64_t>(str);
		result.values.xUint64[1] = static_cast<uint64_t>(str);
		return result;
	}

	template<simd_int_128_types simd_int_t01, typename char_t>
		requires(sizeof(char_t) == 1)
	[[maybe_unused]] JSONIFIER_INLINE simd_int_t01 setValues(const char_t str) noexcept {
		simd_int_t01 result;
		result.values.xUint8[0]	 = static_cast<uint8_t>(str);
		result.values.xUint8[1]	 = static_cast<uint8_t>(str);
		result.values.xUint8[2]	 = static_cast<uint8_t>(str);
		result.values.xUint8[3]	 = static_cast<uint8_t>(str);
		result.values.xUint8[4]	 = static_cast<uint8_t>(str);
		result.values.xUint8[5]	 = static_cast<uint8_t>(str);
		result.values.xUint8[6]	 = static_cast<uint8_t>(str);
		result.values.xUint8[7]	 = static_cast<uint8_t>(str);
		result.values.xUint8[8]	 = static_cast<uint8_t>(str);
		result.values.xUint8[9]	 = static_cast<uint8_t>(str);
		result.values.xUint8[10] = static_cast<uint8_t>(str);
		result.values.xUint8[11] = static_cast<uint8_t>(str);
		result.values.xUint8[12] = static_cast<uint8_t>(str);
		result.values.xUint8[13] = static_cast<uint8_t>(str);
		result.values.xUint8[14] = static_cast<uint8_t>(str);
		result.values.xUint8[15] = static_cast<uint8_t>(str);
		return result;
	}

	template<simd_int_128_types simd_int_t01, uint8_t value> [[maybe_unused]] JSONIFIER_INLINE simd_int_t01 setValues() noexcept {
		return setValues<simd_int_t01>(value);
	}

	template<typename simd_type> JSONIFIER_INLINE bool isAscii(simd_type value) noexcept {
		return opBitMask(value) == 0;
	}

#endif

}
