/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/validation_scanner.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/simd.hpp>
#include <jsonifier-incl/simd/utf8_validation.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

#if JSONIFIER_AVX2 && JSONIFIER_BMI2

	template<uint64_t size> consteval array<uint8_t, size> generateEscapeLowNibbles() noexcept {
		constexpr uint8_t values[]{ 0, 0, 13, 0, 8, 8, 4, 0, 0, 0, 0, 0, 2, 0, 4, 1 };
		array<uint8_t, size> returnValues{};
		for (uint64_t x{ 0 }; x < size; ++x) {
			returnValues[x] = values[x % 16];
		}
		return returnValues;
	}

	template<uint64_t size> consteval array<uint8_t, size> generateEscapeHighNibbles() noexcept {
		constexpr uint8_t values[]{ 0, 0, 1, 0, 0, 2, 4, 8, 0, 0, 0, 0, 0, 0, 0, 0 };
		array<uint8_t, size> returnValues{};
		for (uint64_t x{ 0 }; x < size; ++x) {
			returnValues[x] = values[x % 16];
		}
		return returnValues;
	}

	template<uint64_t size> alignas(simdBytesPerRegister) inline constexpr array<uint8_t, size> escapeLowNibbles{ generateEscapeLowNibbles<size>() };
	template<uint64_t size> alignas(simdBytesPerRegister) inline constexpr array<uint8_t, size> escapeHighNibbles{ generateEscapeHighNibbles<size>() };

	struct invalid_escape_op {
		JSONIFIER_INLINE static jsonifier_simd_int_t impl(const jsonifier_simd_int_t value) noexcept {
			const jsonifier_simd_int_t nibbleMask{ simd::setValues<jsonifier_simd_int_t, 0x0Fu>() };
			const jsonifier_simd_int_t low{ simd::opShuffle(simd::gatherValues<jsonifier_simd_int_t>(escapeLowNibbles<simdBytesPerRegister>.data()),
				simd::opAnd(value, nibbleMask)) };
			const jsonifier_simd_int_t high{ simd::opShuffle(simd::gatherValues<jsonifier_simd_int_t>(escapeHighNibbles<simdBytesPerRegister>.data()),
				simd::opAnd(simd::opSrLi<4>(value), nibbleMask)) };
			return simd::opAnd(low, high);
		}
	};

	template<uint8_t flip, uint8_t highest> struct above_range_op {
		JSONIFIER_INLINE static jsonifier_simd_int_t impl(const jsonifier_simd_int_t value) noexcept {
			return simd::opSubs(simd::opXor(value, simd::setValues<jsonifier_simd_int_t, flip>()), simd::setValues<jsonifier_simd_int_t, highest>());
		}
	};

	struct fold_case_op {
		JSONIFIER_INLINE static jsonifier_simd_int_t impl(const jsonifier_simd_int_t value) noexcept {
			return simd::opOr(value, simd::setValues<jsonifier_simd_int_t, 0x20u>());
		}
	};

	template<typename operation, typename integer_sequence> struct block_mapper;

	template<typename operation, uint64_t... indices> struct block_mapper<operation, integer_sequence<indices...>> {
		JSONIFIER_INLINE static simd_array_t impl(const simd_array_t values) noexcept {
			simd_array_t returnValues;
			(returnValues.template set<indices>(operation::impl(values.template get<indices>())), ...);
			return returnValues;
		}
	};

	template<typename operation> using block_map = block_mapper<operation, make_integer_sequence<simdRegistersPerBlock>>;

	template<uint8_t value> JSONIFIER_INLINE uint64_t blockEquals(const simd_array_t values) noexcept {
		return simd::cmp_eq_op::impl(values, simd::setValues<jsonifier_simd_int_t, value>());
	}

	struct control_finder {
		JSONIFIER_INLINE static bool anyControls([[maybe_unused]] const simd_array_t values) noexcept {
	#if JSONIFIER_AVX512
			return true;
	#else
			const __m256i lowest{ _mm256_min_epu8(values.template get<0>(), values.template get<1>()) };
			return _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_min_epu8(lowest, _mm256_set1_epi8(0x1F)), lowest)) != 0;
	#endif
		}
	};

	struct token_masks {
		JSONIFIER_INLINE token_masks half(uint64_t keep) const noexcept {
			return { structurals & keep, quotes, commas, colons, closes, opens };
		}

		uint64_t structurals;
		uint64_t quotes;
		uint64_t commas;
		uint64_t colons;
		uint64_t closes;
		uint64_t opens;
	};

	struct token_history {
		JSONIFIER_INLINE uint64_t next(uint64_t tokens, uint64_t count) noexcept {
			const uint64_t returnValue{ (tokens << 2) | carry };
			carry = (returnValue >> count) & 3;
			return returnValue;
		}

		uint64_t carry{};
	};

	struct token_validator {
		static constexpr uint64_t maxDepth{ parse_options{}.maxDepth };
		static constexpr uint64_t deepestStart{ maxDepth - 64 };
		static constexpr uint64_t maxTokens{ 62 };

		static_assert(maxDepth > 64);

		JSONIFIER_INLINE token_validator() noexcept {
		}

		JSONIFIER_INLINE bool impl(const token_masks& masks, const simd_array_t values, const simd_array_t folded) noexcept {
			const uint64_t count{ simd::popcount(masks.structurals) };
			if (count > maxTokens) [[unlikely]] {
				return implTokens(masks.half(0x00000000FFFFFFFFull), 32, values, folded) && implTokens(masks.half(0xFFFFFFFF00000000ull), count - 32, values, folded);
			}
			return implTokens(masks, count, values, folded);
		}

		JSONIFIER_INLINE bool finished() const noexcept {
			return done;
		}

	  protected:
		JSONIFIER_INLINE bool implTokens(const token_masks& masks, uint64_t count, const simd_array_t values, const simd_array_t folded) noexcept {
			if (count == 0) {
				return true;
			}
			const uint64_t quotes{ _pext_u64(masks.quotes, masks.structurals) };
			const uint64_t commas{ _pext_u64(masks.commas, masks.structurals) };
			const uint64_t colons{ _pext_u64(masks.colons, masks.structurals) };
			uint64_t objects{ kind };
			uint64_t opens{};
			uint64_t closes{};
			uint64_t objectOpens{};
			if (((masks.opens | masks.closes) & masks.structurals) != 0) {
				opens  = _pext_u64(masks.opens, masks.structurals);
				closes = _pext_u64(masks.closes, masks.structurals);
				const uint64_t braces{ _pext_u64(simd::cmp_eq_op::impl(values, folded), masks.structurals) };
				objectOpens = opens & braces;
				if (depth == 0 && (done || (opens & 1) == 0)) [[unlikely]] {
					return false;
				}
				if (!matchBrackets(opens, opens | closes, braces, count, objects)) [[unlikely]] {
					return false;
				}
			} else if (depth == 0) [[unlikely]] {
				return false;
			}
			const uint64_t keyOwners{ objectOpens | (commas & objects) };
			const uint64_t quoteHistory{ quoteTokens.next(quotes, count) };
			const uint64_t ownerHistory{ ownerTokens.next(keyOwners, count) };
			const uint64_t separatorHistory{ separatorTokens.next(commas | colons, count) };
			const uint64_t openHistory{ openTokens.next(opens, count) };
			const uint64_t afterSeparator{ separatorHistory >> 1 };
			const uint64_t valueExpected{ afterSeparator | (openHistory >> 1) };
			const uint64_t used{ (1ull << count) - 1 };
			const uint64_t valueTokens{ used & ~(commas | colons | closes) };
			const uint64_t wrongColons{ (colons ^ ((quoteHistory >> 1) & ownerHistory)) & used };
			const uint64_t wrongValues{ valueTokens & ~(valueExpected & (quotes | ~(ownerHistory >> 1))) };
			return (wrongColons | wrongValues | (commas & valueExpected) | (closes & afterSeparator)) == 0;
		}

		JSONIFIER_INLINE bool matchBrackets(uint64_t opens, uint64_t brackets, uint64_t braces, uint64_t count, uint64_t& __restrict objects) noexcept {
			uint64_t depthLocal{ depth };
			uint64_t kindLocal{ kind };
			uint64_t mismatches{};
			do {
				const uint64_t index{ simd::countrZeroUnsafe(brackets) };
				const uint64_t bracketKind{ 0ull - ((braces >> index) & 1) };
				uint64_t newKind;
				if (((opens >> index) & 1) != 0) {
					kinds[depthLocal++] = static_cast<uint8_t>(kindLocal);
					newKind				= bracketKind;
				} else {
					mismatches |= kindLocal ^ bracketKind;
					newKind = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(kinds[--depthLocal])));
					if (depthLocal == 0) [[unlikely]] {
						done  = true;
						depth = 0;
						return mismatches == 0 && index + 1 == count;
					}
				}
				objects ^= (kindLocal ^ newKind) & (~0ull << index);
				kindLocal = newKind;
				brackets  = simd::blsr(brackets);
			} while (brackets != 0);
			depth = depthLocal;
			kind  = kindLocal;
			return mismatches == 0 && depthLocal <= deepestStart;
		}

		uint8_t kinds[maxDepth];
		token_history separatorTokens{};
		token_history quoteTokens{};
		token_history ownerTokens{};
		token_history openTokens{ 2 };
		uint64_t depth{};
		uint64_t kind{};
		bool done{};
	};

	struct shifted_mask {
		JSONIFIER_INLINE uint64_t next(uint64_t mask) noexcept {
			const uint64_t returnValue{ (mask << 1) | carry };
			carry = mask >> 63;
			return returnValue;
		}

		uint64_t carry{};
	};

	struct digit_run {
		JSONIFIER_INLINE uint64_t next(uint64_t starts, uint64_t digits) noexcept {
			const uint64_t entering{ carry };
			const uint64_t sum{ digits + ((starts | entering) & digits) };
			carry = static_cast<uint64_t>(sum < digits);
			return (sum | entering) & ~digits;
		}

		uint64_t carry{};
	};

	struct scalar_validator {
		static constexpr uint32_t trueWord{ 0x65757274u };
		static constexpr uint32_t nullWord{ 0x6C6C756Eu };
		static constexpr uint64_t falseWord{ 0x00000065736C6166ull };

		JSONIFIER_INLINE bool impl(read_buffer_ptr blockPtr, const simd_array_t values, const simd_array_t folded, uint64_t scalars, uint64_t starts) noexcept {
			const uint64_t digitMask{ blockEquals<0>(block_map<above_range_op<0x30u, 9>>::impl(values)) };
			const uint64_t minusMask{ blockEquals<uint_c_v<'-'>>(values) };
			uint64_t literals{ literalCarry };
			literalCarry = 0;
			uint64_t failures{};
			for (uint64_t literalStarts{ starts & ~(digitMask | minusMask) }; literalStarts != 0; literalStarts = simd::blsr(literalStarts)) {
				const uint64_t index{ simd::countrZeroUnsafe(literalStarts) };
				const uint64_t word{ val_loader<uint64_t>::impl(blockPtr + index) };
				const bool isFalse{ (word & 0x000000FFFFFFFFFFull) == falseWord };
				const bool isShort{ static_cast<uint32_t>(word) == trueWord || static_cast<uint32_t>(word) == nullWord };
				if (!(isFalse || isShort)) [[unlikely]] {
					return false;
				}
				const uint64_t literal{ isFalse ? 0x1Full : 0x0Full };
				literals |= literal << index;
				literalCarry |= (literal >> 1) >> (63 - index);
			}
			const uint64_t numbers{ scalars & ~literals };
			failures |= literalEnds.next(literals) & numbers;
			const uint64_t digits{ digitMask & numbers };
			const uint64_t zeroDigits{ blockEquals<uint_c_v<'0'>>(values) & numbers };
			if (digits == numbers && !midExponent() && !midFraction()) {
				failures |= afterLeadingZeros.next(zeroDigits & starts) & digits;
				static_cast<void>(afterDigits.next(digits));
				return failures == 0;
			}
			const uint64_t dots{ blockEquals<uint_c_v<'.'>>(values) & numbers };
			if ((digits | dots) == numbers && !midExponent()) {
				const uint64_t afterPoint{ afterDots.next(dots) };
				failures |= afterLeadingZeros.next(zeroDigits & starts) & digits;
				failures |= dots & ~afterDigits.next(digits);
				failures |= afterPoint & ~digits;
				failures |= fractions.next(afterPoint, digits) & dots;
				return failures == 0;
			}
			const uint64_t minuses{ minusMask & numbers };
			const uint64_t pluses{ blockEquals<uint_c_v<'+'>>(values) & numbers };
			const uint64_t exponents{ blockEquals<uint_c_v<'e'>>(folded) & numbers };
			const uint64_t numberStarts{ starts & numbers };
			const uint64_t signs{ minuses | pluses };
			const uint64_t afterDigit{ afterDigits.next(digits) };
			const uint64_t afterDot{ afterDots.next(dots) };
			const uint64_t afterExponent{ afterExponents.next(exponents) };
			const uint64_t afterSign{ afterSigns.next(signs) };
			const uint64_t afterExponentSign{ afterExponentSigns.next(signs & afterExponent) };
			const uint64_t afterStartMinus{ afterStartMinuses.next(minuses & numberStarts) };
			failures |= numbers & ~(digits | signs | dots | exponents);
			failures |= (afterDot | afterSign) & ~digits;
			failures |= afterExponent & ~(digits | signs);
			failures |= (dots | exponents) & ~afterDigit;
			failures |= numberStarts & ~(digits | minuses);
			failures |= pluses & ~afterExponent;
			failures |= minuses & ~(afterExponent | numberStarts);
			failures |= afterLeadingZeros.next(zeroDigits & (numberStarts | afterStartMinus)) & digits;
			failures |= fractions.next(afterDot, digits) & dots;
			failures |= exponentDigits.next(afterExponent | afterExponentSign, digits) & (dots | exponents);
			return failures == 0;
		}

	  protected:
		JSONIFIER_INLINE bool midExponent() const noexcept {
			return (afterExponentSigns.carry | afterStartMinuses.carry | afterExponents.carry | exponentDigits.carry | afterSigns.carry) != 0;
		}

		JSONIFIER_INLINE bool midFraction() const noexcept {
			return (afterDots.carry | fractions.carry) != 0;
		}

		shifted_mask afterExponentSigns{};
		shifted_mask afterStartMinuses{};
		shifted_mask afterLeadingZeros{};
		shifted_mask afterExponents{};
		digit_run exponentDigits{};
		shifted_mask afterDigits{};
		shifted_mask literalEnds{};
		shifted_mask afterSigns{};
		shifted_mask afterDots{};
		uint64_t literalCarry{};
		digit_run fractions{};
	};

	struct escape_validator {
		JSONIFIER_INLINE bool pending() const noexcept {
			return (hexCarry | lowSurrogateCarry) != 0;
		}

		JSONIFIER_INLINE bool impl(read_buffer_ptr blockPtr, const simd_array_t values, const simd_array_t folded, uint64_t escaped) noexcept {
			if ((blockEquals<0>(block_map<invalid_escape_op>::impl(values)) & escaped) != 0) [[unlikely]] {
				return false;
			}
			const uint64_t unicodes{ blockEquals<uint_c_v<'u'>>(values) & escaped };
			if ((unicodes | hexCarry | lowSurrogateCarry) == 0) {
				return true;
			}
			const uint64_t hexNeeded{ (unicodes << 1) | (unicodes << 2) | (unicodes << 3) | (unicodes << 4) | hexCarry };
			hexCarry = (unicodes >> 63) | (unicodes >> 62) | (unicodes >> 61) | (unicodes >> 60);
			const uint64_t digits{ blockEquals<0>(block_map<above_range_op<0x30u, 9>>::impl(values)) };
			const uint64_t letters{ blockEquals<0>(block_map<above_range_op<0x60u, 6>>::impl(folded)) & ~blockEquals<0x60u>(folded) };
			if ((hexNeeded & ~(digits | letters)) != 0) [[unlikely]] {
				return false;
			}
			uint64_t lowSurrogates{};
			uint64_t highSurrogates{};
			for (uint64_t remaining{ unicodes }; remaining != 0; remaining = simd::blsr(remaining)) {
				const uint64_t index{ simd::countrZeroUnsafe(remaining) };
				if ((blockPtr[index + 1] | 0x20u) == uint_c_v<'d'>) [[unlikely]] {
					const uint8_t second{ blockPtr[index + 2] };
					if (second >= uint_c_v<'8'>) {
						const bool isLow{ (second | 0x20u) >= uint_c_v<'c'> };
						lowSurrogates |= static_cast<uint64_t>(isLow) << index;
						highSurrogates |= static_cast<uint64_t>(!isLow) << index;
					}
				}
			}
			const uint64_t expected{ (highSurrogates << 6) | lowSurrogateCarry };
			lowSurrogateCarry = highSurrogates >> 58;
			return lowSurrogates == expected;
		}

	  protected:
		uint64_t lowSurrogateCarry{};
		uint64_t hexCarry{};
	};

	struct validation_scanner {
		static constexpr uint64_t lookAhead{ 8 };

		validation_scanner& operator=(const validation_scanner&) = delete;
		validation_scanner(const validation_scanner&)			 = delete;
		validation_scanner& operator=(validation_scanner&&)		 = delete;
		validation_scanner(validation_scanner&&)				 = delete;

		inline static bool impl(read_buffer_ptr rootIter, uint64_t length) noexcept {
			JSONIFIER_INDETERMINATE validation_scanner scanner{};
			uint64_t index{};
			for (; length - index >= simdBytesPerBlock + lookAhead; index += simdBytesPerBlock) {
				if (!scanner.processBlock(rootIter + index)) [[unlikely]] {
					return false;
				}
			}
			const uint64_t remaining{ length - index };
			JSONIFIER_INDETERMINATE alignas(simdBytesPerRegister) uint8_t tail[simdBytesPerBlock * 2 + lookAhead * 2];
			tail_block_builder::template impl<simdBytesPerBlock * 2>(+tail, rootIter + index, remaining);
			return scanner.processBlock(+tail) && (remaining < simdBytesPerBlock || scanner.processBlock(tail + simdBytesPerBlock)) && scanner.finish();
		}

	  protected:
		JSONIFIER_INLINE validation_scanner() noexcept {
			utf8.reset();
		}

		JSONIFIER_INLINE bool finish() noexcept {
			return tokens.finished() && rope.prevOutsideString == ~0ull && !utf8.errors();
		}

		JSONIFIER_INLINE bool processBlock(read_buffer_ptr blockPtr) noexcept {
			const simd_array_t values{ chunk_loader<make_integer_sequence<simdRegistersPerBlock>>::impl(blockPtr) };
			const simd_array_t folded{ block_map<fold_case_op>::impl(values) };
			rope.template next<false>(values, simd::setValues<jsonifier_simd_int_t, uint_c_v<'\\'>>(), simd::setValues<jsonifier_simd_int_t, uint_c_v<'"'>>());
			utf8.checkStepImpl(blockPtr);
			if ((rope.escaped != 0 || escapes.pending()) && !escapes.impl(blockPtr, values, folded, rope.escaped)) [[unlikely]] {
				return false;
			}
			const uint64_t outside{ rope.outsideString };
			if (control_finder::anyControls(values) && (blockEquals<0>(block_map<above_range_op<0, 0x1Fu>>::impl(values)) & ~outside) != 0) [[unlikely]] {
				return false;
			}
			token_masks masks;
			masks.quotes = rope.quotes & ~outside;
			masks.commas = blockEquals<uint_c_v<','>>(values);
			masks.colons = blockEquals<uint_c_v<':'>>(values);
			masks.opens	 = blockEquals<uint_c_v<'{'>>(folded);
			masks.closes = blockEquals<uint_c_v<'}'>>(folded);
			const uint64_t operators{ masks.commas | masks.colons | masks.opens | masks.closes };
			const uint64_t whitespace{ simd::ws_collector::impl(values, simd::gatherValues<jsonifier_simd_int_t>(simd::whitespaceArray<simdBytesPerRegister>.data())) };
			const uint64_t scalars{ outside & ~(rope.quotes | operators | whitespace) };
			const uint64_t scalarPending{ afterScalars.carry };
			const uint64_t starts{ scalars & ~afterScalars.next(scalars) };
			masks.structurals = (operators & outside) | masks.quotes | starts;
			if ((scalars | scalarPending) != 0 && !numbers.impl(blockPtr, values, folded, scalars, starts)) [[unlikely]] {
				return false;
			}
			return tokens.impl(masks, values, folded);
		}

		simd::rope_detector<rope_block> rope{};
		utf8_checker utf8{};
		token_validator tokens{};
		scalar_validator numbers{};
		escape_validator escapes{};
		shifted_mask afterScalars{};
	};

#else

	struct validation_scanner {
		JSONIFIER_INLINE static bool impl(read_buffer_ptr, uint64_t) noexcept {
			return false;
		}
	};

#endif

}
