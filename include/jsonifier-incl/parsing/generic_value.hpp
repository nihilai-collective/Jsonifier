/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_value.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/document_state.hpp>
#include <jsonifier-incl/parsing/generic_number.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::generic {

	enum class number_kinds : uint8_t {
		int64,
		uint64,
		float64,
		big_integer,
	};

	struct number_value {
		union {
			int64_t int64Value;
			uint64_t uint64Value;
			double float64Value{};
		};
		number_kinds kind{ number_kinds::float64 };
	};

	template<bool minified> class generic_value {
	  public:
		using document_state = internal::document_state;
		using object		 = generic_object<minified>;
		using array			 = generic_array<minified>;
		using value			 = generic_value;

		JSONIFIER_INLINE generic_value() noexcept = default;

		JSONIFIER_INLINE generic_value(document_state* docNew, internal::read_structural_index_ptr iterNew, uint64_t depthNew) noexcept
			: iter{ iterNew }, doc{ docNew }, depth{ depthNew } {
		}

		JSONIFIER_INLINE generic_value(document_state* docNew, internal::read_structural_index_ptr iterNew, uint64_t depthNew, parse_statuses errorCodeNew) noexcept
			: iter{ iterNew }, doc{ docNew }, depth{ depthNew }, error_code{ errorCodeNew } {
		}

		JSONIFIER_INLINE generic_value(parse_statuses errorCodeNew) noexcept : error_code{ errorCodeNew } {
		}

		JSONIFIER_INLINE generic_value& operator=(const generic_value& other) noexcept {
			iter	   = other.iter;
			doc		   = other.doc;
			depth	   = other.depth;
			error_code = other.error_code;
			return *this;
		}

		JSONIFIER_INLINE generic_value(const generic_value& other) noexcept : iter{ other.iter }, doc{ other.doc }, depth{ other.depth }, error_code{ other.error_code } {
		}

		template<internal::string_view_convertible_types key_type> JSONIFIER_INLINE value operator[](key_type&& key) const noexcept;

		[[nodiscard]] JSONIFIER_INLINE parse_statuses rawJson(string_view& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			if (document_state::isOpener(*valueStart)) {
				internal::read_structural_index_ptr afterClose{ doc->skipValue(iter) };
				if (afterClose == doc->tapeEnd && !document_state::isCloser(doc->charAt(afterClose - 1))) [[unlikely]] {
					return parse_statuses::unexpected_end_of_input;
				}
				if (doc->cursor == iter) [[likely]] {
					doc->cursor = afterClose;
				}
				out = string_view{ std::bit_cast<const char*>(valueStart), static_cast<uint64_t>(doc->root + *(afterClose - 1) + 1 - valueStart) };
				return parse_statuses::success;
			}
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			while (valueEnd > valueStart && isWhitespace(valueEnd[-1])) {
				--valueEnd;
			}
			out = string_view{ std::bit_cast<const char*>(valueStart), static_cast<uint64_t>(valueEnd - valueStart) };
			return parse_statuses::success;
		}

		template<internal::buffer_like_types string_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses getString(string_type& out) const {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			if (!doc->template charAt<internal::uint_c_v<'"'>>(iter)) [[unlikely]] {
				return parse_statuses::incorrect_type;
			}
			consume();
			return copyUnescaped<false>(iter, out);
		}

		[[nodiscard]] JSONIFIER_INLINE bool isNull() const noexcept {
			if (error_code == parse_statuses::success && doc->template charAt<internal::uint_c_v<'n'>>(iter) && nullMatches()) {
				consume();
				return true;
			}
			return false;
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getUint64(uint64_t& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			internal::read_buffer_ptr parsedEnd{ internal::tape_integer_parser<uint64_t>::impl(out, valueStart, valueEnd, doc->end) };
			consume();
			return finishNumber(parsedEnd, valueEnd);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getInt64(int64_t& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			internal::read_buffer_ptr parsedEnd{ internal::tape_integer_parser<int64_t>::impl(out, valueStart, valueEnd, doc->end) };
			consume();
			return finishNumber(parsedEnd, valueEnd);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getDouble(double& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			internal::read_buffer_ptr parsedEnd{ internal::tape_double_parser::impl(out, valueStart, valueEnd, doc->end) };
			consume();
			return finishNumber(parsedEnd, valueEnd);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getNumber(number_value& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			const bool negative{ *valueStart == internal::uint_c_v<'-'> };
			internal::read_buffer_ptr digitsEnd{ valueStart + negative };
			uint64_t accumulated{};
			uint8_t digit;
			while (digitsEnd < valueEnd && (digit = static_cast<uint8_t>(*digitsEnd - internal::uint_c_v<'0'>)) < 10) {
				accumulated = accumulated * 10 + digit;
				++digitsEnd;
			}
			consume();
			if (digitsEnd < valueEnd && (*digitsEnd == internal::uint_c_v<'.'> || (*digitsEnd | 0x20) == internal::uint_c_v<'e'>)) {
				out.kind = number_kinds::float64;
				return finishNumber(internal::tape_double_parser::impl(out.float64Value, valueStart, valueEnd, doc->end), valueEnd);
			}
			const uint64_t digitCount{ static_cast<uint64_t>(digitsEnd - valueStart) - negative };
			if (digitCount - 1 < 18 && (digitCount == 1 || valueStart[negative] != internal::uint_c_v<'0'>)) [[likely]] {
				out.kind = number_kinds::int64;
				out.int64Value = negative ? -static_cast<int64_t>(accumulated) : static_cast<int64_t>(accumulated);
				return finishNumber(digitsEnd, valueEnd);
			}
			if (negative) {
				if (digitCount > 19) [[unlikely]] {
					out.kind = number_kinds::big_integer;
					return finishNumber(digitsEnd, valueEnd);
				}
				internal::read_buffer_ptr parsedEnd{ internal::integer_parser<int64_t>::parseInt(out.int64Value, valueStart, valueEnd) };
				out.kind = parsedEnd ? number_kinds::int64 : number_kinds::big_integer;
				return finishNumber(parsedEnd ? parsedEnd : digitsEnd, valueEnd);
			}
			if (digitCount > 20) [[unlikely]] {
				out.kind = number_kinds::big_integer;
				return finishNumber(digitsEnd, valueEnd);
			}
			internal::read_buffer_ptr parsedEnd{ internal::integer_parser<uint64_t>::parseInt(out.uint64Value, valueStart, valueEnd) };
			if (!parsedEnd) [[unlikely]] {
				out.kind = number_kinds::big_integer;
				return finishNumber(digitsEnd, valueEnd);
			}
			out.kind = out.uint64Value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ? number_kinds::uint64 : number_kinds::int64;
			return finishNumber(parsedEnd, valueEnd);
		}

		template<typename value_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses get(value_type& out) const;

		template<typename element_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses getArray(std::vector<element_type>& out) const;

		template<internal::string_view_types string_view_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses getString(string_view_type& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			if (!doc->template charAt<internal::uint_c_v<'"'>>(iter)) [[unlikely]] {
				return parse_statuses::incorrect_type;
			}
			consume();
			return unescape<false>(iter, out);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getBool(bool& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			switch (doc->charAt(iter)) {
				case internal::uint_c_v<'t'>: {
					consume();
					out = true;
					return trueMatches() ? parse_statuses::success : parse_statuses::invalid_bool_value;
				}
				case internal::uint_c_v<'f'>: {
					consume();
					out = false;
					return falseMatches() ? parse_statuses::success : parse_statuses::invalid_bool_value;
				}
				default: {
					return parse_statuses::incorrect_type;
				}
			}
		}

		JSONIFIER_INLINE value findFieldUnordered(string_view key) const noexcept;

		JSONIFIER_INLINE value atPointer(string_view pointer) const noexcept;

		JSONIFIER_INLINE value findField(string_view key) const noexcept;

		JSONIFIER_INLINE value operator[](uint64_t index) const noexcept;

		JSONIFIER_INLINE parse_statuses error() const noexcept {
			return error_code;
		}

		JSONIFIER_INLINE object getObject() const noexcept;

		JSONIFIER_INLINE json_types type() const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return json_types::unset;
			}
			return internal::typeTable[doc->charAt(iter)];
		}

		JSONIFIER_INLINE array getArray() const noexcept;

	  protected:
		static constexpr uint64_t noZeroCopy{ std::numeric_limits<uint64_t>::max() };
#if JSONIFIER_NEON
		static constexpr uint64_t stopMaskLaneShift{ 2 };
#else
		static constexpr uint64_t stopMaskLaneShift{ 0 };
#endif

		struct string_stop_masks {
			uint64_t nonAscii{};
			uint64_t stops{};
		};

		template<bool hasColon> struct string_probe {
#if JSONIFIER_PLATFORM_MAC && JSONIFIER_NEON
			static constexpr uint64_t width{ 32 };
			static constexpr uint64_t minCapacity{ 16 };
			static constexpr uint64_t laneShift{ 1 };

			JSONIFIER_INLINE static uint8x16_t stopsOf(const uint8x16_t values) noexcept {
				return vorrq_u8(vorrq_u8(vceqq_u8(values, vdupq_n_u8('\\')), vceqq_u8(values, vdupq_n_u8('"'))),
					vcltq_s8(vreinterpretq_s8_u8(values), vdupq_n_s8(0x20)));
			}

			JSONIFIER_INLINE static uint64_t impl(internal::read_buffer_ptr stringStart) noexcept {
				static constexpr uint8x16_t pairBits{ 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40 };
				const uint8x16_t stops{ vpaddq_u8(vandq_u8(stopsOf(vld1q_u8(stringStart)), pairBits), vandq_u8(stopsOf(vld1q_u8(stringStart + 16)), pairBits)) };
				return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(stops, stops)), 0);
			}
#else
			static constexpr uint64_t width{ hasColon ? internal::cascadeMidBytes : internal::simdBytesPerRegister };
			static constexpr uint64_t minCapacity{ width };
			static constexpr uint64_t laneShift{ stopMaskLaneShift };

			JSONIFIER_INLINE static uint64_t impl(internal::read_buffer_ptr stringStart) noexcept {
				return firstStopsOf(internal::simd::gatherValuesU<internal::simd_register_t<width>>(stringStart));
			}
#endif
		};

		friend class generic_object<minified>;
		friend class generic_array<minified>;
		friend class generic_field<minified>;

		JSONIFIER_INLINE static bool validUtf8(internal::read_buffer_ptr source, uint64_t length) noexcept {
#if JSONIFIER_AVX512 && JSONIFIER_HAS_BMI2
			internal::utf8_validation_state state{};
			internal::utf8_register_validator<internal::simd_type_wrapper<internal::avx_types::m512>> validator{ state };
			while (length >= internal::maskedWidth) {
				validator.checkRegister(_mm512_loadu_si512(source));
				source += internal::maskedWidth;
				length -= internal::maskedWidth;
			}
			if (length != 0) {
				validator.checkRegister(_mm512_maskz_loadu_epi8(internal::lengthMask(length), source));
			}
			return !validator.errors();
#else
			internal::utf8_validation_state state{};
			internal::unrestrict_t<internal::read_buffer_ptr> current{ source };
			return internal::string_parse_executor<internal::utf8_span_step, internal::make_ascending_range<internal::startIndex, internal::listSize>>::impl(current,
				source + length, state);
#endif
		}

#if JSONIFIER_PLATFORM_MAC && JSONIFIER_NEON
		struct quoted_utf8_validator {
			static constexpr uint64_t width{ 16 };

			JSONIFIER_INLINE static uint8x16_t errorsOf(const uint8x16_t values, const uint8x16_t previous) noexcept {
				const uint8x16_t nibbles{ vdupq_n_u8(0x0F) };
				const uint8x16_t back1{ vextq_u8(previous, values, 15) };
				const uint8x16_t back2{ vextq_u8(previous, values, 14) };
				const uint8x16_t back3{ vextq_u8(previous, values, 13) };
				const uint8x16_t firstHigh{ vqtbl1q_u8(vld1q_u8(internal::byte1HighTable), vshrq_n_u8(back1, 4)) };
				const uint8x16_t firstLow{ vqtbl1q_u8(vld1q_u8(internal::byte1LowTable), vandq_u8(back1, nibbles)) };
				const uint8x16_t secondHigh{ vqtbl1q_u8(vld1q_u8(internal::byte2HighTable), vshrq_n_u8(values, 4)) };
				const uint8x16_t longLeads{ vorrq_u8(vqsubq_u8(back2, vdupq_n_u8(0xE0u - 0x80u)), vqsubq_u8(back3, vdupq_n_u8(0xF0u - 0x80u))) };
				return veorq_u8(vandq_u8(longLeads, vdupq_n_u8(0x80)), vandq_u8(vandq_u8(firstHigh, firstLow), secondHigh));
			}

			JSONIFIER_INLINE static bool impl(internal::read_buffer_ptr source, internal::read_buffer_ptr close, internal::read_buffer_ptr docEnd) noexcept {
				static constexpr uint8x16_t positions{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
				internal::read_buffer_ptr current{ source };
				uint8x16_t previous{ vdupq_n_u8(0) };
				uint8x16_t errors{ vdupq_n_u8(0) };
				while (static_cast<uint64_t>(close - current) >= width) {
					const uint8x16_t values{ vld1q_u8(current) };
					errors	 = vorrq_u8(errors, errorsOf(values, previous));
					previous = values;
					current += width;
				}
				internal::read_buffer_ptr tail{ static_cast<uint64_t>(docEnd - current) >= width ? current : close - (width - 1) };
				const uint8x16_t shifted{ vaddq_u8(positions, vdupq_n_u8(static_cast<uint8_t>(current - tail))) };
				const uint8x16_t beyond{ vcgtq_u8(positions, vdupq_n_u8(static_cast<uint8_t>(close - current))) };
				errors = vorrq_u8(errors, errorsOf(vqtbl1q_u8(vld1q_u8(tail), vorrq_u8(shifted, beyond)), previous));
				return vmaxvq_u8(errors) == 0;
			}
		};
#endif

		JSONIFIER_INLINE static bool validUtf8Within(internal::read_buffer_ptr source, internal::read_buffer_ptr close, [[maybe_unused]] internal::read_buffer_ptr docEnd) noexcept {
#if JSONIFIER_AVX2 && !JSONIFIER_AVX512
			return internal::cascade_exact_validation<internal::cascade_bounded_loader>::impl(source, close, docEnd);
#elif JSONIFIER_PLATFORM_MAC && JSONIFIER_NEON
			return quoted_utf8_validator::impl(source, close, docEnd);
#else
			return validUtf8(source, static_cast<uint64_t>(close - source));
#endif
		}

		template<uint64_t width, internal::buffer_like_types string_type> JSONIFIER_INLINE static void copyRegister(string_type& out, internal::read_buffer_ptr stringStart, uint64_t length) {
			if constexpr (internal::resize_and_overwriteable_types<string_type>) {
				out.resize_and_overwrite(width, internal::register_string_copy_context<width>{ stringStart, length });
			} else {
				out.resize(width);
				internal::register_string_copy_context<width>{ stringStart, length }(out.data(), length);
				out.resize(length);
			}
		}

		template<internal::buffer_like_types string_type> JSONIFIER_INLINE static void copyExact(string_type& out, internal::read_buffer_ptr stringStart, uint64_t length) {
			if constexpr (internal::resize_and_overwriteable_types<string_type>) {
				out.resize_and_overwrite(length, internal::plain_string_copy_context{ stringStart });
			} else {
				out.resize(length);
				internal::plain_string_copy_context{ stringStart }(out.data(), length);
			}
		}

		struct streaming_block {
#if JSONIFIER_PLATFORM_MAC && JSONIFIER_NEON
			static constexpr uint64_t width{ 32 };
			static constexpr uint64_t laneShift{ 1 };

			JSONIFIER_INLINE static uint8x16_t stopsOf(const uint8x16_t values) noexcept {
				return vorrq_u8(vorrq_u8(vceqq_u8(values, vdupq_n_u8('\\')), vceqq_u8(values, vdupq_n_u8('"'))), vcltq_u8(values, vdupq_n_u8(0x20)));
			}

			JSONIFIER_INLINE static string_stop_masks impl(internal::read_buffer_ptr source, internal::write_buffer_ptr output) noexcept {
				static constexpr uint8x16_t pairBits{ 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40, 0x01, 0x04, 0x10, 0x40 };
				const uint8x16_t low{ vld1q_u8(source) };
				const uint8x16_t high{ vld1q_u8(source + 16) };
				vst1q_u8(output, low);
				vst1q_u8(output + 16, high);
				const uint8x16_t stops{ vpaddq_u8(vandq_u8(stopsOf(low), pairBits), vandq_u8(stopsOf(high), pairBits)) };
				const uint8x16_t nonAscii{ vpaddq_u8(vandq_u8(vcltzq_s8(vreinterpretq_s8_u8(low)), pairBits), vandq_u8(vcltzq_s8(vreinterpretq_s8_u8(high)), pairBits)) };
				const uint64x2_t packed{ vreinterpretq_u64_u8(vpaddq_u8(nonAscii, stops)) };
				return { vgetq_lane_u64(packed, 0), vgetq_lane_u64(packed, 1) };
			}
#else
			static constexpr uint64_t width{ internal::simdBytesPerRegister };
			static constexpr uint64_t laneShift{ stopMaskLaneShift };

			JSONIFIER_INLINE static string_stop_masks impl(internal::read_buffer_ptr source, internal::write_buffer_ptr output) noexcept {
				const internal::jsonifier_simd_int_t values{ internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(source) };
				internal::simd::storeU(values, output);
				return stringStopMasksOf(values);
			}
#endif
		};

		struct streaming_copy_context {
			streaming_copy_context() = delete;

			JSONIFIER_INLINE streaming_copy_context(internal::read_buffer_ptr sourceNew, internal::read_buffer_ptr endNew, internal::read_buffer_ptr& closeNew,
				uint64_t copiedNew = 0, string_stop_masks firstMasksNew = {}) noexcept
				: firstMasks{ firstMasksNew }, source{ sourceNew }, end{ endNew }, copied{ copiedNew }, close{ closeNew } {
			}

			streaming_copy_context& operator=(streaming_copy_context&&)		 = delete;
			streaming_copy_context(streaming_copy_context&&)				 = delete;
			streaming_copy_context& operator=(const streaming_copy_context&) = delete;
			streaming_copy_context(const streaming_copy_context&)			 = delete;

			JSONIFIER_INLINE uint64_t operator()(char* __restrict ptrNew, uint64_t) const noexcept {
				internal::read_buffer_ptr current{ source + copied };
				internal::write_buffer_ptr output{ std::bit_cast<internal::write_buffer_ptr>(ptrNew) + copied };
				bool sawNonAscii{};
#if JSONIFIER_ANY_AVX
				string_stop_masks blockMasks{ firstMasks };
				bool stored{ firstMasks.stops != 0 };
				while (static_cast<uint64_t>(end - current) >= streaming_block::width * 2) {
					if (!stored) {
						blockMasks = streaming_block::impl(current, output);
					}
					stored = false;
					uint64_t stops{ blockMasks.stops };
					uint64_t position{};
					while (stops != 0) {
						const uint64_t offset{ internal::simd::countrZeroUnsafe(stops) >> streaming_block::laneShift };
						internal::unrestrict_t<internal::read_buffer_ptr> stop{ current + offset };
						output += offset - position;
						if (*stop == internal::uint_c_v<'"'>) {
							sawNonAscii = sawNonAscii || (blockMasks.nonAscii & ((stops & (0 - stops)) - 1)) != 0;
							if (sawNonAscii && !validUtf8Within(source, stop, end)) [[unlikely]] {
								return 0;
							}
							close = stop;
							return static_cast<uint64_t>(output - std::bit_cast<internal::write_buffer_ptr>(ptrNew));
						}
						if (*stop != internal::uint_c_v<'\\'>) [[unlikely]] {
							return 0;
						}
						if (const uint8_t decoded = static_cast<uint8_t>(internal::escapeMap[stop[1]]); decoded != 0 && stop[1] != internal::uint_c_v<'u'>) [[likely]] {
							*output = decoded;
							++output;
							stop += 2;
						} else if (stop[1] != internal::uint_c_v<'u'> || !internal::handleUnicodeCodePoint<internal::read_buffer_ptr>(stop, output, end)) [[unlikely]] {
							return 0;
						}
						position = static_cast<uint64_t>(stop - current);
						if (position >= streaming_block::width) {
							break;
						}
						stops = (stops >> (position << streaming_block::laneShift)) << (position << streaming_block::laneShift);
						internal::simd::storeU(internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(stop), output);
					}
					sawNonAscii = sawNonAscii || blockMasks.nonAscii != 0;
					if (position < streaming_block::width) {
						output += streaming_block::width - position;
						position = streaming_block::width;
					}
					current += position;
				}
#endif
				while (static_cast<uint64_t>(end - current) >= streaming_block::width) {
					const string_stop_masks masks{ streaming_block::impl(current, output) };
					if (masks.stops == 0) {
						sawNonAscii = sawNonAscii || masks.nonAscii != 0;
						current += streaming_block::width;
						output += streaming_block::width;
						continue;
					}
					sawNonAscii = sawNonAscii || (masks.nonAscii & ((masks.stops & (0 - masks.stops)) - 1)) != 0;
					const uint64_t offset{ internal::simd::countrZeroUnsafe(masks.stops) >> streaming_block::laneShift };
					current += offset;
					output += offset;
					if (*current == internal::uint_c_v<'"'>) {
						if (sawNonAscii && !validUtf8Within(source, current, end)) [[unlikely]] {
							return 0;
						}
						close = current;
						return static_cast<uint64_t>(output - std::bit_cast<internal::write_buffer_ptr>(ptrNew));
					}
					if (*current != internal::uint_c_v<'\\'> || !internal::cascade_unescaper::impl(current, end, output)) [[unlikely]] {
						return 0;
					}
				}
				return 0;
			}

			string_stop_masks firstMasks;
			internal::read_buffer_ptr source;
			internal::read_buffer_ptr end;
			uint64_t copied;
			internal::read_buffer_ptr& close;
		};

		JSONIFIER_INLINE static uint64_t streamFrom(internal::read_buffer_ptr docEnd, internal::read_buffer_ptr& close, internal::read_buffer_ptr stringStart, char* slot,
			uint64_t plainLength, [[maybe_unused]] const internal::jsonifier_simd_int_t firstBlock, [[maybe_unused]] uint64_t firstStops) noexcept {
#if JSONIFIER_AVX2 && !JSONIFIER_AVX512
			const uint64_t nonAscii{ static_cast<uint64_t>(static_cast<uint32_t>(_mm256_movemask_epi8(firstBlock))) };
			if (const uint64_t stops = firstStops & ~nonAscii; stops != 0) [[likely]] {
				return streaming_copy_context{ stringStart, docEnd, close, 0, string_stop_masks{ nonAscii, stops } }(slot, 0);
			}
#endif
			return streaming_copy_context{ stringStart, docEnd, close, plainLength }(slot, 0);
		}

		template<internal::register_copyable_types string_type>
		JSONIFIER_INLINE static internal::unrestrict_t<internal::read_buffer_ptr> copyStreaming(string_type& out, internal::read_buffer_ptr stringStart, internal::read_buffer_ptr docEnd, uint64_t room) {
			internal::read_buffer_ptr close{};
			if constexpr (internal::resize_and_overwriteable_types<string_type>) {
				out.resize_and_overwrite(room, streaming_copy_context{ stringStart, docEnd, close });
			} else {
				out.resize(room);
				out.resize(streaming_copy_context{ stringStart, docEnd, close }(out.data(), room));
			}
			return close;
		}

		template<bool hasColon, internal::buffer_like_types string_type>
		JSONIFIER_INLINE parse_statuses copyUnescaped(internal::read_structural_index_ptr stringIter, string_type& out) const {
			if constexpr (internal::resize_and_overwriteable_types<string_type>) {
				return copyUnescapedFrom<hasColon>(stringIter, out);
			} else if constexpr (internal::register_copyable_types<string_type>) {
				using probe = string_probe<hasColon>;
				internal::read_buffer_ptr stringStart{ doc->root + *stringIter + 1 };
				if (static_cast<uint64_t>(doc->end - stringStart) >= probe::width && static_cast<uint64_t>(out.capacity()) >= probe::minCapacity) [[likely]] {
					if (const uint64_t stops = probe::impl(stringStart); stops != 0) [[likely]] {
						const uint64_t length{ internal::simd::countrZeroUnsafe(stops) >> probe::laneShift };
						if (stringStart[length] == internal::uint_c_v<'"'> && (hasColon || closesDocument(stringIter, stringStart + length))) [[likely]] {
							if constexpr (probe::minCapacity < probe::width) {
								if (static_cast<uint64_t>(out.capacity()) < probe::width) {
									if (length > probe::minCapacity) {
										return copyUnescapedOutline<hasColon>(doc, stringIter, out);
									}
									copyRegister<probe::minCapacity>(out, stringStart, length);
									return parse_statuses::success;
								}
							}
							copyRegister<probe::width>(out, stringStart, length);
							return parse_statuses::success;
						}
					}
				}
				return copyUnescapedOutline<hasColon>(doc, stringIter, out);
			} else {
				return copyUnescapedFrom<hasColon>(stringIter, out);
			}
		}

		template<bool hasColon, internal::buffer_like_types string_type>
		JSONIFIER_NOINLINE static parse_statuses copyUnescapedOutline(document_state* doc, internal::read_structural_index_ptr stringIter, string_type& out) {
			return generic_value{ doc, stringIter, 0 }.template copyUnescapedFrom<hasColon>(stringIter, out);
		}

		template<bool hasColon, internal::buffer_like_types string_type>
		JSONIFIER_INLINE parse_statuses copyUnescapedFrom(internal::read_structural_index_ptr stringIter, string_type& out) const {
			internal::read_buffer_ptr stringStart{ doc->root + *stringIter + 1 };
			if constexpr (internal::register_copyable_types<string_type> && !internal::resize_and_overwriteable_types<string_type>) {
				const uint64_t room{ static_cast<uint64_t>(*(stringIter + 1) - *stringIter) + streaming_block::width };
				if (static_cast<uint64_t>(out.capacity()) >= room) [[likely]] {
					if (internal::read_buffer_ptr close = copyStreaming(out, stringStart, doc->end, room); close != nullptr) [[likely]] {
						return hasColon || closesDocument(stringIter, close) ? parse_statuses::success : parse_statuses::unfinished_input;
					}
				}
			}
			if (const uint64_t directLength = zeroCopyLength<true, true>(stringStart); directLength != noZeroCopy) [[likely]] {
				if constexpr (!hasColon) {
					if (!closesDocument(stringIter, stringStart + directLength)) [[unlikely]] {
						return parse_statuses::unfinished_input;
					}
				}
				copyExact(out, stringStart, directLength);
				return parse_statuses::success;
			}
			if constexpr (!hasColon) {
				if (const parse_statuses closeStatus = closesEscapedDocument(stringIter, stringStart); closeStatus != parse_statuses::success) [[unlikely]] {
					return closeStatus;
				}
			}
			uint64_t rawLength{};
			if (!internal::assignBoundedString<minified>(out, stringStart, doc->root + *(stringIter + 1), doc->end, rawLength)) [[unlikely]] {
				return parse_statuses::invalid_string_characters;
			}
			return parse_statuses::success;
		}

		JSONIFIER_NOINLINE static string_view unescapeInPlace(document_state* doc, internal::read_buffer_ptr stringStart, uint64_t firstStops,
			internal::read_buffer_ptr& close) noexcept {
			const internal::jsonifier_simd_int_t firstBlock{ internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(stringStart) };
			const uint64_t plainLength{ firstStops != 0 ? internal::simd::countrZeroUnsafe(firstStops) >> stopMaskLaneShift : plainRunLength(doc, stringStart) };
			if (stringStart[plainLength] == internal::uint_c_v<'"'>) [[likely]] {
				close = stringStart + plainLength;
				return string_view{ std::bit_cast<const char*>(stringStart), plainLength };
			}
#if JSONIFIER_AVX2 && !JSONIFIER_AVX512
			if (const uint64_t quotedLength = quotedUtf8Length(stringStart, firstBlock, firstStops); quotedLength != noZeroCopy) {
				close = stringStart + quotedLength;
				return string_view{ std::bit_cast<const char*>(stringStart), quotedLength };
			}
#endif
			const uint64_t slotOffset{ static_cast<uint64_t>(stringStart - doc->root) };
			if (!doc->arena->canWriteSlot(slotOffset)) [[unlikely]] {
				return string_view{};
			}
			char* const slot{ doc->arena->slot(slotOffset) };
			internal::simd::storeU(firstBlock, std::bit_cast<internal::write_buffer_ptr>(slot));
			if (plainLength > internal::simdBytesPerRegister) {
				internal::jsonifierMemcpy(slot, stringStart, plainLength);
			}
			internal::read_buffer_ptr streamedClose{};
			const uint64_t streamedLength{ streamFrom(doc->end, streamedClose, stringStart, slot, plainLength, firstBlock, firstStops) };
			close = streamedClose;
			if (streamedLength == static_cast<uint64_t>(streamedClose - stringStart)) {
				return string_view{ std::bit_cast<const char*>(stringStart), streamedLength };
			}
			if (streamedClose != nullptr) [[likely]] {
				doc->arena->noteSlot(slotOffset, streamedLength);
			}
			return string_view{ slot, streamedLength };
		}

		template<bool hasColon> JSONIFIER_NOINLINE static string_view unescapeRetry(document_state* doc, internal::read_structural_index_ptr stringIter, parse_statuses& status) noexcept {
			string_view result{};
			status = generic_value{ doc, stringIter, 0 }.template unescapeAnywhere<hasColon>(stringIter, result);
			return result;
		}

		template<bool hasColon> JSONIFIER_INLINE parse_statuses unescapeAnywhere(internal::read_structural_index_ptr stringIter, string_view& result) const noexcept {
			internal::read_buffer_ptr stringStart{ doc->root + *stringIter + 1 };
			const uint64_t slotOffset{ static_cast<uint64_t>(stringStart - doc->root) };
			if (const uint64_t directLength = zeroCopyLengthOutline<true>(doc, stringStart); directLength != noZeroCopy) [[likely]] {
				if constexpr (!hasColon) {
					if (!closesDocument(stringIter, stringStart + directLength)) [[unlikely]] {
						return parse_statuses::unfinished_input;
					}
				}
				result = string_view{ std::bit_cast<const char*>(stringStart), directLength };
				return parse_statuses::success;
			}
			if (const parse_statuses closeStatus = closesEscapedDocument(stringIter, stringStart); closeStatus != parse_statuses::success) [[unlikely]] {
				return closeStatus;
			}
			char* scratch{ doc->arena->scratch() };
			internal::read_buffer_ptr close{ internal::string_cascade::findClosingQuote(stringStart - 1, doc->root + *(stringIter + 1)) };
			char* const finish{ internal::string_cascade::exact(stringStart, close, doc->end, scratch) };
			if (finish == nullptr) [[unlikely]] {
				return parse_statuses::invalid_string_characters;
			}
			const uint64_t outLength{ static_cast<uint64_t>(finish - scratch) };
			const uint64_t rawLength{ static_cast<uint64_t>(close - stringStart) };
			if (outLength == rawLength) {
				result = string_view{ std::bit_cast<const char*>(stringStart), rawLength };
				return parse_statuses::success;
			}
			char* slot{ doc->arena->slot(slotOffset) };
			internal::jsonifierMemcpy(slot, scratch, outLength);
			doc->arena->noteSlot(slotOffset, outLength);
			result = string_view{ slot, outLength };
			return parse_statuses::success;
		}

#if JSONIFIER_AVX2 && !JSONIFIER_AVX512
		static constexpr bool probeHasSentinel{ true };
#else
		static constexpr bool probeHasSentinel{ false };
#endif

		JSONIFIER_INLINE static uint64_t probedLengthOf(uint64_t firstStops) noexcept {
			if constexpr (probeHasSentinel) {
				return internal::simd::countrZeroUnsafe(firstStops | (1ull << (internal::simdBytesPerRegister % 64)));
			} else {
				return firstStops != 0 ? internal::simd::countrZeroUnsafe(firstStops) >> stopMaskLaneShift : 0;
			}
		}

		template<bool hasColon, internal::string_types value_type> JSONIFIER_INLINE parse_statuses unescape(internal::read_structural_index_ptr stringIter, value_type& result) const noexcept {
			internal::read_buffer_ptr stringStart{ doc->root + *stringIter + 1 };
			if (doc->end - stringStart > static_cast<int64_t>(internal::simdBytesPerRegister)) [[likely]] {
				const uint64_t firstStops{ firstStopsOf(internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(stringStart)) };
				const uint64_t probedLength{ probedLengthOf(firstStops) };
				if (stringStart[probedLength] == internal::uint_c_v<'"'> && (probeHasSentinel || firstStops != 0)) [[likely]] {
					if constexpr (!hasColon) {
						if (!closesDocument(stringIter, stringStart + probedLength)) [[unlikely]] {
							return parse_statuses::unfinished_input;
						}
					}
					result = value_type{ std::bit_cast<const char*>(stringStart), probedLength };
					return parse_statuses::success;
				}
				internal::read_buffer_ptr close{};
				const string_view unescaped{ unescapeInPlace(doc, stringStart, firstStops, close) };
				if (close != nullptr) [[likely]] {
					if constexpr (!hasColon) {
						if (!closesDocument(stringIter, close)) [[unlikely]] {
							return parse_statuses::unfinished_input;
						}
					}
					result = value_type{ unescaped.data(), unescaped.size() };
					return parse_statuses::success;
				}
			}
			parse_statuses status{ parse_statuses::success };
			const string_view retried{ unescapeRetry<hasColon>(doc, stringIter, status) };
			result = value_type{ retried.data(), retried.size() };
			return status;
		}

		JSONIFIER_INLINE static string_stop_masks stringStopMasks(internal::read_buffer_ptr current) noexcept {
			return stringStopMasksOf(internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(current));
		}

#if JSONIFIER_AVX512 && JSONIFIER_HAS_BMI2
		JSONIFIER_INLINE static string_stop_masks stringTailStopMasks(internal::read_buffer_ptr current, uint64_t remaining) noexcept {
			const uint64_t keep{ internal::lengthMask(remaining) };
			const string_stop_masks masks{ stringStopMasksOf(_mm512_maskz_loadu_epi8(keep, current)) };
			return { masks.nonAscii & keep, masks.stops & keep };
		}
#endif

#if JSONIFIER_AVX || JSONIFIER_AVX2 || JSONIFIER_AVX512
#if JSONIFIER_COMPILER_GCC && JSONIFIER_AVX2 && !JSONIFIER_AVX512
		struct alignas(internal::simdBytesPerRegister) stop_registers {
			__m256i backslashes;
			__m256i quotes;
			__m256i controlCeiling;
		};

		static constexpr stop_registers stopRegisters{ __m256i{ 0x5C5C5C5C5C5C5C5C, 0x5C5C5C5C5C5C5C5C, 0x5C5C5C5C5C5C5C5C, 0x5C5C5C5C5C5C5C5C },
			__m256i{ 0x2222222222222222, 0x2222222222222222, 0x2222222222222222, 0x2222222222222222 },
			__m256i{ 0x2020202020202020, 0x2020202020202020, 0x2020202020202020, 0x2020202020202020 } };

		JSONIFIER_INLINE static uint64_t stopsAndHighOf(const __m256i values) noexcept {
			const stop_registers* registers{ &stopRegisters };
			__asm__("" : "+r"(registers));
			return static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_or_si256(
				_mm256_or_si256(_mm256_cmpeq_epi8(values, registers->backslashes), _mm256_cmpeq_epi8(values, registers->quotes)), _mm256_cmpgt_epi8(registers->controlCeiling, values))));
		}
#else
		JSONIFIER_INLINE static uint64_t stopsAndHighOf(const internal::jsonifier_simd_int_t values) noexcept {
			const internal::jsonifier_simd_int_t backslashes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'\\'>) };
			const internal::jsonifier_simd_int_t quotes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'"'>) };
			const internal::jsonifier_simd_int_t controlCeiling{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<0x20>) };
	#if JSONIFIER_AVX512
			return static_cast<uint64_t>(_mm512_cmpeq_epi8_mask(values, backslashes) | _mm512_cmpeq_epi8_mask(values, quotes) | _mm512_cmplt_epi8_mask(values, controlCeiling));
	#else
			using mask_type = std::make_unsigned_t<decltype(internal::simd::opBitMask(internal::jsonifier_simd_int_t{}))>;
			return static_cast<uint64_t>(static_cast<mask_type>(
				internal::simd::opBitMask(internal::simd::opOr(internal::simd::opOr(internal::simd::opCmpEqRaw(values, backslashes), internal::simd::opCmpEqRaw(values, quotes)),
					internal::simd::opCmpLtSignedRaw(values, controlCeiling)))));
	#endif
		}
#endif
#endif

		JSONIFIER_INLINE static string_stop_masks stringStopMasksOf(const internal::jsonifier_simd_int_t values) noexcept {
#if JSONIFIER_AVX || JSONIFIER_AVX2 || JSONIFIER_AVX512
			using mask_type = std::make_unsigned_t<decltype(internal::simd::opBitMask(internal::jsonifier_simd_int_t{}))>;
			const uint64_t nonAscii{ static_cast<uint64_t>(static_cast<mask_type>(internal::simd::opBitMask(values))) };
			return { nonAscii, stopsAndHighOf(values) & ~nonAscii };
#else
			const internal::jsonifier_simd_int_t backslashes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'\\'>) };
			const internal::jsonifier_simd_int_t quotes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'"'>) };
			const internal::jsonifier_simd_int_t controlCeiling{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<0x20>) };
			const internal::jsonifier_simd_int_t asciiCeiling{ internal::simd::setValues<internal::jsonifier_simd_int_t>(static_cast<uint8_t>(0x7F)) };
			const auto stops{ internal::simd::opOr(internal::simd::opOr(internal::simd::opCmpEqRaw(values, backslashes), internal::simd::opCmpEqRaw(values, quotes)),
				internal::simd::opCmpLtRaw(values, controlCeiling)) };
	#if JSONIFIER_NEON
			return { internal::simd::opBitMaskRaw(internal::simd::opCmpLtRaw(asciiCeiling, values)), internal::simd::opBitMaskRaw(stops) };
	#else
			using mask_type = std::make_unsigned_t<decltype(internal::simd::opBitMask(internal::jsonifier_simd_int_t{}))>;
			return { static_cast<uint64_t>(static_cast<mask_type>(internal::simd::opBitMask(internal::simd::opCmpLtRaw(asciiCeiling, values)))),
				static_cast<uint64_t>(static_cast<mask_type>(internal::simd::opBitMask(stops))) };
	#endif
#endif
		}

		JSONIFIER_INLINE static uint64_t resolveMaskedStop(internal::read_buffer_ptr stringStart, internal::read_buffer_ptr current, string_stop_masks masks,
			bool sawNonAscii) noexcept {
			const uint64_t beforeStop{ (masks.stops & (0 - masks.stops)) - 1 };
			return resolveStringStop(stringStart, current + (internal::simd::countrZeroUnsafe(masks.stops) >> stopMaskLaneShift),
				sawNonAscii || (masks.nonAscii & beforeStop) != 0);
		}

		JSONIFIER_INLINE static uint64_t resolveStringStop(internal::read_buffer_ptr stringStart, internal::read_buffer_ptr stop, bool sawNonAscii) noexcept {
			if (*stop != internal::uint_c_v<'"'>) [[unlikely]] {
				return noZeroCopy;
			}
			const uint64_t length{ static_cast<uint64_t>(stop - stringStart) };
			return !sawNonAscii || validUtf8(stringStart, length) ? length : noZeroCopy;
		}

		JSONIFIER_INLINE static parse_statuses finishNumber(internal::read_buffer_ptr parsedEnd, internal::read_buffer_ptr valueEnd) noexcept {
			if (parsedEnd && (parsedEnd == valueEnd || internal::validPostPrimitiveTable[static_cast<uint64_t>(*parsedEnd)])) [[likely]] {
				return parse_statuses::success;
			}
			return parse_statuses::invalid_number_value;
		}

		template<uint32_t leadingWord, uint64_t atomSize> JSONIFIER_INLINE bool atomMatches() const noexcept {
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			if (static_cast<uint64_t>(doc->end - valueStart) < atomSize) [[unlikely]] {
				return false;
			}
			uint32_t comparison{ internal::val_loader<uint32_t>::impl(valueStart) };
			if constexpr (atomSize == 5) {
				if (comparison != leadingWord || valueStart[4] != internal::uint_c_v<'e'>) [[unlikely]] {
					return false;
				}
			} else {
				if (comparison != leadingWord) [[unlikely]] {
					return false;
				}
			}
			return valueStart + atomSize == doc->end || internal::validPostPrimitiveTable[static_cast<uint64_t>(valueStart[atomSize])];
		}

		JSONIFIER_INLINE static uint64_t firstStopsOf(const internal::jsonifier_simd_int_t values) noexcept {
#if JSONIFIER_AVX512 && JSONIFIER_COMPILER_GCC && defined(__AVX512VBMI__)
			const internal::jsonifier_simd_int_t lowHalf{ _mm512_load_si512(internal::stringStopSignTable) };
			const internal::jsonifier_simd_int_t highHalf{ _mm512_load_si512(internal::stringStopSignTable + internal::simdBytesPerRegister) };
			return static_cast<uint64_t>(_mm512_movepi8_mask(_mm512_or_si512(values, _mm512_permutex2var_epi8(lowHalf, values, highHalf))));
#elif JSONIFIER_AVX || JSONIFIER_AVX2 || JSONIFIER_AVX512
			return stopsAndHighOf(values);
#else
			const string_stop_masks masks{ stringStopMasksOf(values) };
			return masks.stops | masks.nonAscii;
#endif
		}

#if JSONIFIER_AVX512
		JSONIFIER_INLINE static uint64_t firstStopsOf(const internal::simd_register_t<32> values) noexcept {
			using lane = internal::cascade_lanes<32>;
			return lane::bits(internal::simd::opOr(internal::simd::opOr(internal::simd::opCmpEqRaw(values, lane::template splat<internal::uint_c_v<'\\'>>()),
													   internal::simd::opCmpEqRaw(values, lane::template splat<internal::uint_c_v<'"'>>())),
				internal::simd::opCmpLtSignedRaw(values, lane::template splat<0x20>())));
		}
#endif

		template<bool copiesString> static constexpr bool scansOutOfLine{ JSONIFIER_COMPILER_MSVC || (JSONIFIER_COMPILER_GCC && (JSONIFIER_AVX512 || !copiesString)) };

#if JSONIFIER_AVX2 && !JSONIFIER_AVX512
		JSONIFIER_INLINE static uint64_t quotedUtf8Length(internal::read_buffer_ptr stringStart, const __m256i values, uint64_t stopsAndHigh) noexcept {
			const uint64_t stops{ stopsAndHigh & ~static_cast<uint64_t>(static_cast<uint32_t>(_mm256_movemask_epi8(values))) };
			if (stops == 0) {
				return noZeroCopy;
			}
			const uint64_t length{ internal::simd::countrZeroUnsafe(stops) };
			if (stringStart[length] != internal::uint_c_v<'"'>) {
				return noZeroCopy;
			}
			using validator_type = internal::utf8_register_validator<internal::simd_type_wrapper<internal::avx_types::m256>>;
			internal::utf8_validation_state state{};
			validator_type validator{ state };
			const __m256i carried{ _mm256_permute2x128_si256(values, values, 0x08) };
			const __m256i specialCases{ validator.checkSpecialCases(values, _mm256_alignr_epi8(values, carried, 15)) };
			const __m256i continuations{ validator.mustBe23Continuation(_mm256_alignr_epi8(values, carried, 14), _mm256_alignr_epi8(values, carried, 13)) };
			const __m256i errors{ _mm256_xor_si256(_mm256_and_si256(continuations, _mm256_set1_epi8(static_cast<char>(0x80))), specialCases) };
			const uint32_t cleanBytes{ static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(errors, _mm256_setzero_si256()))) };
			return (~cleanBytes & static_cast<uint32_t>(stops ^ (stops - 1))) == 0 ? length : noZeroCopy;
		}
#endif

		JSONIFIER_INLINE static uint64_t plainRunLength(const document_state* doc, internal::read_buffer_ptr stringStart) noexcept {
			constexpr uint64_t width{ internal::simdBytesPerRegister };
			internal::read_buffer_ptr current{ stringStart + width };
			while (static_cast<uint64_t>(doc->end - current) >= width) {
				if (const uint64_t stops = firstStopsOf(internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(current)); stops != 0) {
					return static_cast<uint64_t>(current - stringStart) + (internal::simd::countrZeroUnsafe(stops) >> stopMaskLaneShift);
				}
				current += width;
			}
			return static_cast<uint64_t>(current - stringStart) - (current == doc->end);
		}

		JSONIFIER_INLINE uint64_t probeLength(internal::read_buffer_ptr stringStart) const noexcept {
			if (static_cast<uint64_t>(doc->end - stringStart) >= internal::simdBytesPerRegister) [[likely]] {
				if (const uint64_t stops = firstStopsOf(internal::simd::gatherValuesU<internal::jsonifier_simd_int_t>(stringStart)); stops != 0) [[likely]] {
					const uint64_t length{ internal::simd::countrZeroUnsafe(stops) >> stopMaskLaneShift };
					if (stringStart[length] == internal::uint_c_v<'"'>) [[likely]] {
						return length;
					}
				}
			}
			return noZeroCopy;
		}

		template<bool allowNonAscii, bool copiesString> JSONIFIER_INLINE uint64_t zeroCopyLength(internal::read_buffer_ptr stringStart) const noexcept {
			if (const uint64_t length = probeLength(stringStart); length != noZeroCopy) [[likely]] {
				return length;
			}
			if constexpr (scansOutOfLine<copiesString>) {
				return zeroCopyLengthOutline<allowNonAscii>(doc, stringStart);
			} else {
				return zeroCopyLengthScan<allowNonAscii>(doc, stringStart);
			}
		}

		template<bool allowNonAscii> JSONIFIER_NOINLINE static uint64_t zeroCopyLengthOutline(const document_state* doc, internal::read_buffer_ptr stringStart) noexcept {
			return zeroCopyLengthScan<allowNonAscii>(doc, stringStart);
		}

		template<bool allowNonAscii> JSONIFIER_INLINE static uint64_t zeroCopyLengthScan(const document_state* doc, internal::read_buffer_ptr stringStart) noexcept {
			internal::read_buffer_ptr current{ stringStart };
			bool sawNonAscii{};
			if (static_cast<uint64_t>(doc->end - current) >= internal::simdBytesPerRegister) [[likely]] {
				if (const string_stop_masks masks = selectStops<allowNonAscii>(stringStopMasks(current)); masks.stops != 0) [[likely]] {
					return resolveMaskedStop(stringStart, current, masks, false);
				} else {
					sawNonAscii = masks.nonAscii != 0;
				}
				current += internal::simdBytesPerRegister;
				while (static_cast<uint64_t>(doc->end - current) >= internal::simdBytesPerRegister) {
					if (const string_stop_masks masks = selectStops<allowNonAscii>(stringStopMasks(current)); masks.stops != 0) {
						return resolveMaskedStop(stringStart, current, masks, sawNonAscii);
					} else {
						sawNonAscii = sawNonAscii || masks.nonAscii != 0;
					}
					current += internal::simdBytesPerRegister;
				}
			}
#if JSONIFIER_AVX512 && JSONIFIER_HAS_BMI2
			if (current < doc->end) {
				if (const string_stop_masks masks = selectStops<allowNonAscii>(stringTailStopMasks(current, static_cast<uint64_t>(doc->end - current))); masks.stops != 0) [[likely]] {
					return resolveMaskedStop(stringStart, current, masks, sawNonAscii);
				}
			}
			return noZeroCopy;
#else
			if (current < doc->end) [[likely]] {
				const uint64_t remaining{ static_cast<uint64_t>(doc->end - current) };
				if (static_cast<uint64_t>(doc->end - doc->root) >= internal::simdBytesPerRegister) [[likely]] {
					internal::read_buffer_ptr const windowStart{ doc->end - internal::simdBytesPerRegister };
					const uint64_t consumedBits{ static_cast<uint64_t>(current - windowStart) << stopMaskLaneShift };
					string_stop_masks masks{ stringStopMasks(windowStart) };
					masks.stops >>= consumedBits;
					masks.nonAscii >>= consumedBits;
					if (masks = selectStops<allowNonAscii>(masks); masks.stops != 0) [[likely]] {
						return resolveMaskedStop(stringStart, current, masks, sawNonAscii);
					}
					return noZeroCopy;
				}
				if (internal::tail_block_builder::readStaysInPage<internal::simdBytesPerRegister>(current, remaining)) [[likely]] {
					const uint64_t keep{ (uint64_t{ 1 } << (remaining << stopMaskLaneShift)) - 1 };
					string_stop_masks masks{ stringStopMasks(current) };
					masks.stops &= keep;
					masks.nonAscii &= keep;
					if (masks = selectStops<allowNonAscii>(masks); masks.stops != 0) [[likely]] {
						return resolveMaskedStop(stringStart, current, masks, sawNonAscii);
					}
					return noZeroCopy;
				}
			}
			uint8_t accumulated{ static_cast<uint8_t>(sawNonAscii ? 0x80 : 0x00) };
			for (; current < doc->end; ++current) {
				const uint8_t currentChar{ static_cast<uint8_t>(*current) };
				if ((allowNonAscii ? internal::utf8StringStopTable : internal::asciiStringStopTable)[currentChar]) {
					return resolveStringStop(stringStart, current, (accumulated & 0x80) != 0);
				}
				accumulated |= currentChar;
			}
			return noZeroCopy;
#endif
		}

		template<bool allowNonAscii> JSONIFIER_INLINE static string_stop_masks selectStops(string_stop_masks masks) noexcept {
			if constexpr (!allowNonAscii) {
				masks.stops |= masks.nonAscii;
				masks.nonAscii = 0;
			}
			return masks;
		}

		JSONIFIER_INLINE static bool unescapePointerToken(string_view& token, string& unescapedToken) noexcept;

		JSONIFIER_INLINE static parse_statuses parsePointerIndex(string_view token, uint64_t& index) noexcept;

		JSONIFIER_INLINE value pointerStep(string_view token, string& unescapedToken) const noexcept;

		JSONIFIER_INLINE bool isNumberStart() const noexcept {
			return error_code == parse_statuses::success && internal::typeTable[doc->charAt(iter)] == json_types::number;
		}

		JSONIFIER_INLINE bool falseMatches() const noexcept {
			static constexpr uint32_t falseVal{ 0b01110011'01101100'01100001'01100110 };
			return atomMatches<falseVal, 5>();
		}

		JSONIFIER_INLINE bool trueMatches() const noexcept {
			static constexpr uint32_t trueVal{ 0b01100101'01110101'01110010'01110100 };
			return atomMatches<trueVal, 4>();
		}

		JSONIFIER_INLINE bool nullMatches() const noexcept {
			static constexpr uint32_t nullVal{ 0b01101100'01101100'01110101'01101110 };
			return atomMatches<nullVal, 4>();
		}

		JSONIFIER_INLINE parse_statuses typeError() const noexcept {
			return error_code != parse_statuses::success ? error_code : parse_statuses::incorrect_type;
		}

		JSONIFIER_INLINE static bool isWhitespace(uint8_t c) noexcept {
			return internal::whitespaceTable[c];
		}

		JSONIFIER_INLINE bool closesDocument(internal::read_structural_index_ptr stringIter, internal::read_buffer_ptr closingQuote) const noexcept {
			if (stringIter + 1 != doc->tapeEnd) [[likely]] {
				return true;
			}
			internal::read_buffer_ptr valueEnd{ doc->end };
			if constexpr (!minified) {
				while (isWhitespace(valueEnd[-1])) {
					--valueEnd;
				}
			}
			return closingQuote + 1 == valueEnd;
		}

		JSONIFIER_INLINE parse_statuses closesEscapedDocument(internal::read_structural_index_ptr stringIter, internal::read_buffer_ptr stringStart) const noexcept {
			if (stringIter + 1 != doc->tapeEnd) [[likely]] {
				return parse_statuses::success;
			}
#if JSONIFIER_AVX512
			internal::read_buffer_ptr current{ stringStart };
			while (current < doc->end && *current != internal::uint_c_v<'"'>) {
				if (static_cast<uint8_t>(*current) < 0x20u) {
					return parse_statuses::invalid_string_characters;
				}
				current += *current == internal::uint_c_v<'\\'> ? 2 : 1;
			}
			if (current >= doc->end) [[unlikely]] {
				return parse_statuses::invalid_string_characters;
			}
			return closesDocument(stringIter, current) ? parse_statuses::success : parse_statuses::unfinished_input;
#else
			internal::cascade_quote_result scan{};
			if (!internal::cascade_quote_finder::impl(stringStart, doc->end, scan)) [[unlikely]] {
				return parse_statuses::invalid_string_characters;
			}
			return closesDocument(stringIter, stringStart + scan.rawLength) ? parse_statuses::success : parse_statuses::unfinished_input;
#endif
		}

		JSONIFIER_INLINE void consume() const noexcept {
			if (doc->cursor == iter) [[likely]] {
				doc->cursor = iter + 1;
			}
		}

		internal::read_structural_index_ptr iter{};
		document_state* doc{};
		uint64_t depth{};
		parse_statuses error_code{ parse_statuses::success };
	};

}
