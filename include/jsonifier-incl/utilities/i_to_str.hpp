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
			pow2_memcpy::impl<4ULL>(buf, fourDigitData + value);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneOrTwo(write_buffer_ptr buf, const uint32_t value) noexcept {
			pow2_memcpy::impl<2ULL>(buf, oneOrTwoDigitData + value);
			return buf + 1 + static_cast<uint64_t>(value >= 10U);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t zerosLocal{ static_cast<uint32_t>(value < 10U) + static_cast<uint32_t>(value < 100U) + static_cast<uint32_t>(value < 1000U) };
			pow2_memcpy::impl<4ULL>(buf, std::bit_cast<read_buffer_ptr>(fourDigitData + value) + zerosLocal);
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

#else

	inline constexpr bool scalarIntegerWriter{ true };

	template<uint64_t count> consteval uint64_t genTableSize() noexcept {
		uint64_t result{ 1 };
		for (uint64_t j{ 0 }; j < count; ++j) {
			result *= 10;
		}
		return result;
	}

	template<uint64_t count> using gen_table_value_t = conditional_t<(count <= 2ULL), uint16_t, uint32_t>;

	template<uint64_t count> consteval array<gen_table_value_t<count>, genTableSize<count>()> genTable() noexcept {
		using value_type = gen_table_value_t<count>;
		static constexpr uint64_t size{ genTableSize<count>() };
		array<value_type, size> t{};
		for (uint64_t i{ 0 }; i < size; ++i) {
			uint64_t divisor{ size / 10 };
			for (uint64_t j{ 0 }; j < count; ++j) {
				const auto digit{ static_cast<value_type>(static_cast<uint8_t>('0') + (i / divisor % 10)) };
				const uint64_t shift{ (std::endian::native == std::endian::little ? j : sizeof(value_type) - 1 - j) * 8 };
				t[i] |= static_cast<value_type>(digit << shift);
				divisor /= 10;
			}
		}
		return t;
	}

	alignas(64) inline constexpr auto table02{ genTable<2ULL>() };
	inline constexpr const auto* __restrict charTable2DigitData{ table02.data() };
	alignas(64) inline constexpr auto table03{ genTable<3ULL>() };
	inline constexpr const auto* __restrict charTable3DigitData{ table03.data() };
	alignas(64) inline constexpr auto table04{ genTable<4ULL>() };
	inline constexpr const auto* __restrict charTable4DigitData{ table04.data() };

#if !JSONIFIER_COMPILER_CLANG && !JSONIFIER_COMPILER_GCC && !JSONIFIER_COMPILER_MSVC

	template<uint_types v_type_new> JSONIFIER_INLINE v_type_new mulhiPortable(v_type_new a, v_type_new b) noexcept {
		using v_type = next_higher_int_t<v_type_new>;
		static constexpr uint64_t totalBits{ sizeof(v_type_new) * 8 };
		static constexpr uint64_t halfBits{ totalBits / 2 };
		static constexpr v_type mask{ (static_cast<v_type>(1) << halfBits) - 1 };
		const v_type aLo{ static_cast<v_type>(a) & mask };
		const v_type aHi{ static_cast<v_type>(a) >> halfBits };
		const v_type bLo{ static_cast<v_type>(b) & mask };
		const v_type bHi{ static_cast<v_type>(b) >> halfBits };
		const v_type loLo{ aLo * bLo };
		const v_type hiLo{ aHi * bLo };
		const v_type loHi{ aLo * bHi };
		const v_type hiHi{ aHi * bHi };
		const v_type cross{ (loLo >> halfBits) + (hiLo & mask) + (loHi & mask) };
		return static_cast<v_type_new>(hiHi + (hiLo >> halfBits) + (loHi >> halfBits) + (cross >> halfBits));
	}

#endif

	struct multiply_and_shift {
		JSONIFIER_INLINE static uint64_t impl(uint64_t value) noexcept {
#if JSONIFIER_COMPILER_CLANG || JSONIFIER_COMPILER_GCC
			return static_cast<uint64_t>(static_cast<__uint128_t>(value) * 12379400392853802749ULL >> 90);
#elif JSONIFIER_COMPILER_MSVC
			uint64_t highPart;
			_umul128(12379400392853802749ULL, value, &highPart);
			return static_cast<uint64_t>(highPart >> (90 - 64ULL));
#else
			return static_cast<uint64_t>(mulhiPortable(value, 12379400392853802749ULL) >> (90 - 64ULL));
#endif
		}
	};

	template<uint_types v_type> JSONIFIER_INLINE void copy3Digits(write_buffer_ptr buf, const v_type value) noexcept {
		uint32_t packed;
		pow2_memcpy::impl<4ULL>(&packed, &charTable3DigitData[value]);
		pow2_memcpy::impl<2ULL>(buf, &packed);
		buf[2] = static_cast<uint8_t>(packed >> 16);
	}

	template<typename v_type, uint64_t digitLength> struct to_chars_internal;

	template<typename v_type> struct to_chars;

	template<uint_types v_type> struct to_chars_internal<v_type, 5ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type a{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::impl<4ULL>(buf + 1, charTable4DigitData + value - a * 10000);
			return buf + 5;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 6ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type ab{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + ab);
			pow2_memcpy::impl<4ULL>(buf + 2, charTable4DigitData + value - (ab * 10000ULL));
			return buf + 6;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 7ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abc{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			copy3Digits(buf, abc);
			pow2_memcpy::impl<4ULL>(buf + 3, charTable4DigitData + value - (abc * 10000ULL));
			return buf + 7;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 8ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcd{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + abcd);
			pow2_memcpy::impl<4ULL>(buf + 4, charTable4DigitData + value - (abcd * 10000ULL));
			return buf + 8;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 9ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type a{ static_cast<v_type>(multiply_and_shift::impl(value)) };
			const v_type bcdefghi{ static_cast<v_type>(value - a * 100000000ULL) };
			const v_type bcde{ static_cast<v_type>(bcdefghi * 3518437209ULL >> 45) };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::impl<4ULL>(buf + 1, charTable4DigitData + bcde);
			pow2_memcpy::impl<4ULL>(buf + 5, charTable4DigitData + bcdefghi - bcde * 10000ULL);
			return buf + 9;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 10ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type ab{ static_cast<v_type>(multiply_and_shift::impl(value)) };
			const v_type cdefghij{ static_cast<v_type>(value - ab * 100000000ULL) };
			const v_type cdef{ static_cast<v_type>(cdefghij * 3518437209ULL >> 45) };
			pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + ab);
			pow2_memcpy::impl<4ULL>(buf + 2, charTable4DigitData + cdef);
			pow2_memcpy::impl<4ULL>(buf + 6, charTable4DigitData + cdefghij - cdef * 10000ULL);
			return buf + 10;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 11ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abc{ multiply_and_shift::impl(value) };
			const v_type defghijk{ value - abc * 100000000ULL };
			const v_type defg{ defghijk * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::impl<4ULL>(buf + 3, charTable4DigitData + defg);
			pow2_memcpy::impl<4ULL>(buf + 7, charTable4DigitData + defghijk - defg * 10000ULL);
			return buf + 11;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 12ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcd{ multiply_and_shift::impl(value) };
			const v_type efghijkl{ value - abcd * 100000000ULL };
			const v_type efgh{ efghijkl * 3518437209ULL >> 45 };
			pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + abcd);
			pow2_memcpy::impl<4ULL>(buf + 4, charTable4DigitData + efgh);
			pow2_memcpy::impl<4ULL>(buf + 8, charTable4DigitData + efghijkl - efgh * 10000ULL);
			return buf + 12;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 13ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcde{ multiply_and_shift::impl(value) };
			const v_type fghijklm{ value - abcde * 100000000ULL };
			const v_type a{ abcde * 3518437209ULL >> 45 };
			const v_type fghi{ fghijklm * 3518437209ULL >> 45 };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::impl<4ULL>(buf + 1, charTable4DigitData + abcde - a * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 5, charTable4DigitData + fghi);
			pow2_memcpy::impl<4ULL>(buf + 9, charTable4DigitData + fghijklm - fghi * 10000ULL);
			return buf + 13;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 14ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdef{ multiply_and_shift::impl(value) };
			const v_type ghijklmn{ value - abcdef * 100000000ULL };
			const v_type ab{ abcdef * 3518437209ULL >> 45 };
			const v_type ghij{ ghijklmn * 3518437209ULL >> 45 };
			pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + ab);
			pow2_memcpy::impl<4ULL>(buf + 2, charTable4DigitData + abcdef - ab * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 6, charTable4DigitData + ghij);
			pow2_memcpy::impl<4ULL>(buf + 10, charTable4DigitData + ghijklmn - ghij * 10000ULL);
			return buf + 14;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 15ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefg{ multiply_and_shift::impl(value) };
			const v_type hijklmno{ value - abcdefg * 100000000ULL };
			const v_type abc{ abcdefg * 3518437209ULL >> 45 };
			const v_type hijk{ hijklmno * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::impl<4ULL>(buf + 3, charTable4DigitData + abcdefg - abc * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 7, charTable4DigitData + hijk);
			pow2_memcpy::impl<4ULL>(buf + 11, charTable4DigitData + hijklmno - hijk * 10000ULL);
			return buf + 15;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 16ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefgh{ multiply_and_shift::impl(value) };
			const v_type ijklmnop{ value - abcdefgh * 100000000ULL };
			const v_type abcd{ abcdefgh * 3518437209ULL >> 45 };
			const v_type ijkl{ ijklmnop * 3518437209ULL >> 45 };
			pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + abcd);
			pow2_memcpy::impl<4ULL>(buf + 4, charTable4DigitData + abcdefgh - abcd * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 8, charTable4DigitData + ijkl);
			pow2_memcpy::impl<4ULL>(buf + 12, charTable4DigitData + ijklmnop - ijkl * 10000ULL);
			return buf + 16;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 17ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghi{ multiply_and_shift::impl(value) };
			const v_type jklmnopq{ value - abcdefghi * 100000000ULL };
			const v_type a{ multiply_and_shift::impl(abcdefghi) };
			const v_type bcdefghi{ abcdefghi - a * 100000000ULL };
			const v_type bcde{ bcdefghi * 3518437209ULL >> 45 };
			const v_type jklm{ jklmnopq * 3518437209ULL >> 45 };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::impl<4ULL>(buf + 1, charTable4DigitData + bcde);
			pow2_memcpy::impl<4ULL>(buf + 5, charTable4DigitData + bcdefghi - bcde * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 9, charTable4DigitData + jklm);
			pow2_memcpy::impl<4ULL>(buf + 13, charTable4DigitData + jklmnopq - jklm * 10000ULL);
			return buf + 17;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 18ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghij{ multiply_and_shift::impl(value) };
			const v_type klmnopqr{ value - abcdefghij * 100000000ULL };
			const v_type ab{ multiply_and_shift::impl(abcdefghij) };
			const v_type cdefghij{ abcdefghij - ab * 100000000ULL };
			const v_type cdef{ cdefghij * 3518437209ULL >> 45 };
			const v_type klmn{ klmnopqr * 3518437209ULL >> 45 };
			pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + ab);
			pow2_memcpy::impl<4ULL>(buf + 2, charTable4DigitData + cdef);
			pow2_memcpy::impl<4ULL>(buf + 6, charTable4DigitData + cdefghij - cdef * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 10, charTable4DigitData + klmn);
			pow2_memcpy::impl<4ULL>(buf + 14, charTable4DigitData + klmnopqr - klmn * 10000ULL);
			return buf + 18;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 19ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghijk{ multiply_and_shift::impl(value) };
			const v_type lmnopqrs{ value - abcdefghijk * 100000000ULL };
			const v_type abc{ multiply_and_shift::impl(abcdefghijk) };
			const v_type defghijk{ abcdefghijk - abc * 100000000ULL };
			const v_type defg{ defghijk * 3518437209ULL >> 45 };
			const v_type lmno{ lmnopqrs * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::impl<4ULL>(buf + 3, charTable4DigitData + defg);
			pow2_memcpy::impl<4ULL>(buf + 7, charTable4DigitData + defghijk - defg * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 11, charTable4DigitData + lmno);
			pow2_memcpy::impl<4ULL>(buf + 15, charTable4DigitData + lmnopqrs - lmno * 10000ULL);
			return buf + 19;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 20ULL> {
		inline static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghijkl{ multiply_and_shift::impl(value) };
			const v_type mnopqrst{ value - abcdefghijkl * 100000000ULL };
			const v_type abcd{ multiply_and_shift::impl(abcdefghijkl) };
			const v_type efghijkl{ abcdefghijkl - abcd * 100000000ULL };
			const v_type efgh{ efghijkl * 3518437209ULL >> 45 };
			const v_type mnop{ mnopqrst * 3518437209ULL >> 45 };
			pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + abcd);
			pow2_memcpy::impl<4ULL>(buf + 4, charTable4DigitData + efgh);
			pow2_memcpy::impl<4ULL>(buf + 8, charTable4DigitData + efghijkl - efgh * 10000ULL);
			pow2_memcpy::impl<4ULL>(buf + 12, charTable4DigitData + mnop);
			pow2_memcpy::impl<4ULL>(buf + 16, charTable4DigitData + mnopqrst - mnop * 10000ULL);
			return buf + 20;
		}
	};

	template<uint64_types auto size, uint_types v_type>
	JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> implInternal(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
		return to_chars_internal<v_type, size>::impl(buf, value);
	}

	template<uint64_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 100000000ULL ? value < 10000ULL ? value < 100ULL ? value < 10U ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
																						  : (static_cast<void>(pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + value)), buf + 2)
						: value < 1000U										? (static_cast<void>(copy3Digits(buf, value)), buf + 3)
																			: (static_cast<void>(pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + value)), buf + 4)
					: value < 1000000ULL				   ? value < 100000ULL ? implInternal<5ULL>(buf, value) : implInternal<6ULL>(buf, value)
					: value < 10000000ULL				   ? implInternal<7ULL>(buf, value)
														   : implInternal<8ULL>(buf, value)
				: value < 1000000000000ULL		  ? value < 10000000000ULL ? value < 1000000000ULL ? implInternal<9ULL>(buf, value) : implInternal<10ULL>(buf, value)
					: value < 100000000000ULL						? implInternal<11ULL>(buf, value)
																	: implInternal<12ULL>(buf, value)
				: value < 10000000000000000ULL	  ? value < 100000000000000ULL ? value < 10000000000000ULL ? implInternal<13ULL>(buf, value) : implInternal<14ULL>(buf, value)
					: value < 1000000000000000ULL							? implInternal<15ULL>(buf, value)
																			: implInternal<16ULL>(buf, value)
				: value < 1000000000000000000ULL  ? value < 100000000000000000ULL ? implInternal<17ULL>(buf, value) : implInternal<18ULL>(buf, value)
				: value < 10000000000000000000ULL ? implInternal<19ULL>(buf, value)
												  : implInternal<20ULL>(buf, value);
		}
	};

	template<uint32_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 100000U	  ? value < 1000U ? value < 100U ? value < 10U ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
																				   : (static_cast<void>(pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + value)), buf + 2)
																	 : (static_cast<void>(copy3Digits(buf, value)), buf + 3)
					: value < 10000ULL			   ? (static_cast<void>(pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + value)), buf + 4)
												   : implInternal<5ULL>(buf, value)
				: value < 10000000U	  ? value < 1000000U ? implInternal<6ULL>(buf, value) : implInternal<7ULL>(buf, value)
				: value < 1000000000U ? value < 100000000U ? implInternal<8ULL>(buf, value) : implInternal<9ULL>(buf, value)
									  : implInternal<10ULL>(buf, value);
		}
	};

	template<uint16_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 1000U   ? value < 100U ? value < 10U ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
																: (static_cast<void>(pow2_memcpy::impl<2ULL>(buf, charTable2DigitData + value)), buf + 2)
												  : (static_cast<void>(copy3Digits(buf, value)), buf + 3)
				: value < 10000ULL ? (static_cast<void>(pow2_memcpy::impl<4ULL>(buf, charTable4DigitData + value)), buf + 4)
								   : implInternal<5ULL>(buf, value);
		}
	};

	template<uint8_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf, const v_type value) noexcept {
			return value < 100 ? value < 10 ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
											: (static_cast<void>(pow2_memcpy::impl<2>(buf, &charTable2DigitData[value])), buf + 2)
							   : (static_cast<void>(copy3Digits(buf, value)), buf + 3);
		}
	};

	template<int_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> implNegative(write_buffer_ptr buf, const v_type value) noexcept {
			using unsigned_type = std::make_unsigned_t<v_type>;
			static constexpr unsigned_type shiftAmount{ static_cast<unsigned_type>(sizeof(v_type) * 8ULL - 1ULL) };
			*buf = '-';
			return to_chars<unsigned_type>::impl(buf + 1,
				static_cast<unsigned_type>(
					(static_cast<unsigned_type>(value) ^ static_cast<unsigned_type>(value >> shiftAmount)) - static_cast<unsigned_type>(value >> shiftAmount)));
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			using unsigned_type = std::make_unsigned_t<v_type>;
			static constexpr unsigned_type shiftAmount{ static_cast<unsigned_type>(sizeof(v_type) * 8ULL - 1ULL) };
			return (value < 0) ? implNegative(buf, value)
							   : to_chars<unsigned_type>::impl(buf,
									 static_cast<unsigned_type>((static_cast<unsigned_type>(value) ^ static_cast<unsigned_type>(value >> shiftAmount)) -
										 static_cast<unsigned_type>(value >> shiftAmount)));
		}
	};

#endif
}
