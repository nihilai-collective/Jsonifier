/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/serializing/minifier.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/compare.hpp>
#include <jsonifier-incl/utilities/simd.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	consteval array<json_structural_types, 256ULL> genJsonTypes() noexcept {
		array<json_structural_types, 256ULL> returnValues{};
		using enum json_structural_types;
		returnValues[uint_c_v<'"'>] = string;
		returnValues[uint_c_v<','>] = comma;
		returnValues[uint_c_v<'0'>] = number;
		returnValues[uint_c_v<'1'>] = number;
		returnValues[uint_c_v<'2'>] = number;
		returnValues[uint_c_v<'3'>] = number;
		returnValues[uint_c_v<'4'>] = number;
		returnValues[uint_c_v<'5'>] = number;
		returnValues[uint_c_v<'6'>] = number;
		returnValues[uint_c_v<'7'>] = number;
		returnValues[uint_c_v<'8'>] = number;
		returnValues[uint_c_v<'9'>] = number;
		returnValues[uint_c_v<'-'>] = number;
		returnValues[uint_c_v<':'>] = colon;
		returnValues[uint_c_v<'['>] = array_start;
		returnValues[uint_c_v<']'>] = array_end;
		returnValues[uint_c_v<'n'>] = null;
		returnValues[uint_c_v<'t'>] = boolean;
		returnValues[uint_c_v<'f'>] = boolean;
		returnValues[uint_c_v<'{'>] = object_start;
		returnValues[uint_c_v<'}'>] = object_end;
		return returnValues;
	}

	alignas(64) inline constexpr auto jsonTypesRaw{ genJsonTypes() };

	inline constexpr const json_structural_types* __restrict jsonTypes{ jsonTypesRaw.data() };

	template<typename> struct register_compressor;

	template<uint64_t... indices> struct register_compressor<integer_sequence<indices...>> {
		template<uint64_t index> JSONIFIER_INLINE static void impl(uint64_t& written, const simd_array_t block, const uint64_t keep, write_buffer_ptr out) noexcept {
			written += simd::opCompressStore(block.template get<index + 1>(), keep >> (simdBytesPerRegister * (index + 1)), out + written);
		}

		JSONIFIER_INLINE static uint64_t impl(const simd_array_t block, const uint64_t keep, write_buffer_ptr out) noexcept {
			uint64_t written{ simd::opCompressStore(block.template get<0>(), keep, out) };
			(impl<indices>(written, block, keep, out), ...);
			return written;
		}
	};

	struct minify_registers {
		const jsonifier_simd_int_t whitespaceTable{ simd::gatherValues<jsonifier_simd_int_t>(simd::whitespaceArray<simdBytesPerRegister>.data()) };
		const jsonifier_simd_int_t quoteRegister{ simd::setValues<jsonifier_simd_int_t, '"'>() };
		const jsonifier_simd_int_t bsRegister{ simd::setValues<jsonifier_simd_int_t, '\\'>() };
#if JSONIFIER_CLMUL || JSONIFIER_SVE2
		const simd::prefix_xor_op::ones_type prefixXorOnes{ simd::prefix_xor_op::ones() };
#endif
	};

	struct block_minifier : public simd::rope_detector<rope_block> {
		using rope_type = simd::rope_detector<rope_block>;
		JSONIFIER_INLINE static simd_array_t loadBlock(read_buffer_ptr blockPtr) noexcept {
			simd_array_t block;
			block.template set<0>(simd::gatherValuesU<jsonifier_simd_int_t>(blockPtr));
			if constexpr (simdRegistersPerBlock > 1) {
				block.template set<1>(simd::gatherValuesU<jsonifier_simd_int_t>(blockPtr + simdBytesPerRegister));
				if constexpr (simdRegistersPerBlock > 2) {
					block.template set<2>(simd::gatherValuesU<jsonifier_simd_int_t>(blockPtr + simdBytesPerRegister * 2));
					block.template set<3>(simd::gatherValuesU<jsonifier_simd_int_t>(blockPtr + simdBytesPerRegister * 3));
				}
			}
			return block;
		}

		JSONIFIER_INLINE static void storeBlock(const simd_array_t block, write_buffer_ptr out) noexcept {
			simd::storeU(block.template get<0>(), out);
			if constexpr (simdRegistersPerBlock > 1) {
				simd::storeU(block.template get<1>(), out + simdBytesPerRegister);
				if constexpr (simdRegistersPerBlock > 2) {
					simd::storeU(block.template get<2>(), out + simdBytesPerRegister * 2);
					simd::storeU(block.template get<3>(), out + simdBytesPerRegister * 3);
				}
			}
		}

#if JSONIFIER_PLATFORM_MAC && JSONIFIER_NEON
		JSONIFIER_INLINE static void compressHalves(const uint8x16_t value, const uint64_t keep, write_buffer_ptr lowOut, write_buffer_ptr highOut) noexcept {
			const uint8x16_t shuffle{ vcombine_u8(vcreate_u8(simd::compressTablesLow[keep & 0xFF]), vcreate_u8(simd::compressTablesHigh[(keep >> 8) & 0xFF])) };
			const uint8x16_t packed{ vqtbl1q_u8(value, shuffle) };
			vst1_u8(lowOut, vget_low_u8(packed));
			vst1_u8(highOut, vget_high_u8(packed));
		}

		JSONIFIER_INLINE static uint64_t store(const simd_array_t block, const uint64_t whitespace, write_buffer_ptr out) noexcept {
			if (!whitespace) {
				storeBlock(block, out);
				return simdBytesPerBlock;
			}
			const uint64_t keep{ ~whitespace };
			const uint64_t offsets{ vget_lane_u64(vreinterpret_u64_u8(vcnt_u8(vcreate_u8(keep))), 0) * 0x0101010101010101ULL };
			compressHalves(block.template get<0>(), keep, out, out + (offsets & 0xFF));
			compressHalves(block.template get<1>(), keep >> 16, out + ((offsets >> 8) & 0xFF), out + ((offsets >> 16) & 0xFF));
			compressHalves(block.template get<2>(), keep >> 32, out + ((offsets >> 24) & 0xFF), out + ((offsets >> 32) & 0xFF));
			compressHalves(block.template get<3>(), keep >> 48, out + ((offsets >> 40) & 0xFF), out + ((offsets >> 48) & 0xFF));
			return offsets >> 56;
		}
#else
		JSONIFIER_INLINE static uint64_t store(const simd_array_t block, const uint64_t whitespace, write_buffer_ptr out) noexcept {
			if (!whitespace) {
				storeBlock(block, out);
				return simdBytesPerBlock;
			}
			return register_compressor<make_integer_sequence<simdRegistersPerBlock - 1>>::impl(block, ~whitespace, out);
		}
#endif

		JSONIFIER_INLINE uint64_t whitespaceOf(const simd_array_t block) noexcept {
#if JSONIFIER_CLMUL || JSONIFIER_SVE2
			rope_type::next(block, registers.bsRegister, registers.quoteRegister, registers.prefixXorOnes);
#else
			rope_type::next(block, registers.bsRegister, registers.quoteRegister);
#endif
			uint64_t whitespace{ simd::ws_collector::impl(block, registers.whitespaceTable) };
#if JSONIFIER_COMPILER_GCC
			__asm__("" : "+r"(whitespace));
#endif
			return whitespace & rope_type::outsideString;
		}

		JSONIFIER_INLINE uint64_t impl(read_buffer_ptr blockPtr, write_buffer_ptr out) noexcept {
			const simd_array_t block{ loadBlock(blockPtr) };
			return store(block, whitespaceOf(block), out);
		}

		JSONIFIER_INLINE uint64_t implQuad(read_buffer_ptr blockPtr, write_buffer_ptr out) noexcept {
			const simd_array_t first{ loadBlock(blockPtr) };
			const simd_array_t second{ loadBlock(blockPtr + simdBytesPerBlock) };
			const simd_array_t third{ loadBlock(blockPtr + simdBytesPerBlock * 2) };
			const simd_array_t fourth{ loadBlock(blockPtr + simdBytesPerBlock * 3) };
			const uint64_t firstWhitespace{ whitespaceOf(first) };
			const uint64_t secondWhitespace{ whitespaceOf(second) };
			const uint64_t thirdWhitespace{ whitespaceOf(third) };
			const uint64_t fourthWhitespace{ whitespaceOf(fourth) };
			if (!(firstWhitespace | secondWhitespace | thirdWhitespace | fourthWhitespace)) {
				storeBlock(first, out);
				storeBlock(second, out + simdBytesPerBlock);
				storeBlock(third, out + simdBytesPerBlock * 2);
				storeBlock(fourth, out + simdBytesPerBlock * 3);
				return 4 * simdBytesPerBlock;
			}
			uint64_t written{ store(first, firstWhitespace, out) };
			written += store(second, secondWhitespace, out + written);
			written += store(third, thirdWhitespace, out + written);
			return written + store(fourth, fourthWhitespace, out + written);
		}

		JSONIFIER_INLINE uint64_t implDual(read_buffer_ptr blockPtr, write_buffer_ptr out) noexcept {
			const simd_array_t first{ loadBlock(blockPtr) };
			const simd_array_t second{ loadBlock(blockPtr + simdBytesPerBlock) };
			const uint64_t firstWhitespace{ whitespaceOf(first) };
			const uint64_t secondWhitespace{ whitespaceOf(second) };
			if (!(firstWhitespace | secondWhitespace)) {
				storeBlock(first, out);
				storeBlock(second, out + simdBytesPerBlock);
				return 2 * simdBytesPerBlock;
			}
			uint64_t written{ store(first, firstWhitespace, out) };
			return written + store(second, secondWhitespace, out + written);
		}

		const minify_registers registers{};
	};

	template<typename derived_type_new> struct minifier {
		using derived_type = derived_type_new;

		template<string_types input_string_type, string_types output_buffer_type> inline bool minifyJson(input_string_type&& in, output_buffer_type&& buffer) {
			derivedRef.lastError.clear();
			read_buffer_ptr rootIter{ std::bit_cast<read_buffer_ptr>(in.data()) };
			const uint64_t length{ in.size() };
			read_buffer_ptr endIter{ rootIter + length };
			uint64_t firstIndex{};
			while (firstIndex < length && whitespaceTable[rootIter[firstIndex]]) {
				++firstIndex;
			}
			if (firstIndex == length) [[unlikely]] {
				derivedRef.lastError = error::constructError<status_classes::minifying, minify_statuses::no_input>(rootIter, rootIter, endIter);
				return false;
			}
			const uint64_t requiredSize{ length + simdBytesPerBlock };
			if constexpr (resize_and_overwriteable_types<remove_cvref_t<output_buffer_type>>) {
				buffer.resize_and_overwrite(requiredSize, minify_writer{ rootIter, endIter, *this });
			} else {
				buffer.resize(requiredSize);
				buffer.resize(minify_writer{}(buffer.data(), requiredSize));
			}
			return !derivedRef.lastError.hasError();
		}

	  protected:
		struct minify_writer {
			JSONIFIER_INLINE uint64_t operator()(char* __restrict outNew, uint64_t) const noexcept {
				return owner.impl(std::bit_cast<write_buffer_ptr>(outNew), rootIter, endIter);
			}

			read_buffer_ptr rootIter;
			read_buffer_ptr endIter;
			minifier& owner;
		};

		inline minifier() noexcept			 = default;
		minifier& operator=(minifier&&)		 = delete;
		minifier(minifier&&)				 = delete;
		minifier& operator=(const minifier&) = delete;
		minifier(const minifier&)			 = delete;

		JSONIFIER_INLINE uint64_t impl(write_buffer_ptr out, read_buffer_ptr rootIter, read_buffer_ptr endIter) noexcept {
			write_buffer_ptr dst{ out };
			read_buffer_ptr iter{ rootIter };
			block_minifier blockMinifier{};
			read_buffer_ptr lastQuad{ endIter - 4 * simdBytesPerBlock };
			read_buffer_ptr lastDual{ endIter - 2 * simdBytesPerBlock };
			while (iter <= lastQuad) {
				dst += blockMinifier.implQuad(iter, dst);
				iter += 4 * simdBytesPerBlock;
			}
			if (iter <= lastDual) {
				dst += blockMinifier.implDual(iter, dst);
				iter += 2 * simdBytesPerBlock;
			}
			if (static_cast<uint64_t>(endIter - iter) >= simdBytesPerBlock) {
				dst += blockMinifier.impl(iter, dst);
				iter += simdBytesPerBlock;
			}
			if (const uint64_t remaining = static_cast<uint64_t>(endIter - iter); remaining != 0) {
				alignas(simdBytesPerRegister) uint8_t tail[simdBytesPerBlock];
				tail_block_builder::template impl<simdBytesPerBlock>(tail, iter, remaining);
				dst += blockMinifier.impl(tail, dst);
			}
			if (~blockMinifier.prevOutsideString) [[unlikely]] {
				derivedRef.lastError = error::constructError<status_classes::minifying, minify_statuses::invalid_string_length>(rootIter, endIter, endIter);
				return 0;
			}
			return static_cast<uint64_t>(dst - out);
		}

		inline ~minifier() noexcept = default;

		derived_type& __restrict derivedRef{ *static_cast<derived_type*>(this) };
	};

}
