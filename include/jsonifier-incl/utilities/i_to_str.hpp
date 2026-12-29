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

	template<uint64_t digitCount> struct table_gen {
		static_assert(digitCount >= 2 && digitCount <= 4);
		using value_type = conditional_t<digitCount == 2, uint16_t, uint32_t>;
		static constexpr uint64_t size{ [] {
			uint64_t returnValue{ 1 };
			for (uint64_t i{ 0 }; i < digitCount; ++i) {
				returnValue *= 10;
			}
			return returnValue;
		}() };
		static consteval array<value_type, size> genTable() noexcept {
			array<value_type, size> returnValue{};
			for (uint64_t i{ 0 }; i < size; ++i) {
				uint64_t divisor{ size / 10 };
				for (uint64_t j{ 0 }; j < digitCount; ++j) {
					const auto digit{ static_cast<value_type>(static_cast<uint8_t>('0') + (i / divisor % 10)) };
					const uint64_t shift{ (std::endian::native == std::endian::little ? j : sizeof(value_type) - 1 - j) * 8 };
					returnValue[i] |= static_cast<value_type>(digit << shift);
					divisor /= 10;
				}
			}
			return returnValue;
		}
		alignas(64) static constexpr auto values{ genTable() };
	};

	consteval array<uint32_t, 1000> genPackedThreeDigitTable() noexcept {
		array<uint32_t, 1000> returnValue{};
		for (uint32_t i{ 0 }; i < 1000; ++i) {
			const uint32_t length{ i > 99U ? 3U : i > 9U ? 2U : 1U };
			const uint32_t first{ static_cast<uint32_t>('0' + i / 100) };
			const uint32_t second{ static_cast<uint32_t>('0' + i / 10 % 10) };
			const uint32_t third{ static_cast<uint32_t>('0' + i % 10) };
			if constexpr (std::endian::native == std::endian::little) {
				returnValue[i] = ((first | (second << 8) | (third << 16)) >> (8U * (3U - length))) | (length << 24);
			} else {
				returnValue[i] = (((first << 24) | (second << 16) | (third << 8)) << (8U * (3U - length))) | length;
			}
		}
		return returnValue;
	}

	alignas(64) inline constexpr auto oneOrTwoDigitTable{ genOneOrTwoDigitTable() };
	alignas(64) inline constexpr auto packedThreeDigitTable{ genPackedThreeDigitTable() };
	inline constexpr const auto* __restrict packedThreeDigitData{ packedThreeDigitTable.data() };
	inline constexpr const auto* __restrict oneOrTwoDigitData{ oneOrTwoDigitTable.data() };
	inline constexpr const auto* __restrict twoDigitData{ table_gen<2>::values.data() };
	inline constexpr const auto* __restrict threeDigitData{ table_gen<3>::values.data() };
	inline constexpr const auto* __restrict fourDigitData{ table_gen<4>::values.data() };

	template<typename v_type> struct to_chars;

	template<uint_types v_type> JSONIFIER_INLINE void copy3Digits(write_buffer_ptr buf, const v_type value) noexcept {
		uint32_t packed;
		pow2_memcpy::template impl<4ULL>(&packed, &threeDigitData[value]);
		pow2_memcpy::template impl<2ULL>(buf, &packed);
		buf[2] = static_cast<uint8_t>(packed >> 16);
	}

	template<typename v_type, uint64_t digitLength> struct to_chars_internal;

	template<uint_types v_type> struct to_chars_internal<v_type, 5ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type a{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::template impl<4ULL>(buf + 1, fourDigitData + value - a * 10000);
			return buf + 5;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 6ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type ab{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			pow2_memcpy::template impl<2ULL>(buf, twoDigitData + ab);
			pow2_memcpy::template impl<4ULL>(buf + 2, fourDigitData + value - (ab * 10000ULL));
			return buf + 6;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 7ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abc{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			copy3Digits(buf, abc);
			pow2_memcpy::template impl<4ULL>(buf + 3, fourDigitData + value - (abc * 10000ULL));
			return buf + 7;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 8ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcd{ static_cast<v_type>(value * 3518437209ULL >> 45) };
			pow2_memcpy::template impl<4ULL>(buf, fourDigitData + abcd);
			pow2_memcpy::template impl<4ULL>(buf + 4, fourDigitData + value - (abcd * 10000ULL));
			return buf + 8;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 9ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type a{ static_cast<v_type>(value / 100000000ULL) };
			const v_type bcdefghi{ static_cast<v_type>(value - a * 100000000ULL) };
			const v_type bcde{ static_cast<v_type>(bcdefghi * 3518437209ULL >> 45) };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::template impl<4ULL>(buf + 1, fourDigitData + bcde);
			pow2_memcpy::template impl<4ULL>(buf + 5, fourDigitData + bcdefghi - bcde * 10000ULL);
			return buf + 9;
		}
	};

	template<uint_types v_type> struct to_chars_internal<v_type, 10ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type ab{ static_cast<v_type>(value / 100000000ULL) };
			const v_type cdefghij{ static_cast<v_type>(value - ab * 100000000ULL) };
			const v_type cdef{ static_cast<v_type>(cdefghij * 3518437209ULL >> 45) };
			pow2_memcpy::template impl<2ULL>(buf, twoDigitData + ab);
			pow2_memcpy::template impl<4ULL>(buf + 2, fourDigitData + cdef);
			pow2_memcpy::template impl<4ULL>(buf + 6, fourDigitData + cdefghij - cdef * 10000ULL);
			return buf + 10;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 11ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abc{ value / 100000000ULL };
			const v_type defghijk{ value - abc * 100000000ULL };
			const v_type defg{ defghijk * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::template impl<4ULL>(buf + 3, fourDigitData + defg);
			pow2_memcpy::template impl<4ULL>(buf + 7, fourDigitData + defghijk - defg * 10000ULL);
			return buf + 11;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 12ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcd{ value / 100000000ULL };
			const v_type efghijkl{ value - abcd * 100000000ULL };
			const v_type efgh{ efghijkl * 3518437209ULL >> 45 };
			pow2_memcpy::template impl<4ULL>(buf, fourDigitData + abcd);
			pow2_memcpy::template impl<4ULL>(buf + 4, fourDigitData + efgh);
			pow2_memcpy::template impl<4ULL>(buf + 8, fourDigitData + efghijkl - efgh * 10000ULL);
			return buf + 12;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 13ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcde{ value / 100000000ULL };
			const v_type fghijklm{ value - abcde * 100000000ULL };
			const v_type a{ abcde * 3518437209ULL >> 45 };
			const v_type fghi{ fghijklm * 3518437209ULL >> 45 };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::template impl<4ULL>(buf + 1, fourDigitData + abcde - a * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 5, fourDigitData + fghi);
			pow2_memcpy::template impl<4ULL>(buf + 9, fourDigitData + fghijklm - fghi * 10000ULL);
			return buf + 13;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 14ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdef{ value / 100000000ULL };
			const v_type ghijklmn{ value - abcdef * 100000000ULL };
			const v_type ab{ abcdef * 3518437209ULL >> 45 };
			const v_type ghij{ ghijklmn * 3518437209ULL >> 45 };
			pow2_memcpy::template impl<2ULL>(buf, twoDigitData + ab);
			pow2_memcpy::template impl<4ULL>(buf + 2, fourDigitData + abcdef - ab * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 6, fourDigitData + ghij);
			pow2_memcpy::template impl<4ULL>(buf + 10, fourDigitData + ghijklmn - ghij * 10000ULL);
			return buf + 14;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 15ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefg{ value / 100000000ULL };
			const v_type hijklmno{ value - abcdefg * 100000000ULL };
			const v_type abc{ abcdefg * 3518437209ULL >> 45 };
			const v_type hijk{ hijklmno * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::template impl<4ULL>(buf + 3, fourDigitData + abcdefg - abc * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 7, fourDigitData + hijk);
			pow2_memcpy::template impl<4ULL>(buf + 11, fourDigitData + hijklmno - hijk * 10000ULL);
			return buf + 15;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 16ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefgh{ value / 100000000ULL };
			const v_type ijklmnop{ value - abcdefgh * 100000000ULL };
			const v_type abcd{ abcdefgh * 3518437209ULL >> 45 };
			const v_type ijkl{ ijklmnop * 3518437209ULL >> 45 };
			pow2_memcpy::template impl<4ULL>(buf, fourDigitData + abcd);
			pow2_memcpy::template impl<4ULL>(buf + 4, fourDigitData + abcdefgh - abcd * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 8, fourDigitData + ijkl);
			pow2_memcpy::template impl<4ULL>(buf + 12, fourDigitData + ijklmnop - ijkl * 10000ULL);
			return buf + 16;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 17ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghi{ value / 100000000ULL };
			const v_type jklmnopq{ value - abcdefghi * 100000000ULL };
			const v_type a{ abcdefghi / 100000000ULL };
			const v_type bcdefghi{ abcdefghi - a * 100000000ULL };
			const v_type bcde{ bcdefghi * 3518437209ULL >> 45 };
			const v_type jklm{ jklmnopq * 3518437209ULL >> 45 };
			*buf = static_cast<uint8_t>(a + '0');
			pow2_memcpy::template impl<4ULL>(buf + 1, fourDigitData + bcde);
			pow2_memcpy::template impl<4ULL>(buf + 5, fourDigitData + bcdefghi - bcde * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 9, fourDigitData + jklm);
			pow2_memcpy::template impl<4ULL>(buf + 13, fourDigitData + jklmnopq - jklm * 10000ULL);
			return buf + 17;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 18ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghij{ value / 100000000ULL };
			const v_type klmnopqr{ value - abcdefghij * 100000000ULL };
			const v_type ab{ abcdefghij / 100000000ULL };
			const v_type cdefghij{ abcdefghij - ab * 100000000ULL };
			const v_type cdef{ cdefghij * 3518437209ULL >> 45 };
			const v_type klmn{ klmnopqr * 3518437209ULL >> 45 };
			pow2_memcpy::template impl<2ULL>(buf, twoDigitData + ab);
			pow2_memcpy::template impl<4ULL>(buf + 2, fourDigitData + cdef);
			pow2_memcpy::template impl<4ULL>(buf + 6, fourDigitData + cdefghij - cdef * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 10, fourDigitData + klmn);
			pow2_memcpy::template impl<4ULL>(buf + 14, fourDigitData + klmnopqr - klmn * 10000ULL);
			return buf + 18;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 19ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghijk{ value / 100000000ULL };
			const v_type lmnopqrs{ value - abcdefghijk * 100000000ULL };
			const v_type abc{ abcdefghijk / 100000000ULL };
			const v_type defghijk{ abcdefghijk - abc * 100000000ULL };
			const v_type defg{ defghijk * 3518437209ULL >> 45 };
			const v_type lmno{ lmnopqrs * 3518437209ULL >> 45 };
			copy3Digits(buf, abc);
			pow2_memcpy::template impl<4ULL>(buf + 3, fourDigitData + defg);
			pow2_memcpy::template impl<4ULL>(buf + 7, fourDigitData + defghijk - defg * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 11, fourDigitData + lmno);
			pow2_memcpy::template impl<4ULL>(buf + 15, fourDigitData + lmnopqrs - lmno * 10000ULL);
			return buf + 19;
		}
	};

	template<uint64_types v_type> struct to_chars_internal<v_type, 20ULL> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			const v_type abcdefghijkl{ value / 100000000ULL };
			const v_type mnopqrst{ value - abcdefghijkl * 100000000ULL };
			const v_type abcd{ abcdefghijkl / 100000000ULL };
			const v_type efghijkl{ abcdefghijkl - abcd * 100000000ULL };
			const v_type efgh{ efghijkl * 3518437209ULL >> 45 };
			const v_type mnop{ mnopqrst * 3518437209ULL >> 45 };
			pow2_memcpy::template impl<4ULL>(buf, fourDigitData + abcd);
			pow2_memcpy::template impl<4ULL>(buf + 4, fourDigitData + efgh);
			pow2_memcpy::template impl<4ULL>(buf + 8, fourDigitData + efghijkl - efgh * 10000ULL);
			pow2_memcpy::template impl<4ULL>(buf + 12, fourDigitData + mnop);
			pow2_memcpy::template impl<4ULL>(buf + 16, fourDigitData + mnopqrst - mnop * 10000ULL);
			return buf + 20;
		}
	};

	template<uint64_types auto size, uint_types v_type>
	JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> implInternal(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
		return to_chars_internal<v_type, size>::impl(buf, value);
	}

	// Idea for this specific evolved implementation of our original 4-digit algorithm (shown above), sampled from Dr. Lemire's library, simdjson: https://github.com/simdjson/simdjson
	struct digit_writer {
		JSONIFIER_INLINE static void writeFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			pow2_memcpy::template impl<4ULL>(buf, fourDigitData + value);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneOrTwo(write_buffer_ptr buf, const uint32_t value) noexcept {
			pow2_memcpy::template impl<2ULL>(buf, oneOrTwoDigitData + value);
			return buf + 1 + static_cast<uint64_t>(value >= 10U);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t zerosLocal{ static_cast<uint32_t>(value < 10U) + static_cast<uint32_t>(value < 100U) + static_cast<uint32_t>(value < 1000U) };
			pow2_memcpy::template impl<4ULL>(buf, std::bit_cast<read_buffer_ptr>(fourDigitData + value) + zerosLocal);
			return buf + 4 - zerosLocal;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToThree(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t packed{ packedThreeDigitData[value] };
			pow2_memcpy::template impl<4ULL>(buf, &packed);
			return buf + (std::endian::native == std::endian::little ? packed >> 24 : packed & 0xFFU);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeEight(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t high{ static_cast<uint32_t>((static_cast<uint64_t>(value) * 109951163ULL) >> 40) };
			writeFour(buf, high);
			writeFour(buf + 4, value - high * 10000U);
			return buf + 8;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeBelow1e8(write_buffer_ptr buf, const uint32_t value) noexcept {
			if (value < 1000U) {
				return writeOneToThree(buf, value);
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

	template<uint64_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			if (value < 100000000ULL) {
				return digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
			}
			const uint64_t high{ static_cast<uint64_t>(value) / 100000000ULL };
			const uint32_t low{ static_cast<uint32_t>(static_cast<uint64_t>(value) - high * 100000000ULL) };
			if (high < 100ULL) {
				buf = digit_writer::writeOneOrTwo(buf, static_cast<uint32_t>(high));
			} else if (high < 100000000ULL) {
				buf = digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(high));
			} else {
				const uint64_t top{ high / 100000000ULL };
				buf = digit_writer::writeOneToFour(buf, static_cast<uint32_t>(top));
				buf = digit_writer::writeEight(buf, static_cast<uint32_t>(high - top * 100000000ULL));
			}
			return digit_writer::writeEight(buf, low);
		}
	};

	template<uint32_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 100000U	  ? value < 1000U ? value < 100U ? value < 10U ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
																				   : (static_cast<void>(pow2_memcpy::template impl<2ULL>(buf, twoDigitData + value)), buf + 2)
																	 : (static_cast<void>(copy3Digits(buf, value)), buf + 3)
					: value < 10000ULL			   ? (static_cast<void>(pow2_memcpy::template impl<4ULL>(buf, fourDigitData + value)), buf + 4)
												   : implInternal<5ULL>(buf, value)
				: value < 10000000U	  ? value < 1000000U ? implInternal<6ULL>(buf, value) : implInternal<7ULL>(buf, value)
				: value < 1000000000U ? value < 100000000U ? implInternal<8ULL>(buf, value) : implInternal<9ULL>(buf, value)
									  : implInternal<10ULL>(buf, value);
		}
	};

	template<uint16_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			return value < 1000U   ? value < 100U ? value < 10U ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
																: (static_cast<void>(pow2_memcpy::template impl<2ULL>(buf, twoDigitData + value)), buf + 2)
												  : (static_cast<void>(copy3Digits(buf, value)), buf + 3)
				: value < 10000ULL ? (static_cast<void>(pow2_memcpy::template impl<4ULL>(buf, fourDigitData + value)), buf + 4)
								   : implInternal<5ULL>(buf, value);
		}
	};

	template<uint8_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf, const v_type value) noexcept {
			return value < 100 ? value < 10 ? (static_cast<void>(buf[0] = static_cast<uint8_t>(value + '0')), buf + 1)
											: (static_cast<void>(pow2_memcpy::template impl<2>(buf, &twoDigitData[value])), buf + 2)
							   : (static_cast<void>(copy3Digits(buf, value)), buf + 3);
		}
	};

	template<int_types v_type> struct to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			using unsigned_type = std::make_unsigned_t<v_type>;
			const bool negative{ value < 0 };
			const unsigned_type magnitude{ negative ? static_cast<unsigned_type>(unsigned_type{ 0 } - static_cast<unsigned_type>(value)) : static_cast<unsigned_type>(value) };
			*buf = '-';
			return to_chars<unsigned_type>::impl(buf + negative, magnitude);
		}
	};

	struct pod_digit_writer : digit_writer {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToFour(write_buffer_ptr buf, const uint32_t value) noexcept {
			if constexpr (std::endian::native == std::endian::little) {
				const uint32_t chars{ fourDigitData[value] };
				const uint32_t skippedBits{ static_cast<uint32_t>(std::countr_zero((chars ^ 0x30303030U) | 1U << 24)) & 24U };
				const uint32_t trimmed{ chars >> skippedBits };
				pow2_memcpy::template impl<4ULL>(buf, &trimmed);
				return buf + 4 - (skippedBits >> 3);
			} else {
				const uint32_t zerosLocal{ static_cast<uint32_t>(value < 10U) + static_cast<uint32_t>(value < 100U) + static_cast<uint32_t>(value < 1000U) };
				pow2_memcpy::template impl<4ULL>(buf, std::bit_cast<read_buffer_ptr>(fourDigitData + value) + zerosLocal);
				return buf + 4 - zerosLocal;
			}
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeOneToEight(write_buffer_ptr buf, const uint32_t value) noexcept {
			const uint32_t high{ static_cast<uint32_t>((static_cast<uint64_t>(value) * 109951163ULL) >> 40) };
			if constexpr (std::endian::native == std::endian::little) {
				const uint64_t chars{ static_cast<uint64_t>(fourDigitData[high]) | static_cast<uint64_t>(fourDigitData[value - high * 10000U]) << 32 };
				const uint64_t skippedBits{ static_cast<uint64_t>(std::countr_zero((chars ^ 0x3030303030303030ULL) | 1ULL << 56)) & 56ULL };
				const uint64_t trimmed{ chars >> skippedBits };
				pow2_memcpy::template impl<8ULL>(buf, &trimmed);
				return buf + 8 - (skippedBits >> 3);
			} else {
				if (high == 0U) {
					return writeOneToFour(buf, value);
				}
				buf = writeOneToFour(buf, high);
				writeFour(buf, value - high * 10000U);
				return buf + 4;
			}
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeBelow1e8(write_buffer_ptr buf, const uint32_t value) noexcept {
			if (value < 10000U) {
				return writeOneToFour(buf, value);
			}
			return writeOneToEight(buf, value);
		}
	};

	template<typename v_type> struct pod_to_chars : to_chars<v_type> {};

	template<uint64_types v_type> struct pod_to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			if (value < 100000000ULL) {
				return pod_digit_writer::writeBelow1e8(buf, static_cast<uint32_t>(value));
			}
			const uint64_t high{ static_cast<uint64_t>(value) / 100000000ULL };
			const uint32_t low{ static_cast<uint32_t>(static_cast<uint64_t>(value) - high * 100000000ULL) };
			if (high < 100000000ULL) {
				buf = pod_digit_writer::writeOneToEight(buf, static_cast<uint32_t>(high));
			} else {
				const uint64_t top{ high / 100000000ULL };
				buf = pod_digit_writer::writeOneToFour(buf, static_cast<uint32_t>(top));
				buf = pod_digit_writer::writeEight(buf, static_cast<uint32_t>(high - top * 100000000ULL));
			}
			return pod_digit_writer::writeEight(buf, low);
		}
	};

	template<int64_types v_type> struct pod_to_chars<v_type> {
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr buf JSONIFIER_LIFETIME_BOUND, const v_type value) noexcept {
			using unsigned_type = std::make_unsigned_t<v_type>;
			const bool negative{ value < 0 };
			const unsigned_type magnitude{ negative ? static_cast<unsigned_type>(unsigned_type{ 0 } - static_cast<unsigned_type>(value)) : static_cast<unsigned_type>(value) };
			*buf = '-';
			return pod_to_chars<unsigned_type>::impl(buf + negative, magnitude);
		}
	};
}
