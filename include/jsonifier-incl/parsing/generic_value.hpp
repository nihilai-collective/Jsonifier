/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_value.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/document_state.hpp>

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
			internal::read_buffer_ptr stringStart{ doc->root + *iter + 1 };
			if (const uint64_t directLength = zeroCopyLength<true>(stringStart); directLength != noZeroCopy) [[likely]] {
				if (!closesDocument(iter, stringStart + directLength)) [[unlikely]] {
					return parse_statuses::unfinished_input;
				}
				if constexpr (internal::resize_and_overwriteable_types<string_type>) {
					out.resize_and_overwrite(directLength, internal::plain_string_copy_context{ stringStart });
				} else {
					out.resize(directLength);
					internal::plain_string_copy_context{ stringStart }(out.data(), directLength);
				}
				return parse_statuses::success;
			}
			if (const parse_statuses closeStatus = closesEscapedDocument(iter, stringStart); closeStatus != parse_statuses::success) [[unlikely]] {
				return closeStatus;
			}
			uint64_t rawLength{};
			if (!internal::assignBoundedString<minified>(out, stringStart, doc->root + *(iter + 1), doc->end, rawLength)) [[unlikely]] {
				return parse_statuses::invalid_string_characters;
			}
			return parse_statuses::success;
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
			internal::read_buffer_ptr parsedEnd{ internal::integer_parser<uint64_t>::parseInt(out, valueStart, valueEnd) };
			consume();
			return finishNumber(parsedEnd, valueEnd);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getInt64(int64_t& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			internal::read_buffer_ptr parsedEnd{ internal::integer_parser<int64_t>::parseInt(out, valueStart, valueEnd) };
			consume();
			return finishNumber(parsedEnd, valueEnd);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses getDouble(double& out) const noexcept {
			if (!isNumberStart()) [[unlikely]] {
				return typeError();
			}
			internal::read_buffer_ptr valueStart{ doc->root + *iter };
			internal::read_buffer_ptr valueEnd{ doc->root + *(iter + 1) };
			internal::read_buffer_ptr parsedEnd{ internal::float_parser<double>::parseFloat(out, valueStart, valueEnd) };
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
				return finishNumber(internal::float_parser<double>::parseFloat(out.float64Value, valueStart, valueEnd), valueEnd);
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
			return unescape(iter, out);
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

		template<internal::string_types value_type> JSONIFIER_INLINE parse_statuses unescape(internal::read_structural_index_ptr stringIter, value_type& result) const noexcept {
			internal::read_buffer_ptr stringStart{ doc->root + *stringIter + 1 };
			if (const uint64_t directLength = zeroCopyLength<true>(stringStart); directLength != noZeroCopy) [[likely]] {
				if (!closesDocument(stringIter, stringStart + directLength)) [[unlikely]] {
					return parse_statuses::unfinished_input;
				}
				result = value_type{ std::bit_cast<const char*>(stringStart), directLength };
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
				result = value_type{ std::bit_cast<const char*>(stringStart), rawLength };
				return parse_statuses::success;
			}
			char* slot{ doc->arena->slot(static_cast<uint64_t>(stringStart - doc->root)) };
			internal::jsonifierMemcpy(slot, scratch, outLength);
			result = value_type{ slot, outLength };
			return parse_statuses::success;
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

		JSONIFIER_INLINE static string_stop_masks stringStopMasksOf(const internal::jsonifier_simd_int_t values) noexcept {
			const internal::jsonifier_simd_int_t backslashes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'\\'>) };
			const internal::jsonifier_simd_int_t quotes{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<'"'>) };
			const internal::jsonifier_simd_int_t controlCeiling{ internal::simd::setValues<internal::jsonifier_simd_int_t>(internal::uint_c_v<0x20>) };
#if JSONIFIER_AVX || JSONIFIER_AVX2 || JSONIFIER_AVX512
			using mask_type = std::make_unsigned_t<decltype(internal::simd::opBitMask(internal::jsonifier_simd_int_t{}))>;
			const uint64_t nonAscii{ static_cast<uint64_t>(static_cast<mask_type>(internal::simd::opBitMask(values))) };
			const auto stopsAndHigh{ internal::simd::opOr(internal::simd::opOr(internal::simd::opCmpEqRaw(values, backslashes), internal::simd::opCmpEqRaw(values, quotes)),
				internal::simd::opCmpLtSignedRaw(values, controlCeiling)) };
			return { nonAscii, static_cast<uint64_t>(static_cast<mask_type>(internal::simd::opBitMask(stopsAndHigh))) & ~nonAscii };
#else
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

		template<bool allowNonAscii> JSONIFIER_INLINE uint64_t zeroCopyLength(internal::read_buffer_ptr stringStart) const noexcept {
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
