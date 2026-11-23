/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/simd_digits.hpp
 */
#pragma once

// Modified from zmij, a double-to-string conversion algorithm based on Schubfach and xjb.
// Copyright (c) 2025 - present, Victor Zverovich
// Distributed under the MIT license (see LICENSE) or alternatively
// the Boost Software License, Version 1.0.
// https://github.com/vitaut/zmij/

#include <jsonifier-incl/core/config.hpp>
#include <jsonifier-incl/simd/simd_config.hpp>
#include <jsonifier-incl/simd/avx.hpp>
#include <jsonifier-incl/simd/bit_ops.hpp>

namespace jsonifier::internal {

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	inline constexpr bool isBigEndian{ true };
#else
	inline constexpr bool isBigEndian{ false };
#endif

	JSONIFIER_INLINE int32_t clz(uint64_t x) noexcept {
		return static_cast<int32_t>(simd::countlZero(x));
	}

	JSONIFIER_INLINE int32_t ctz(uint64_t x) noexcept {
		return static_cast<int32_t>(simd::countrZero(x));
	}

	struct uint128 {
		template<uint64_t shift> [[maybe_unused]] JSONIFIER_INLINE constexpr uint128 operator>>(integral_constant<shift>) const noexcept {
			if constexpr (shift == 32) {
				return { hi >> 32, (hi << 32) | (lo >> 32) };
			} else {
				static_assert(shift >= 64 && shift < 128);
				return { 0, hi >> (shift - 64) };
			}
		}

		[[maybe_unused]] JSONIFIER_INLINE explicit constexpr operator uint64_t() const noexcept {
			return lo;
		}

		uint64_t hi;
		uint64_t lo;
	};

#if JSONIFIER_USE_INT128
	using uint128_t = __uint128_t;
#else
	using uint128_t = uint128;
#endif

#if JSONIFIER_USE_INT128 && JSONIFIER_PLATFORM_MAC
	inline constexpr bool useUmul128Hi64{ true };
#else
	inline constexpr bool useUmul128Hi64{ false };
#endif

#if !JSONIFIER_USE_INT128
	JSONIFIER_INLINE constexpr uint128_t umul128Portable(uint64_t x, uint64_t y) noexcept {
		const uint64_t a{ x >> 32 };
		const uint64_t b{ static_cast<uint32_t>(x) };
		const uint64_t c{ y >> 32 };
		const uint64_t d{ static_cast<uint32_t>(y) };
		const uint64_t ac{ a * c };
		const uint64_t bc{ b * c };
		const uint64_t ad{ a * d };
		const uint64_t bd{ b * d };
		const uint64_t cs{ (bd >> 32) + static_cast<uint32_t>(ad) + static_cast<uint32_t>(bc) };
		return { ac + (ad >> 32) + (bc >> 32) + (cs >> 32), (cs << 32) + static_cast<uint32_t>(bd) };
	}
#endif

	JSONIFIER_INLINE constexpr int32_t computeDecExp(int32_t binExp, bool regular = true) noexcept {
		static constexpr int32_t log103Over4Sig{ 131'072 };
		static constexpr int32_t log102Sig = 315'653, log102Exp = 20;
		return (binExp * log102Sig - (regular ? 0 : log103Over4Sig)) >> log102Exp;
	}

	JSONIFIER_INLINE constexpr uint128_t umul128(uint64_t x, uint64_t y) noexcept {
#if JSONIFIER_USE_INT128
		return uint128_t(x) * y;
#else
		if !consteval {
	#if JSONIFIER_PLATFORM_WINDOWS && JSONIFIER_ARCH_X64
			uint64_t hi{ 0 };
			const uint64_t lo{ _umul128(x, y, &hi) };
			return { hi, lo };
	#elif JSONIFIER_PLATFORM_WINDOWS && JSONIFIER_ARCH_ARM64
			return { __umulh(x, y), x * y };
	#else
			return umul128Portable(x, y);
	#endif
		} else {
			return umul128Portable(x, y);
		}
#endif
	}

	JSONIFIER_INLINE uint128 umul192Hi128(uint64_t xHi, uint64_t xLo, uint64_t y) noexcept {
#if JSONIFIER_USE_INT128
		const uint128_t p{ umul128(xHi, y) };
		const uint64_t lo{ static_cast<uint64_t>(p) + static_cast<uint64_t>(umul128(xLo, y) >> 64) };
		return { static_cast<uint64_t>(p >> 64) + (lo < static_cast<uint64_t>(p) ? 1ULL : 0ULL), lo };
#else
		const uint128 p{ umul128(xHi, y) };
		const uint64_t lo{ p.lo + umul128(xLo, y).hi };
		return { p.hi + (lo < p.lo ? 1ULL : 0ULL), lo };
#endif
	}

	JSONIFIER_INLINE uint64_t umul128AddHi64(uint64_t x, uint64_t y, uint64_t c) noexcept {
#if JSONIFIER_USE_INT128
		return static_cast<uint64_t>((uint128_t(x) * y + c) >> 64);
#else
		const auto p{ umul128(x, y) };
		return p.hi + (p.lo + c < p.lo ? 1ULL : 0ULL);
#endif
	}

	JSONIFIER_INLINE constexpr uint64_t umul128Hi64(uint64_t x, uint64_t y) noexcept {
#if JSONIFIER_USE_INT128
		return static_cast<uint64_t>(umul128(x, y) >> 64);
#else
		return umul128(x, y).hi;
#endif
	}

	JSONIFIER_INLINE uint64_t div10(uint64_t x) noexcept {
		return x / 10ULL;
	}

	JSONIFIER_INLINE uint64_t div100Million(uint64_t x) noexcept {
		return x / 100000000ULL;
	}

	inline constexpr int32_t div10kExp{ 40 };
	inline constexpr uint32_t div10kSig{ static_cast<uint32_t>((1ULL << div10kExp) / 10000ULL + 1ULL) };
	inline constexpr uint32_t neg10k{ static_cast<uint32_t>((1ULL << 32) - 10000ULL) };
	inline constexpr int32_t div100Exp{ 19 };
	inline constexpr uint32_t div100Sig{ (1U << div100Exp) / 100U + 1U };
	inline constexpr uint32_t neg100{ (1U << 16) - 100U };
	inline constexpr int32_t div10Exp{ 10 };
	inline constexpr uint32_t div10Sig{ (1U << div10Exp) / 10U + 1U };
	inline constexpr uint32_t neg10{ (1U << 8) - 10U };

	inline constexpr uint64_t zeros{ 0x0101010101010101ULL * static_cast<uint64_t>('0') };

	consteval uint64_t pack8(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f, uint8_t g, uint8_t h) noexcept {
		return (uint64_t(h) << 56) | (uint64_t(g) << 48) | (uint64_t(f) << 40) | (uint64_t(e) << 32) | (uint64_t(d) << 24) | (uint64_t(c) << 16) | (uint64_t(b) << 8) | uint64_t(a);
	}

	[[maybe_unused]] JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> writeIf(write_buffer_ptr buffer, uint32_t digit, bool condition) noexcept {
		*buffer = static_cast<uint8_t>(static_cast<uint32_t>('0') + digit);
		return buffer + (condition ? 1 : 0);
	}

	consteval uint128 splat64(uint64_t x) noexcept {
		return { x, x };
	}

	consteval uint128 splat32(uint32_t x) noexcept {
		return splat64((static_cast<uint64_t>(x) << 32) | static_cast<uint64_t>(x));
	}

	consteval uint128 splat16(uint16_t x) noexcept {
		return splat32((static_cast<uint32_t>(x) << 16) | static_cast<uint32_t>(x));
	}

	struct alignas(simdBytesPerRegister) bcd_data {
#if JSONIFIER_NEON || JSONIFIER_SVE2
		static constexpr int32_t neg10k{ 0x10000 - 10000 };

		using int32x4 = std::conditional_t<JSONIFIER_COMPILER_MSVC, int32_t[4], int32x4_t>;
		using int16x8 = std::conditional_t<JSONIFIER_COMPILER_MSVC, int16_t[8], int16x8_t>;

		static constexpr uint64_t mulConst{ 0xabcc77118461cefdULL };
		static constexpr uint64_t hundredMillion{ 100000000ULL };
		static constexpr int32x4 multipliers32{ static_cast<int32_t>(div10kSig), neg10k, static_cast<int32_t>(div100Sig << 12), static_cast<int32_t>(neg100) };
		static constexpr int16x8 multipliers16{ 0xce0, static_cast<int16_t>(neg10) };
#elif JSONIFIER_ANY_AVX
		static constexpr uint128 div100{ splat32(div100Sig) };
		static constexpr uint128 div10{ splat16(static_cast<uint16_t>(((1U << 16) / 10U) + 1U)) };
		static constexpr uint128 neg100{ splat32(jsonifier::internal::neg100) };
		static constexpr uint128 neg10{ splat16(static_cast<uint16_t>((1U << 8) - 10U)) };
		static constexpr uint128 bswap{ uint128{ pack8(15, 14, 13, 12, 11, 10, 9, 8), pack8(7, 6, 5, 4, 3, 2, 1, 0) } };
		static constexpr uint128 div10k{ splat64(div10kSig) };
		static constexpr uint128 neg10k{ splat64(jsonifier::internal::neg10k) };
		static constexpr uint128 zeros{ splat64(jsonifier::internal::zeros) };
#endif
	};
	alignas(simdBytesPerRegister) inline constexpr bcd_data bcdData{};

#if JSONIFIER_NEON || JSONIFIER_SVE2

	JSONIFIER_INLINE uint8x16_t toBcd4x4(int32x4_t efghAbcdMnopIjkl) noexcept {
		JSONIFIER_ASM(("" : "+w"(efghAbcdMnopIjkl)));

		int32x4_t efAbMnIj{ vqdmulhq_n_s32(efghAbcdMnopIjkl, bcdData.multipliers32[2]) };
		int16x8_t ghEfCdAbOpMnKlIj{ vreinterpretq_s16_s32(vmlaq_n_s32(efghAbcdMnopIjkl, efAbMnIj, bcdData.multipliers32[3])) };
		int16x8_t high10s{ vqdmulhq_n_s16(ghEfCdAbOpMnKlIj, bcdData.multipliers16[0]) };
		return vreinterpretq_u8_s16(vmlaq_n_s16(ghEfCdAbOpMnKlIj, high10s, bcdData.multipliers16[1]));
	}

	JSONIFIER_INLINE uint8x16_t toUnshuffledDigits(uint64_t value) noexcept {
		uint64_t hundredMillion{ bcdData.hundredMillion };

		JSONIFIER_ASM(("" : "+r"(hundredMillion)));

		uint64_t abcdefgh{ static_cast<uint64_t>(umul128(value, bcdData.mulConst) >> 90) };
		uint64_t ijklmnop{ value - abcdefgh * hundredMillion };

		uint64x1_t ijklmnopAbcdefgh64{ (ijklmnop << 32) | abcdefgh };
		int32x2_t abcdefghIjklmnop{ vreinterpret_s32_u64(ijklmnopAbcdefgh64) };

		int32x2_t abcdIjkl{ vreinterpret_s32_u32(vshr_n_u32(vreinterpret_u32_s32(vqdmulh_n_s32(abcdefghIjklmnop, bcdData.multipliers32[0])), 9U)) };
		int32x2_t efghAbcdMnopIjkl32{ vmla_n_s32(abcdefghIjklmnop, abcdIjkl, bcdData.multipliers32[1]) };

		int32x4_t efghAbcdMnopIjkl{ vreinterpretq_s32_u32(vshll_n_u16(vreinterpret_u16_s32(efghAbcdMnopIjkl32), 0U)) };
		return toBcd4x4(efghAbcdMnopIjkl);
	}

#elif JSONIFIER_ANY_AVX

	JSONIFIER_INLINE __m128i toBcd4x4(__m128i y) noexcept {
		const __m128i div100Local{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.div100) };
		const __m128i div10Local{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.div10) };
		const __m128i neg100Local{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.neg100) };
		const __m128i neg10Local{ simd::gatherValues<jsonifier_simd_int_128>(&bcdData.neg10) };

		__m128i z{ _mm_add_epi64(y, _mm_mullo_epi32(neg100Local, _mm_srli_epi32(_mm_mulhi_epu16(y, div100Local), 3))) };
		return _mm_add_epi16(z, _mm_mullo_epi16(neg10Local, _mm_mulhi_epu16(z, div10Local)));
	}

#endif

}
