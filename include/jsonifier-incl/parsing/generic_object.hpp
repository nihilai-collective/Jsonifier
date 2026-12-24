/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_object.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/generic_field.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::generic {

	template<bool minified> class generic_object {
	  public:
		using document_state = internal::document_state;
		using field			 = generic_field<minified>;
		using value			 = generic_value<minified>;

		class iterator {
		  public:
			using iterator_category = std::forward_iterator_tag;
			using value_type		= field;
			using difference_type	= ptrdiff_t;

			JSONIFIER_INLINE iterator() noexcept = default;

			JSONIFIER_INLINE iterator(document_state* docNew, internal::read_structural_index_ptr iterNew, uint64_t depthNew) noexcept
				: iter{ iterNew }, doc{ docNew }, depth{ depthNew } {
				validateFieldStart();
			}

			JSONIFIER_INLINE iterator& operator++() noexcept {
				if (error_code != parse_statuses::success) [[unlikely]] {
					iter = nullptr;
					return *this;
				}
				if (doc->advanceField(iter + 2, depth, iter)) [[likely]] {
					return *this;
				}
				error_code = doc->advanceChild(iter + 2, depth, internal::uint_c_v<'}'>, iter);
				validateFieldStart();
				return *this;
			}

			JSONIFIER_INLINE bool operator==(const iterator& other) const noexcept {
				return iter == other.iter;
			}

			JSONIFIER_INLINE field operator*() const noexcept {
				return field{ doc, iter, depth, error_code };
			}

		  protected:
			JSONIFIER_INLINE void validateFieldStart() noexcept {
				if (error_code == parse_statuses::success && iter) [[likely]] {
					if (!doc->template charAt<internal::uint_c_v<'"'>>(iter) || iter + 1 >= doc->tapeEnd || !doc->template charAt<internal::uint_c_v<':'>>(iter + 1)) [[unlikely]] {
						error_code = parse_statuses::unexpected_token;
					} else {
						doc->cursor = iter + 2;
					}
				}
			}

			internal::read_structural_index_ptr iter{};
			document_state* doc{};
			uint64_t depth{};
			parse_statuses error_code{ parse_statuses::success };
		};

#if JSONIFIER_PLATFORM_MAC && JSONIFIER_COMPILER_CLANG
		static constexpr uint32_t indexThreshold{ 16 };
#else
		static constexpr uint32_t indexThreshold{ 8 };
#endif
		static constexpr bool scansFieldsInline{ JSONIFIER_COMPILER_GCC && (JSONIFIER_AVX512 || !minified) };
		static constexpr uint16_t commaQuote{ 0x222C };
		static constexpr uint32_t wrapThreshold{ 2 };
		static constexpr uint32_t trailCapacity{ internal::field_trail::capacity };
		static constexpr int64_t ownerStride{ 8 };

		JSONIFIER_INLINE generic_object() noexcept = default;

		JSONIFIER_INLINE generic_object(document_state* docNew, internal::read_structural_index_ptr openNew, uint64_t depthNew) noexcept
			: open{ openNew }, doc{ docNew }, depth{ static_cast<uint32_t>(depthNew) } {
		}

		JSONIFIER_INLINE generic_object(parse_statuses errorCodeNew) noexcept : error_code{ errorCodeNew } {
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses countFields(uint64_t& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			out = 0;
			for (auto iter{ begin() }; iter != end(); ++iter) {
				if (const parse_statuses field_error_code = (*iter).error(); field_error_code != parse_statuses::success) [[unlikely]] {
					return field_error_code;
				}
				++out;
			}
			return parse_statuses::success;
		}

		JSONIFIER_INLINE iterator begin() const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return iterator{};
			}
			document_state* const state = doc;
			internal::read_structural_index_ptr position{ open + 1 };
			if (position < state->tapeEnd && state->template charAt<internal::uint_c_v<'}'>>(position)) {
				state->cursor = position + 1;
				state->depth  = depth - 1;
				return iterator{};
			}
			state->cursor = position;
			state->depth  = depth;
			if (position >= state->tapeEnd) [[unlikely]] {
				return iterator{};
			}
			return iterator{ state, position, depth };
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses rawJson(string_view& out) const noexcept {
			return value{ doc, open, depth - 1 }.rawJson(out);
		}

		JSONIFIER_INLINE value atPointer(string_view pointer) const noexcept {
			return value{ doc, open, depth - 1 }.atPointer(pointer);
		}

		JSONIFIER_INLINE value findFieldUnordered(string_view key) noexcept {
			value found{ error_code };
			if (error_code == parse_statuses::success) [[likely]] {
				settle();
				found = expectedField(key);
				if (found.error_code == parse_statuses::no_such_field) [[unlikely]] {
					found = indexedField(key);
				}
			}
			return found;
		}

		JSONIFIER_INLINE value operator[](string_view key) noexcept {
			return findFieldUnordered(key);
		}

		JSONIFIER_INLINE value findField(string_view key) noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return value{ error_code };
			}
			settle();
			if constexpr (scansFieldsInline) {
				internal::read_structural_index_ptr const scanStart{ doc->cursor };
				value found{ scanFields<false>(key, doc->tapeEnd) };
				if (found.error_code == parse_statuses::no_such_field) [[unlikely]] {
					found = escapeAwareRetryOutline(doc, open, depth, key, scanStart);
				}
				return found;
			}
			internal::read_structural_index_ptr position{ expectedPosition<true>(key) };
			parse_statuses status{ parse_statuses::success };
			if (position == nullptr) [[unlikely]] {
				status	 = laterField(doc, open, depth, key);
				position = doc->cursor;
			}
			return value{ doc, position, depth, status };
		}

		JSONIFIER_INLINE parse_statuses error() const noexcept {
			return error_code;
		}

		JSONIFIER_INLINE iterator end() const noexcept {
			return iterator{};
		}

	  protected:
		JSONIFIER_INLINE void recordField(internal::read_structural_index_ptr keyIter) const noexcept {
			document_state* const state = doc;
			internal::read_buffer_ptr keyStart{ state->root + *keyIter + 1 };
			internal::read_buffer_ptr keyEnd{ state->root + *(keyIter + 1) - 1 };
			if constexpr (!minified) {
				while (keyEnd > keyStart && *keyEnd != internal::uint_c_v<'"'>) {
					--keyEnd;
				}
			}
			const uint32_t object{ objectIndex() };
			state->fieldIndex->insert(internal::field_index_map::hashKey(keyStart, static_cast<uint64_t>(keyEnd - keyStart), object), object,
				static_cast<uint32_t>(keyIter - state->tape));
		}

		JSONIFIER_NOINLINE static parse_statuses laterField(document_state* docNew, internal::read_structural_index_ptr openNew, uint64_t depthNew, string_view key) noexcept {
			JSONIFIER_INDETERMINATE generic_object object{ docNew, openNew, depthNew };
			internal::read_structural_index_ptr const scanStart{ docNew->cursor };
			if constexpr (minified && std::endian::native == std::endian::little) {
				if (object.skimFields(key)) [[likely]] {
					return parse_statuses::success;
				}
			}
			value found{ object.template scanFields<false>(key, docNew->tapeEnd) };
			if (found.error_code == parse_statuses::no_such_field) [[unlikely]] {
				found = escapeAwareRetryOutline(docNew, openNew, depthNew, key, scanStart);
			}
			return found.error_code;
		}

		JSONIFIER_INLINE bool skimFields(string_view key) const noexcept {
			document_state* const state = doc;
			internal::read_buffer_ptr const root{ state->root };
			internal::read_structural_index_ptr const tapeEnd{ state->tapeEnd };
			internal::unrestrict_t<internal::read_structural_index_ptr> separator{ state->cursor };
			if (separator == open + 1) {
				if (tapeEnd - separator <= 3 || !state->template charAt<internal::uint_c_v<'"'>>(separator) || !state->template charAt<internal::uint_c_v<':'>>(separator + 1) || state->template keyMatches<minified>(separator, key)) [[unlikely]] {
					return false;
				}
				separator = state->skipValue(separator + 2);
			}
			JSONIFIER_ALIGNED_LOOP while (tapeEnd - separator > 4) {
				internal::read_buffer_ptr const separatorText{ root + separator[0] };
				const uint16_t colonText{ internal::val_loader<uint16_t>::impl(root + separator[2]) };
				if (internal::val_loader<uint16_t>::impl(separatorText) != commaQuote || static_cast<uint8_t>(colonText) != internal::uint_c_v<':'>) [[unlikely]] {
					break;
				}
				if (separator[2] - separator[0] == key.size() + 3 && document_state::sameKeyBytes(separatorText + 2, key.data(), key.size())) [[unlikely]] {
					state->cursor = separator + 3;
					return true;
				}
				if (document_state::isOpener(static_cast<uint8_t>(colonText >> 8))) [[unlikely]] {
					separator = state->skipValue(separator + 3);
				} else {
					separator += 4;
				}
			}
			state->cursor = separator;
			return false;
		}

		template<bool ordered> JSONIFIER_INLINE internal::unrestrict_t<internal::read_structural_index_ptr> expectedPosition(string_view key) const noexcept {
			document_state* const state = doc;
			internal::read_structural_index_ptr candidate{ state->cursor };
			if (state->tapeEnd - candidate <= 2) [[unlikely]] {
				return nullptr;
			}
			internal::read_buffer_ptr const separator{ state->root + *candidate };
			if constexpr (minified && std::endian::native == std::endian::little) {
				if (internal::val_loader<uint16_t>::impl(separator) == commaQuote) [[likely]] {
					if (static_cast<uint64_t>(candidate[2] - *candidate) == key.size() + 3 && separator[key.size() + 3] == internal::uint_c_v<':'> &&
						document_state::sameKeyBytes(separator + 2, key.data(), key.size())) [[likely]] {
						state->cursor = candidate + 3;
						return candidate + 3;
					}
					return nullptr;
				}
			}
			const bool afterComma{ *separator == internal::uint_c_v<','> };
			if constexpr (ordered) {
				if (!afterComma && candidate != open + 1) [[unlikely]] {
					return nullptr;
				}
			}
			internal::read_structural_index_ptr const keyIter{ candidate + afterComma };
			if (state->template charAt<internal::uint_c_v<'"'>>(keyIter) && state->template charAt<internal::uint_c_v<':'>>(keyIter + 1) &&
				state->template keyMatches<minified>(keyIter, key)) [[likely]] {
				state->cursor = keyIter + 2;
				return keyIter + 2;
			}
			return nullptr;
		}

		JSONIFIER_INLINE value expectedField(string_view key) const noexcept {
			internal::read_structural_index_ptr const position{ expectedPosition<false>(key) };
			return value{ doc, position, depth, position == nullptr ? parse_statuses::no_such_field : parse_statuses::success };
		}

		JSONIFIER_INLINE value extendTrail(string_view key, internal::read_structural_index_ptr resumePoint, bool resumed, internal::read_structural_index_ptr stop) noexcept {
			document_state* const state = doc;
			internal::read_structural_index_ptr tapeEnd{ state->tapeEnd };
			internal::field_trail& trail{ state->fieldIndex->trail(depth) };
			trail.claim(objectIndex());
			internal::read_structural_index_ptr cursor{ trailCount == 0 ? open + 1 : state->skipValue(state->tape + trailEntry(trailCount - 1u) + 2) };
			while (cursor < stop) {
				const uint8_t current{ state->charAt(cursor) };
				if (current == internal::uint_c_v<'}'>) {
					trailComplete = true;
					return value{ parse_statuses::no_such_field };
				}
				if (current == internal::uint_c_v<','>) {
					++cursor;
					continue;
				}
				if (current == internal::uint_c_v<'"'> && cursor + 1 < tapeEnd && state->template charAt<internal::uint_c_v<':'>>(cursor + 1)) [[likely]] {
					if (trailCount == trailCapacity) {
						trailOverflow = true;
						return value{ parse_statuses::no_such_field };
					}
					trail[trailCount] = static_cast<uint32_t>(cursor - state->tape);
					++trailCount;
					if (state->template keyMatches<minified>(cursor, key)) {
						return trailHit(cursor, resumePoint, resumed);
					}
					cursor += 2;
				}
				cursor = state->skipValue(cursor);
			}
			trailOverflow = stop == tapeEnd;
			return value{ parse_statuses::no_such_field };
		}

		JSONIFIER_INLINE void indexAllFields() const noexcept {
			document_state* const state = doc;
			internal::read_structural_index_ptr cursor{ open + 1 };
			internal::read_structural_index_ptr tapeEnd{ state->tapeEnd };
			while (cursor < tapeEnd) {
				const uint8_t current{ state->charAt(cursor) };
				if (current == internal::uint_c_v<'}'>) {
					return;
				}
				if (current == internal::uint_c_v<','>) {
					++cursor;
					continue;
				}
				if (current == internal::uint_c_v<'"'> && cursor + 1 < tapeEnd && state->template charAt<internal::uint_c_v<':'>>(cursor + 1)) [[likely]] {
					recordField(cursor);
					cursor += 2;
				}
				cursor = state->skipValue(cursor);
			}
		}

		template<bool escapeAware> JSONIFIER_INLINE value scanFields(string_view key, internal::read_structural_index_ptr stop) noexcept {
			document_state* const state = doc;
			internal::read_structural_index_ptr cursor{ state->cursor };
			internal::read_structural_index_ptr tapeEnd{ state->tapeEnd };
			uint32_t skipped{ skippedKeys };
			parse_statuses status{ parse_statuses::no_such_field };
			if (cursor < stop) {
				if (state->template charAt<internal::uint_c_v<','>>(cursor)) [[likely]] {
					++cursor;
				} else if (cursor > open + 1 && state->template charAt<internal::uint_c_v<':'>>(cursor - 1)) {
					cursor = state->skipValue(cursor);
					if (cursor < stop && state->template charAt<internal::uint_c_v<','>>(cursor)) {
						++cursor;
					}
				}
			}
			while (cursor < stop) {
				const uint8_t current{ state->charAt(cursor) };
				if (current != internal::uint_c_v<'"'> || cursor + 1 >= tapeEnd || !state->template charAt<internal::uint_c_v<':'>>(cursor + 1)) [[unlikely]] {
					status = current == internal::uint_c_v<'}'> ? parse_statuses::no_such_field : parse_statuses::unexpected_token;
					break;
				}
				bool matched{};
				if constexpr (escapeAware) {
					matched = static_cast<uint64_t>(*(cursor + 1) - *cursor) > key.size() + 2 && state->keyHasEscape(cursor) && state->unescapedKeyMatches(cursor, key);
				} else {
					matched = state->template keyMatches<minified>(cursor, key);
				}
				if (matched) {
					state->cursor = cursor + 2;
					skippedKeys	  = skipped;
					return value{ state, cursor + 2, depth };
				}
				++skipped;
				cursor = state->skipValue(cursor + 2);
				if (cursor >= stop) {
					break;
				}
				const uint8_t separator{ state->charAt(cursor) };
				if (separator != internal::uint_c_v<','>) [[unlikely]] {
					status = separator == internal::uint_c_v<'}'> ? parse_statuses::no_such_field : parse_statuses::unexpected_token;
					break;
				}
				++cursor;
			}
			state->cursor = cursor;
			skippedKeys	  = skipped;
			return value{ status == parse_statuses::no_such_field && cursor >= tapeEnd ? parse_statuses::missing_object_end : status };
		}

		JSONIFIER_INLINE value trailHit(internal::read_structural_index_ptr keyIter, internal::read_structural_index_ptr resumePoint, bool resumed) const noexcept {
			if (resumed) {
				if (keyIter < resumePoint) {
					doc->noteBackwardHit();
				} else {
					doc->noteForwardHit();
				}
			}
			doc->cursor = keyIter + 2;
			return value{ doc, keyIter + 2, depth };
		}

		JSONIFIER_INLINE value trailLookup(string_view key, internal::read_structural_index_ptr resumePoint, bool resumed) noexcept {
			document_state* const state = doc;
			for (uint32_t x{ 0 }; x < trailCount; ++x) {
				internal::read_structural_index_ptr keyIter{ state->tape + trailEntry(x) };
				if (state->template keyMatches<minified>(keyIter, key)) {
					return trailHit(keyIter, resumePoint, resumed);
				}
			}
			if (!trailComplete) {
				value found{ extendTrail(key, resumePoint, resumed, state->tapeEnd) };
				if (found.error_code == parse_statuses::success || trailOverflow) {
					return found;
				}
			}
			if (!escapeFree) {
				return escapedTrailLookup(key, resumePoint, resumed);
			}
			state->cursor = resumePoint;
			return value{ parse_statuses::no_such_field };
		}

		JSONIFIER_NOINLINE_LINUX_GCC value escapedTrailLookup(string_view key, internal::read_structural_index_ptr resumePoint, bool resumed) noexcept {
			document_state* const state = doc;
			bool sawEscape{};
			for (uint32_t x{ 0 }; x < trailCount; ++x) {
				internal::read_structural_index_ptr keyIter{ state->tape + trailEntry(x) };
				if (state->keyHasEscape(keyIter)) {
					sawEscape = true;
					if (state->unescapedKeyMatches(keyIter, key)) {
						return trailHit(keyIter, resumePoint, resumed);
					}
				}
			}
			escapeFree	  = !sawEscape;
			state->cursor = resumePoint;
			return value{ parse_statuses::no_such_field };
		}

		JSONIFIER_INLINE value indexedField(string_view key) noexcept {
			document_state* const state = doc;
			internal::read_structural_index_ptr resumePoint{ state->cursor };
			value found{ parse_statuses::no_such_field };
			if (!indexed) {
				if (!indexEarned) {
					reclaimTrail();
					const bool resumed{ resumePoint != open + 1 };
					if (!trailOverflow) {
						if (trailCount == 0 && !trailComplete && !(resumed && state->reverseMode())) {
							const uint32_t skippedBefore{ skippedKeys };
							found = scanFields<false>(key, state->tapeEnd);
							if (found.error_code != parse_statuses::no_such_field) {
								if (found.error_code == parse_statuses::success && resumed) {
									state->noteForwardHit();
								}
								return found;
							}
							if (!resumed) {
								if (!escapeFree) {
									noteKeyEscapes(state->cursor);
								}
								return escapeAwareRetry(key, resumePoint);
							}
							if (skippedKeys != skippedBefore) {
								found = wrapAfterForwardMiss(key, resumePoint);
								return found;
							}
						}
						found = trailLookup(key, resumePoint, resumed);
						if (!trailOverflow) {
							return found;
						}
						state->cursor = resumePoint;
					}
					if (resumed && state->reverseMode()) {
						found = scanBeforeResume(key, resumePoint);
						if (found.error_code == parse_statuses::no_such_field) {
							state->cursor = resumePoint;
							found		  = scanFields<false>(key, state->tapeEnd);
							if (found.error_code == parse_statuses::success) {
								state->noteForwardHit();
							}
						}
					} else {
						found = scanFields<false>(key, state->tapeEnd);
						if (found.error_code == parse_statuses::success) {
							if (resumed) {
								state->noteForwardHit();
							}
						} else if (found.error_code == parse_statuses::no_such_field && resumed) {
							found = scanBeforeResume(key, resumePoint);
						}
					}
					if (found.error_code == parse_statuses::no_such_field) {
						found = escapeAwareRetry(key, resumePoint);
					}
					return found;
				}
			}
			found = hashedField(key, resumePoint);
			return found;
		}

		JSONIFIER_NOINLINE_LINUX_GCC value hashedField(string_view key, internal::read_structural_index_ptr resumePoint) noexcept {
			document_state* const state = doc;
			value found{ parse_statuses::no_such_field };
			if (!indexed) {
				indexAllFields();
				indexed = true;
			}
			const uint32_t object{ objectIndex() };
			const uint64_t hash{ internal::field_index_map::hashKey(std::bit_cast<internal::read_buffer_ptr>(key.data()), key.size(), object) };
			const uint32_t hit = state->fieldIndex->template find<minified, internal::key_matcher>(hash, object, state, key);
			if (hit != internal::field_index_map::npos) {
				state->cursor = state->tape + hit + 2;
				found		  = value{ state, state->cursor, depth };
			}
			if (found.error_code == parse_statuses::no_such_field) {
				found = escapeAwareRetry(key, resumePoint);
			}
			return found;
		}

		JSONIFIER_INLINE value wrapAfterForwardMiss(string_view key, internal::read_structural_index_ptr resumePoint) noexcept {
			if (!escapeFree) {
				noteKeyEscapes(doc->cursor);
			}
			value found{ extendTrail(key, resumePoint, true, resumePoint) };
			if (trailOverflow) {
				found = scanBeforeResume(key, resumePoint);
			}
			if (found.error_code == parse_statuses::no_such_field) {
				found = escapeAwareRetry(key, resumePoint);
			}
			return found;
		}

		JSONIFIER_NOINLINE_LINUX_GCC value escapeAwareRetry(string_view key, internal::read_structural_index_ptr restorePoint) noexcept {
			if (escapeFree) {
				doc->cursor = restorePoint;
				return value{ parse_statuses::no_such_field };
			}
			doc->cursor = open + 1;
			value found{ scanFields<true>(key, doc->tapeEnd) };
			if (found.error_code == parse_statuses::no_such_field) {
				doc->cursor = restorePoint;
			}
			return found;
		}

		JSONIFIER_COLD static value escapeAwareRetryOutline(document_state* docNew, internal::read_structural_index_ptr openNew, uint64_t depthNew, string_view key,
			internal::read_structural_index_ptr scanStart) noexcept {
			JSONIFIER_INDETERMINATE generic_object object{ docNew, openNew, depthNew };
			internal::read_structural_index_ptr const closer{ docNew->cursor };
			value found{ parse_statuses::no_such_field };
			if (object.keyBackslashWithin(scanStart, closer)) {
				docNew->cursor = scanStart;
				found		   = object.template scanFields<true>(key, docNew->tapeEnd);
				if (found.error_code == parse_statuses::no_such_field) {
					docNew->cursor = closer;
				}
			}
			return found;
		}

		JSONIFIER_NOINLINE_LINUX_GCC void noteKeyEscapes(internal::read_structural_index_ptr closer) noexcept {
			escapeFree = !keyBackslashWithin(open, closer);
		}

		JSONIFIER_INLINE bool keyBackslashWithin(internal::read_structural_index_ptr first, internal::read_structural_index_ptr closer) const noexcept {
			internal::read_buffer_ptr const root{ doc->root };
			internal::read_buffer_ptr const spanEnd{ root + *closer };
			internal::read_structural_index_ptr owner{ first };
			internal::read_buffer_ptr searchFrom{ root + *first };
			while (searchFrom < spanEnd) {
				internal::read_buffer_ptr const backslashAt{ internal::memchar<'\\', uint8_t>::impl(searchFrom, static_cast<uint64_t>(spanEnd - searchFrom)) };
				if (backslashAt == nullptr) {
					return false;
				}
				const uint64_t backslash{ static_cast<uint64_t>(backslashAt - root) };
				while (closer - owner > ownerStride && owner[ownerStride] <= backslash) {
					owner += ownerStride;
				}
				while (owner[1] <= backslash) {
					++owner;
				}
				if (doc->template charAt<internal::uint_c_v<':'>>(owner + 1)) {
					return true;
				}
				searchFrom = root + *(owner + 1);
			}
			return false;
		}

		JSONIFIER_INLINE value scanBeforeResume(string_view key, internal::read_structural_index_ptr resumePoint) noexcept {
			doc->cursor = open + 1;
			value found{ scanFields<false>(key, resumePoint) };
			wrapCount += wrapCount < wrapThreshold;
			indexEarned = wrapCount >= wrapThreshold && skippedKeys >= indexThreshold;
			if (found.error_code == parse_statuses::success) {
				doc->noteBackwardHit();
			}
			return found;
		}

		JSONIFIER_INLINE uint32_t trailEntry(uint32_t index) const noexcept {
			return doc->fieldIndex->trail(depth)[index];
		}

		JSONIFIER_INLINE void reclaimTrail() noexcept {
			if (trailCount != 0 && !doc->fieldIndex->trail(depth).ownedBy(objectIndex())) [[unlikely]] {
				trailCount	  = 0;
				trailComplete = false;
			}
		}

		JSONIFIER_INLINE uint32_t objectIndex() const noexcept {
			return static_cast<uint32_t>(open - doc->tape);
		}

		JSONIFIER_INLINE void settle() const noexcept {
			if (doc->depth != depth) [[unlikely]] {
				if (doc->depth > depth) {
					doc->finishToDepth(depth);
				}
				if (doc->depth != depth) {
					rewind();
				}
			}
		}

		JSONIFIER_INLINE void rewind() const noexcept {
			doc->cursor = open + 1;
			doc->depth	= depth;
		}

		internal::read_structural_index_ptr open{};
		document_state* doc{};
		uint32_t skippedKeys{};
		uint32_t depth{};
		parse_statuses error_code{ parse_statuses::success };
		uint8_t trailCount{};
		uint8_t wrapCount{};
		bool trailComplete{};
		bool trailOverflow{};
		bool indexEarned{};
		bool escapeFree{};
		bool indexed{};
	};

}
