/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_number.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/generic_common_pre.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	consteval array<double, 100> generateTenths() noexcept {
		array<double, 100> returnValues{};
		for (uint64_t x{ 0 }; x < 100; ++x) {
			returnValues[x] = static_cast<double>(x) / 10.0;
		}
		return returnValues;
	}

	inline constexpr array<double, 100> tenths{ generateTenths() };

	struct tape_double_parser {
		using format = binary_format<double>;

		static constexpr uint64_t maxExactDigits{ 19 };
		static constexpr uint64_t shortFractionDigits{ 2 };
		static constexpr uint64_t shortIntegerDigits{ 4 };
		static constexpr int64_t maxExponentDigits{ 4 };
		static constexpr int64_t maxExactPower{ 22 };
		static constexpr int64_t wordBytes{ sizeof(uint64_t) };

		JSONIFIER_NOINLINE static unrestrict_t<read_buffer_ptr> implOutline(double& value, read_buffer_ptr iter, read_buffer_ptr valueEnd) noexcept {
			return float_parser<double>::parseFloat(value, iter, valueEnd);
		}

		JSONIFIER_INLINE static uint64_t digitsToInteger(uint64_t digits) noexcept {
			static constexpr uint64_t pairMask{ 0x000000FF000000FF };
			static constexpr uint64_t highWeights{ 0x000F424000000064 };
			static constexpr uint64_t lowWeights{ 0x0000271000000001 };
			digits = (digits * 10) + (digits >> 8);
			return (((digits & pairMask) * highWeights) + (((digits >> 16) & pairMask) * lowWeights)) >> 32;
		}

		JSONIFIER_INLINE static void parseDigits(unrestrict_t<read_buffer_ptr>& iter, uint64_t& mantissa) noexcept {
			while (true) {
				const uint64_t word{ val_loader<uint64_t>::impl(iter) };
				const uint64_t digits{ word - 0x3030303030303030 };
				const uint64_t nonDigits{ ((word + 0x4646464646464646) | digits) & 0x8080808080808080 };
				if (nonDigits != 0) [[likely]] {
					const uint64_t digitCount{ static_cast<uint64_t>(std::countr_zero(nonDigits)) >> 3 };
					mantissa = mantissa * pow10Table[digitCount] + digitsToInteger((digits << (56 - digitCount * 8)) << 8);
					iter += digitCount;
					return;
				}
				mantissa = mantissa * 100000000 + digitsToInteger(digits);
				iter += wordBytes;
			}
		}

		template<uint64_t index> JSONIFIER_INLINE static void parseInteger(unrestrict_t<read_buffer_ptr>& iter, uint64_t& mantissa) noexcept {
			if (isDigit(*iter)) {
				if constexpr (index < shortIntegerDigits) {
					mantissa = mantissa * 10 + static_cast<uint64_t>(*iter - uint_c_v<'0'>);
					++iter;
					parseInteger<index + 1>(iter, mantissa);
				} else {
					parseDigits(iter, mantissa);
				}
			}
		}

		JSONIFIER_INLINE static bool parseExponent(unrestrict_t<read_buffer_ptr>& iter, int64_t& power) noexcept {
			++iter;
			const bool negative{ *iter == uint_c_v<'-'> };
			iter += negative || *iter == uint_c_v<'+'>;
			read_buffer_ptr const exponentStart{ iter };
			int64_t exponent{};
			while (isDigit(*iter) && iter - exponentStart < maxExponentDigits) {
				exponent = exponent * 10 + static_cast<int64_t>(*iter - uint_c_v<'0'>);
				++iter;
			}
			power += negative ? -exponent : exponent;
			return iter != exponentStart && !isDigit(*iter);
		}

		static constexpr int64_t tenthsLength{ 3 };

		JSONIFIER_INLINE static bool parseTenths(double& value, read_buffer_ptr valueStart) noexcept {
			const uint32_t digits{ (val_loader<uint32_t>::impl(valueStart) & 0xFFFFFF) ^ 0x302E30 };
			if ((((digits + 0x760076) | digits) & 0x80FF80) != 0) {
				return false;
			}
			value = tenths[static_cast<uint64_t>((digits & 0xFF) * 10 + (digits >> 16))];
			return true;
		}

		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(double& value, read_buffer_ptr valueStart, read_buffer_ptr valueEnd, read_buffer_ptr docEnd) noexcept {
			if (docEnd - valueEnd < wordBytes) [[unlikely]] {
				return implOutline(value, valueStart, valueEnd);
			}
			if constexpr (std::endian::native == std::endian::little) {
				if (valueEnd - valueStart == tenthsLength && parseTenths(value, valueStart)) {
					return valueEnd;
				}
			}
			const bool negative{ *valueStart == uint_c_v<'-'> };
			read_buffer_ptr const integerStart{ valueStart + negative };
			unrestrict_t<read_buffer_ptr> iter{ integerStart };
			uint64_t mantissa{};
			parseInteger<0>(iter, mantissa);
			uint64_t digitCount{ static_cast<uint64_t>(iter - integerStart) };
			if (digitCount == 0 || (digitCount > 1 && *integerStart == uint_c_v<'0'>)) [[unlikely]] {
				return nullptr;
			}
			uint64_t fractionDigits{};
			if (*iter == uint_c_v<'.'>) {
				++iter;
				read_buffer_ptr const fractionStart{ iter };
				parseInteger<shortIntegerDigits - shortFractionDigits>(iter, mantissa);
				fractionDigits = static_cast<uint64_t>(iter - fractionStart);
				if (fractionDigits == 0) [[unlikely]] {
					return nullptr;
				}
				digitCount += fractionDigits;
			}
			if (digitCount > maxExactDigits) [[unlikely]] {
				return implOutline(value, valueStart, valueEnd);
			}
			int64_t power{ -static_cast<int64_t>(fractionDigits) };
			if (iter != valueEnd && (*iter | 0x20) == uint_c_v<'e'>) {
				if (!parseExponent(iter, power)) [[unlikely]] {
					return implOutline(value, valueStart, valueEnd);
				}
			}
			if (mantissa <= format::maxMantissaFastPathValue && static_cast<uint64_t>(power + maxExactPower) <= static_cast<uint64_t>(maxExactPower * 2) &&
				rounds_to_nearest::roundsToNearest) [[likely]] {
				value = static_cast<double>(static_cast<int64_t>(mantissa));
				if (power < 0) {
					value /= format::exactPowerOfTen(-power);
				} else if (power > 0) {
					value *= format::exactPowerOfTen(power);
				}
				if (negative) {
					value = -value;
				}
				return iter;
			}
			if (power == 0 && static_cast<int64_t>(mantissa) >= 0 && rounds_to_nearest::roundsToNearest) [[likely]] {
				value = static_cast<double>(static_cast<int64_t>(mantissa));
				if (negative) {
					value = -value;
				}
				return iter;
			}
			const adjusted_mantissa am{ computeFloat<format>(power, mantissa) };
			if (am.power2 < 0 || am.power2 >= format::infinitePower) [[unlikely]] {
				return implOutline(value, valueStart, valueEnd);
			}
			toFloat(negative, am, value);
			return iter;
		}
	};

	template<integer_types value_type> struct tape_integer_parser {
		static constexpr uint64_t maxExactDigits{ 18 };
		static constexpr bool usesTapeDigits{ !(JSONIFIER_COMPILER_GCC && JSONIFIER_AVX512) };

		JSONIFIER_NOINLINE static unrestrict_t<read_buffer_ptr> implOutline(value_type& value, read_buffer_ptr iter, read_buffer_ptr valueEnd) noexcept {
			return integer_parser<value_type>::parseInt(value, iter, valueEnd);
		}

		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(value_type& value, read_buffer_ptr valueStart, read_buffer_ptr valueEnd, read_buffer_ptr docEnd) noexcept {
			if constexpr (!usesTapeDigits) {
				return integer_parser<value_type>::parseInt(value, valueStart, valueEnd);
			}
			if (docEnd - valueEnd < tape_double_parser::wordBytes) [[unlikely]] {
				return implOutline(value, valueStart, valueEnd);
			}
			const bool negative{ std::is_signed_v<value_type> && *valueStart == uint_c_v<'-'> };
			read_buffer_ptr const integerStart{ valueStart + negative };
			unrestrict_t<read_buffer_ptr> iter{ integerStart };
			uint64_t magnitude{};
			tape_double_parser::parseInteger<0>(iter, magnitude);
			const uint64_t digitCount{ static_cast<uint64_t>(iter - integerStart) };
			if (digitCount - 1 >= maxExactDigits || (iter != valueEnd && !validPostPrimitiveTable[static_cast<uint64_t>(*iter)]) ||
				(digitCount > 1 && *integerStart == uint_c_v<'0'>)) [[unlikely]] {
				return implOutline(value, valueStart, valueEnd);
			}
			value = static_cast<value_type>(negative ? 0 - magnitude : magnitude);
			return iter;
		}
	};

}
