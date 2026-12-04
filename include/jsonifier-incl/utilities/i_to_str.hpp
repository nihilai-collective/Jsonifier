/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/i_to_str.hpp
 */
#pragma once

#include <jsonifier-incl/containers/aligned_allocator.hpp>
#include <jsonifier-incl/utilities/simd_digits.hpp>

namespace jsonifier::internal {

	consteval array<uint16_t, 100> genOneOrTwoDigitTable() noexcept {
		array<uint16_t, 100> returnValue{};
		for (uint64_t i{ 0 }; i < 100; ++i) {
			const uint16_t first{ static_cast<uint16_t>(static_cast<uint8_t>('0') + (i < 10 ? i : i / 10)) };
			const uint16_t second{ static_cast<uint16_t>(i < 10 ? 0 : static_cast<uint8_t>('0') + i % 10) };
			returnValue[i] = std::endian::native == std::endian::little ? static_cast<uint16_t>(first | (second << 8)) : static_cast<uint16_t>((first << 8) | second);
		}
		return returnValue;
	}

	consteval array<uint32_t, 10000> genFourDigitTable() noexcept {
		array<uint32_t, 10000> returnValue{};
		for (uint64_t i{ 0 }; i < 10000; ++i) {
			uint64_t divisor{ 1000 };
			for (uint64_t j{ 0 }; j < sizeof(uint32_t); ++j) {
				const auto digit{ static_cast<uint32_t>(static_cast<uint8_t>('0') + (i / divisor % 10)) };
				const uint64_t shift{ (std::endian::native == std::endian::little ? j : sizeof(uint32_t) - 1 - j) * 8 };
				returnValue[i] |= static_cast<uint32_t>(digit << shift);
				divisor /= 10;
			}
		}
		return returnValue;
	}

	alignas(64) inline constexpr auto oneOrTwoDigitTable{ genOneOrTwoDigitTable() };
	inline constexpr const auto* __restrict oneOrTwoDigitData{ oneOrTwoDigitTable.data() };
	alignas(64) inline constexpr auto fourDigitTable{ genFourDigitTable() };
	inline constexpr const auto* __restrict fourDigitData{ fourDigitTable.data() };

	template<typename v_type> struct to_chars;

	// Idea for this specific evolved implementation of our original 4-digit algorithm (https://github.com/nihilai-collective/Jsonifier/blob/9790d83ecdd997b70c31bd8f604d6f3b431997dc/include/jsonifier-incl/utilities/IToStr.hpp#L93-L124), sampled from Dr. Lemire's library, simdjson: https://github.com/simdjson/simdjson
	struct digit_writer {
		JSONIFIER_INLINE static void writeFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			pow2MemcpyWrapper<4ULL>(buf, fourDigitData + value);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneOrTwo(write_buffer_ptr buf, const uint32_t value) noexcept {
			pow2MemcpyWrapper<2ULL>(buf, oneOrTwoDigitData + value);
			return buf + 1 + static_cast<uint64_t>(value >= 10U);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t zerosLocal{ static_cast<uint32_t>(value < 10U) + static_cast<uint32_t>(value < 100U) + static_cast<uint32_t>(value < 1000U) };
			pow2MemcpyWrapper<4ULL>(buf, std::bit_cast<read_buffer_ptr>(fourDigitData + value) + zerosLocal);
			return buf + 4 - zerosLocal;
		}

		JSONIFIER_INLINE static void writeEight(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t high{ static_cast<uint32_t>((static_cast<uint64_t>(value) * 109951163ULL) >> 40) };
			writeFour(buf, high);
			writeFour(buf + 4, value - high * 10000U);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeBelow1e8(write_buffer_ptr buf, const uint32_t value) noexcept {
			if (value < 100U) {
				return writeOneOrTwo(buf, value);
			}
			if (value < 10000U) {
				return writeOneToFour(buf, value);
			}
			const uint32_t high{ static_cast<uint32_t>((static_cast<uint64_t>(value) * 109951163ULL) >> 40) };
			buf = writeOneToFour(buf, high);
			writeFour(buf, value - high * 10000U);
			return buf + 4;
		}
	};

#if JSONIFIER_AVX512_IFMA

	struct wide_digit_writer {
		JSONIFIER_INLINE static __m128i sixteenDigits(const uint64_t value) noexcept {
			const uint64_t high{ value / 100000000ULL };
			const uint64_t low{ value - high * 100000000ULL };
			const __m512i chunkSplit{ _mm512_set1_epi64(450359962738LL) };
			const __m512i chunkRemainder{ _mm512_set1_epi64(static_cast<int64_t>((1ULL << 52) - 10000ULL)) };
			const __m512i digitScales{ _mm512_setr_epi64(450359962738LL, 4503599627371LL, 45035996273705LL, 450359962737050LL, 450359962738LL, 4503599627371LL, 45035996273705LL,
				450359962737050LL) };
			const __m512i asciiZero{ _mm512_set1_epi64('0') };
			const __m512i ten{ _mm512_set1_epi64(10) };
			const __m512i zero{ _mm512_setzero_si512() };
			const __m512i highEight{ _mm512_set1_epi64(static_cast<int64_t>(high)) };
			const __m512i lowEight{ _mm512_set1_epi64(static_cast<int64_t>(low)) };
			const __m512i highQuotient{ _mm512_madd52hi_epu64(zero, highEight, chunkSplit) };
			const __m512i lowQuotient{ _mm512_madd52hi_epu64(zero, lowEight, chunkSplit) };
			const __m512i highChunks{ _mm512_mask_blend_epi64(0xF0, highQuotient, _mm512_madd52lo_epu64(highEight, highQuotient, chunkRemainder)) };
			const __m512i lowChunks{ _mm512_mask_blend_epi64(0xF0, lowQuotient, _mm512_madd52lo_epu64(lowEight, lowQuotient, chunkRemainder)) };
			const __m512i highDigits{ _mm512_madd52hi_epu64(asciiZero, _mm512_madd52lo_epu64(zero, highChunks, digitScales), ten) };
			const __m512i lowDigits{ _mm512_madd52hi_epu64(asciiZero, _mm512_madd52lo_epu64(zero, lowChunks, digitScales), ten) };
			return _mm_unpacklo_epi64(_mm512_cvtepi64_epi8(highDigits), _mm512_cvtepi64_epi8(lowDigits));
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeNineToSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			const __m128i digits{ sixteenDigits(value) };
			const uint32_t leadingZeros{ static_cast<uint32_t>(std::countr_one(static_cast<uint32_t>(_mm_cmpeq_epi8_mask(digits, _mm_set1_epi8('0'))))) };
			const __mmask16 significant{ static_cast<__mmask16>(0xFFFFU << leadingZeros) };
			_mm_storeu_si128(std::bit_cast<__m128i*>(buf), _mm_maskz_compress_epi8(significant, digits));
			return buf + 16 - leadingZeros;
		}

		JSONIFIER_INLINE static void writeSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			_mm_storeu_si128(std::bit_cast<__m128i*>(buf), sixteenDigits(value));
		}
	};

#elif JSONIFIER_ANY_SIMD

	consteval array<uint8_t, 32> genWideShiftTable() noexcept {
		array<uint8_t, 32> returnValue{};
		for (uint64_t i{ 0 }; i < 32; ++i) {
			returnValue[i] = static_cast<uint8_t>(i < 16 ? static_cast<uint8_t>(JSONIFIER_ANY_AVX ? 15 - i : i) : 0x80);
		}
		return returnValue;
	}

	alignas(64) inline constexpr auto wideShiftTable{ genWideShiftTable() };

	struct wide_digit_writer {
	#if JSONIFIER_NEON || JSONIFIER_SVE2
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeShifted(write_buffer_ptr buf, const uint8x16_t digits, const uint32_t leadingZeros) noexcept {
			const uint8x16_t shifted{ vqtbl1q_u8(digits, vld1q_u8(wideShiftTable.data() + leadingZeros)) };
			vst1q_u8(std::bit_cast<write_buffer_ptr>(buf), vorrq_u8(shifted, vdupq_n_u8(static_cast<uint8_t>('0'))));
			return buf + 16 - leadingZeros;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeNineToSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			const uint8x16_t digits{ vrev64q_u8(toUnshuffledDigits(value)) };
			const uint16x8_t isNotZero{ vreinterpretq_u16_u8(vcgtzq_s8(vreinterpretq_s8_u8(digits))) };
			const uint64_t nonzeroMask{ vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(isNotZero, 4U)), 0) };
			return writeShifted(buf, digits, static_cast<uint32_t>(ctz(nonzeroMask)) >> 2U);
		}

		JSONIFIER_INLINE static void writeSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			writeShifted(buf, vrev64q_u8(toUnshuffledDigits(value)), 0U);
		}
	#else
		JSONIFIER_INLINE static __m128i unshuffledDigits(const uint64_t value) noexcept {
			const uint64_t quotient{ div100Million(value) };
			const __m128i div10kLocal{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.div10k) };
			const __m128i neg10kLocal{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.neg10k) };
			const __m128i x{ _mm_set_epi64x(static_cast<int64_t>(quotient), static_cast<int64_t>(value - quotient * 100000000ULL)) };
			return toBcd4x4(_mm_add_epi64(x, _mm_mul_epu32(neg10kLocal, _mm_srli_epi64(_mm_mul_epu32(x, div10kLocal), div10kExp))));
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeShifted(write_buffer_ptr buf, const __m128i digits, const uint32_t leadingZeros) noexcept {
			const __m128i shifted{ simd::opShuffle(digits, simd::gatherValuesU<jsonifier_simd_int_128>(wideShiftTable.data() + leadingZeros)) };
			simd::storeU(simd::opOr(shifted, simd::gatherValues<jsonifier_simd_int_128>(&bcdData.zeros)), buf);
			return buf + 16 - leadingZeros;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeNineToSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			const __m128i digits{ unshuffledDigits(value) };
			const uint16_t nonzeroMask{ static_cast<uint16_t>(_mm_movemask_epi8(_mm_cmpgt_epi8(digits, _mm_setzero_si128()))) };
			return writeShifted(buf, digits, static_cast<uint32_t>(std::countl_zero(nonzeroMask)));
		}

		JSONIFIER_INLINE static void writeSixteen(write_buffer_ptr buf, const uint64_t value) noexcept {
			writeShifted(buf, unshuffledDigits(value), 0U);
		}
	#endif
	};

#endif

#if JSONIFIER_ANY_SIMD && !JSONIFIER_COMPILER_GCC

	inline constexpr bool scalarIntegerWriter{ false };

	template<uint64_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			if (value < 100000000ULL) {
				return digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
			}
			if (value < 10000000000000000ULL) {
				return wide_digit_writer::writeNineToSixteen(buf, static_cast<uint64_t>(value));
			}
			const uint64_t top{ value / 10000000000000000ULL };
			buf = digit_writer::writeOneToFour(buf, static_cast<uint32_t>(top));
			wide_digit_writer::writeSixteen(buf, static_cast<uint64_t>(value - top * 10000000000000000ULL));
			return buf + 16;
		}
	};

#else

	inline constexpr bool scalarIntegerWriter{ true };

	template<uint64_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			if (value < 100000000ULL) {
				return digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
			}
			const uint64_t high{ value / 100000000ULL };
			const uint32_t low{ static_cast<uint32_t>(value - high * 100000000ULL) };
			if (high < 100ULL) {
				buf = digit_writer::writeOneOrTwo(buf, static_cast<uint32_t>(high));
			} else if (high < 100000000ULL) {
				buf = digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(high));
			} else {
				const uint64_t top{ high / 100000000ULL };
				buf = digit_writer::writeOneToFour(buf, static_cast<uint32_t>(top));
				digit_writer::writeEight(buf, static_cast<uint32_t>(high - top * 100000000ULL));
				buf += 8;
			}
			digit_writer::writeEight(buf, low);
			return buf + 8;
		}
	};

#endif

	template<uint32_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			if (value < 100000000U) {
				return digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
			}
			const uint32_t high{ static_cast<uint32_t>(value / 100000000ULL) };
			buf = digit_writer::writeOneOrTwo(buf, high);
			digit_writer::writeEight(buf, static_cast<uint32_t>(value) - high * 100000000U);
			return buf + 8;
		}
	};

	template<uint16_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
		}
	};

	template<uint8_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 100U ? digit_writer::writeOneOrTwo(buf, static_cast<uint32_t>(value)) : digit_writer::writeOneToFour(buf, static_cast<uint32_t>(value));
		}
	};

	template<int_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			using unsigned_type = std::make_unsigned_t<v_type>;
			const bool negative{ value < 0 };
			const unsigned_type magnitude{ negative ? static_cast<unsigned_type>(unsigned_type{ 0 } - static_cast<unsigned_type>(value)) : static_cast<unsigned_type>(value) };
			*buf = '-';
			buf += static_cast<uint64_t>(negative);
			return to_chars<unsigned_type>::impl(buf, magnitude);
		}
	};
}
