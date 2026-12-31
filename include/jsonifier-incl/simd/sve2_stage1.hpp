/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/simd/sve2_stage1.hpp
 */
// Sampled from Dr. Lemire's library, simdjson: https://github.com/simdjson/simdjson
#pragma once

#include <jsonifier-incl/simd/neon.hpp>

namespace jsonifier::internal::simd {

#if JSONIFIER_SVE2

	struct sve2_classifier {
		static constexpr uint8x16_t bitMask{ 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 };
		static constexpr uint8x16_t opChars{ ',', ':', '[', ']', '{', '}', ',', ':', '[', ']', '{', '}', ',', ':', '[', ']' };
		static constexpr uint8x16_t whitespaceChars{ ' ', '\t', '\n', '\r', ' ', '\t', '\n', '\r', ' ', '\t', '\n', '\r', ' ', '\t', '\n', '\r' };
		static constexpr uint8x16_t separatorChars{ ',', ':', '[', ']', '{', '}', ' ', '\t', '\n', '\r', ',', ':', '[', ']', '{', '}' };

		JSONIFIER_INLINE static uint8x16_t matchBits(const uint8x16_t values, const uint8x16_t chars) noexcept {
			const svbool_t matched = svmatch_u8(svptrue_b8(), svset_neonq_u8(svundef_u8(), values), svset_neonq_u8(svundef_u8(), chars));
			return svget_neonq_u8(svsel_u8(matched, svset_neonq_u8(svundef_u8(), bitMask), svdup_n_u8(0)));
		}

		JSONIFIER_INLINE static uint8x16_t outsideWhitespace(const uint8x16_t bits, const uint8x16_t values) noexcept {
			return vandq_u8(bits, vcgtq_u8(values, vdupq_n_u8(0x20)));
		}

		JSONIFIER_INLINE static uint8x16_t collapse(const uint8x16_t bits0, const uint8x16_t bits1, const uint8x16_t bits2, const uint8x16_t bits3) noexcept {
			return vpaddq_u8(vpaddq_u8(bits0, bits1), vpaddq_u8(bits2, bits3));
		}

		JSONIFIER_INLINE static uint64_t matchBlock(const simd_array_t in01, const uint8x16_t chars) noexcept {
			const uint8x16_t bits{ collapse(matchBits(in01.template get<0>(), chars), matchBits(in01.template get<1>(), chars), matchBits(in01.template get<2>(), chars),
				matchBits(in01.template get<3>(), chars)) };
			return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(bits, bits)), 0);
		}
	};

	struct op_collector {
		JSONIFIER_INLINE static uint64_t impl(const simd_array_t in01, const jsonifier_simd_int_t, const jsonifier_simd_int_t) noexcept {
			return sve2_classifier::matchBlock(in01, sve2_classifier::opChars);
		}
	};

	struct ws_collector {
		JSONIFIER_INLINE static uint64_t impl(const simd_array_t in01, const jsonifier_simd_int_t) noexcept {
			return sve2_classifier::matchBlock(in01, sve2_classifier::whitespaceChars);
		}
	};

	struct ws_op_collector {
		JSONIFIER_INLINE static uint64x2_t impl(const simd_array_t in01, const jsonifier_simd_int_t, const jsonifier_simd_int_t, const jsonifier_simd_int_t) noexcept {
			const uint8x16_t d0{ in01.template get<0>() };
			const uint8x16_t d1{ in01.template get<1>() };
			const uint8x16_t d2{ in01.template get<2>() };
			const uint8x16_t d3{ in01.template get<3>() };
			const uint8x16_t separators0{ sve2_classifier::matchBits(d0, sve2_classifier::separatorChars) };
			const uint8x16_t separators1{ sve2_classifier::matchBits(d1, sve2_classifier::separatorChars) };
			const uint8x16_t separators2{ sve2_classifier::matchBits(d2, sve2_classifier::separatorChars) };
			const uint8x16_t separators3{ sve2_classifier::matchBits(d3, sve2_classifier::separatorChars) };
			const uint8x16_t separatorBits{ sve2_classifier::collapse(separators0, separators1, separators2, separators3) };
			const uint8x16_t opBits{ sve2_classifier::collapse(sve2_classifier::outsideWhitespace(separators0, d0), sve2_classifier::outsideWhitespace(separators1, d1),
				sve2_classifier::outsideWhitespace(separators2, d2), sve2_classifier::outsideWhitespace(separators3, d3)) };
			return vreinterpretq_u64_u8(vpaddq_u8(separatorBits, opBits));
		}
	};

#endif

}
