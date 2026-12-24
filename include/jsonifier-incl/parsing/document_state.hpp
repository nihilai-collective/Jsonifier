/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/document_state.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/field_index_map.hpp>
#include <jsonifier-incl/parsing/generic_tables.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	struct document_state {
		static constexpr uint8_t reverseEngageScore{ 4 };
		static constexpr uint8_t reverseMaxScore{ 8 };

		JSONIFIER_INLINE generic::parse_statuses advanceChild(read_structural_index_ptr childValue, uint64_t containerDepth, uint8_t closer,
			read_structural_index_ptr& next) noexcept {
			read_buffer_ptr base{ root };
			read_structural_index_ptr limit{ tapeEnd };
			read_structural_index_ptr position{ cursor };
			uint64_t currentDepth{ depth };
			if (currentDepth == containerDepth + 1 && limit - position > 2 && isCloser(base[position[0]]) && base[position[1]] == uint_c_v<','>) {
				next   = position + 2;
				cursor = position + 2;
				depth  = containerDepth;
				return generic::parse_statuses::success;
			}
			if (currentDepth == containerDepth) {
				if (position <= childValue) {
					position = skipValue(base, childValue, limit);
				}
			} else if (currentDepth > containerDepth) {
				position = finishToDepth(base, position, limit, currentDepth, containerDepth);
			}
			generic::parse_statuses error_code{ generic::parse_statuses::unexpected_token };
			if (position >= limit) [[unlikely]] {
				error_code = generic::parse_statuses::unexpected_end_of_input;
			} else if (const uint8_t separator = base[*position]; separator == uint_c_v<','>) [[likely]] {
				++position;
				next	   = position;
				error_code = position < limit ? generic::parse_statuses::success : generic::parse_statuses::unexpected_end_of_input;
			} else if (separator == closer) [[likely]] {
				++position;
				--currentDepth;
				next	   = nullptr;
				error_code = generic::parse_statuses::success;
			}
			cursor = position;
			depth  = currentDepth;
			return error_code;
		}

		JSONIFIER_INLINE bool advanceField(read_structural_index_ptr childValue, uint64_t containerDepth, read_structural_index_ptr& next) noexcept {
			read_structural_index_ptr position{ cursor };
			if (depth != containerDepth || position <= childValue) [[unlikely]] {
				return false;
			}
			if (position <= childValue + 1) [[likely]] {
				return stepToField(childValue + 1, next);
			}
			return stepToField(position, next);
		}

		JSONIFIER_INLINE bool stepToField(read_structural_index_ptr position, read_structural_index_ptr& next) noexcept {
			read_buffer_ptr base{ root };
			if (position + 2 >= tapeEnd) [[unlikely]] {
				return false;
			}
			if (base[position[0]] != uint_c_v<','> || base[position[1]] != uint_c_v<'"'> || base[position[2]] != uint_c_v<':'>) {
				return false;
			}
			next   = position + 1;
			cursor = position + 3;
			return true;
		}

		JSONIFIER_INLINE static unrestrict_t<read_structural_index_ptr> finishToDepth(read_buffer_ptr base, read_structural_index_ptr position, read_structural_index_ptr limit,
			uint64_t& currentDepth, uint64_t targetDepth) noexcept {
			int64_t localDepth{ static_cast<int64_t>(currentDepth) };
			const int64_t target{ static_cast<int64_t>(targetDepth) };
#if JSONIFIER_PLATFORM_LINUX && JSONIFIER_COMPILER_GCC
			while (localDepth > target && position < limit) {
				localDepth += depthDeltaTable[base[*position]];
				++position;
			}
#else
			if (localDepth > target) {
				if (localDepth == target + 1 && position < limit && base[*position] == uint_c_v<'}'>) {
					currentDepth = targetDepth;
					return position + 1;
				}
				while (limit - position >= 4) {
					const int64_t depth0{ localDepth + depthDeltaTable[base[position[0]]] };
					const int64_t depth1{ depth0 + depthDeltaTable[base[position[1]]] };
					const int64_t depth2{ depth1 + depthDeltaTable[base[position[2]]] };
					const int64_t depth3{ depth2 + depthDeltaTable[base[position[3]]] };
					if ((depth0 == target) | (depth1 == target) | (depth2 == target) | (depth3 == target)) {
						break;
					}
					localDepth = depth3;
					position += 4;
				}
				while (position < limit) {
					localDepth += depthDeltaTable[base[*position]];
					++position;
					if (localDepth <= target) {
						break;
					}
				}
			}
#endif
			currentDepth = static_cast<uint64_t>(localDepth);
			return position;
		}

		template<bool minified> JSONIFIER_INLINE bool keyMatches(read_structural_index_ptr iter, string_view key) const noexcept {
			const uint64_t keySize{ key.size() };
			const uint64_t span{ static_cast<uint64_t>(*(iter + 1) - *iter) };
			read_buffer_ptr keyStart{ root + *iter + 1 };
			if (span == keySize + 2) [[likely]] {
				return sameKeyBytes(keyStart, key.data(), keySize);
			}
			if constexpr (minified) {
				return false;
			} else {
				return span > keySize + 2 && keyStart[keySize] == uint_c_v<'"'> && sameKeyBytes(keyStart, key.data(), keySize);
			}
		}

		template<uint_types word_type> JSONIFIER_INLINE static word_type wordDifference(read_buffer_ptr lhs, const char* rhs, uint64_t offset) noexcept {
			return static_cast<word_type>(val_loader<word_type>::impl(lhs + offset) ^ val_loader<word_type>::impl(rhs + offset));
		}

#if JSONIFIER_AVX512 && JSONIFIER_COMPILER_GCC
		JSONIFIER_NOINLINE static bool sameLongKeyBytes(read_buffer_ptr lhs, const char* rhs, uint64_t length) noexcept {
#else
		JSONIFIER_INLINE static bool sameLongKeyBytes(read_buffer_ptr lhs, const char* rhs, uint64_t length) noexcept {
#endif
			return comparison::compare(lhs, rhs, length);
		}

		JSONIFIER_INLINE static bool sameKeyBytes(read_buffer_ptr lhs, const char* rhs, uint64_t length) noexcept {
			if (length >= 8) {
				if (length > 32) [[unlikely]] {
					return sameLongKeyBytes(lhs, rhs, length);
				}
				const uint64_t tail{ length - 8 };
				uint64_t difference{ wordDifference<uint64_t>(lhs, rhs, 0) | wordDifference<uint64_t>(lhs, rhs, tail) };
				if (length > 16) {
					difference |= wordDifference<uint64_t>(lhs, rhs, 8) | wordDifference<uint64_t>(lhs, rhs, tail - 8);
				}
				return difference == 0;
			}
			if (length >= 4) {
				return (wordDifference<uint32_t>(lhs, rhs, 0) | wordDifference<uint32_t>(lhs, rhs, length - 4)) == 0;
			}
			if (length >= 2) {
				return (wordDifference<uint16_t>(lhs, rhs, 0) | wordDifference<uint16_t>(lhs, rhs, length - 2)) == 0;
			}
			return length == 0 || *lhs == static_cast<uint8_t>(*rhs);
		}

		JSONIFIER_INLINE static unrestrict_t<read_structural_index_ptr> skipValue(read_buffer_ptr base, read_structural_index_ptr iter, read_structural_index_ptr limit) noexcept {
			if (!isOpener(base[*iter])) [[likely]] {
				return iter + 1;
			}
			int64_t openCount{ 1 };
			++iter;
#if !JSONIFIER_AVX512
			while (limit - iter >= 4) {
				const int64_t depth0{ openCount + depthDeltaTable[base[iter[0]]] };
				const int64_t depth1{ depth0 + depthDeltaTable[base[iter[1]]] };
				const int64_t depth2{ depth1 + depthDeltaTable[base[iter[2]]] };
				const int64_t depth3{ depth2 + depthDeltaTable[base[iter[3]]] };
				if ((depth0 == 0) | (depth1 == 0) | (depth2 == 0) | (depth3 == 0)) {
					return iter + (depth0 == 0 ? 1 : depth1 == 0 ? 2 : depth2 == 0 ? 3 : 4);
				}
				openCount = depth3;
				iter += 4;
			}
#endif
			while (iter < limit) {
				openCount += depthDeltaTable[base[*iter]];
				++iter;
				if (openCount == 0) {
					return iter;
				}
			}
			return limit;
		}

		JSONIFIER_INLINE bool keyHasEscape(read_structural_index_ptr iter) const noexcept {
			read_buffer_ptr keyStart{ root + *iter + 1 };
			read_buffer_ptr keyLimit{ root + *(iter + 1) };
			return keyLimit > keyStart && memchar<'\\', uint8_t>::impl(keyStart, static_cast<uint64_t>(keyLimit - keyStart));
		}

		JSONIFIER_INLINE unrestrict_t<read_structural_index_ptr> skipValue(read_structural_index_ptr iter) const noexcept {
			return skipValue(root, iter, tapeEnd);
		}

		template<bool minified> JSONIFIER_INLINE string_view rawKey(read_structural_index_ptr iter) const noexcept {
			read_buffer_ptr keyStart{ root + *iter + 1 };
			read_buffer_ptr keyEnd{ root + *(iter + 1) - 1 };
			if constexpr (!minified) {
				while (keyEnd > keyStart && *keyEnd != uint_c_v<'"'>) {
					--keyEnd;
				}
			}
			return string_view{ std::bit_cast<const char*>(keyStart), static_cast<uint64_t>(keyEnd - keyStart) };
		}

		JSONIFIER_INLINE bool unescapedKeyMatches(read_structural_index_ptr iter, string_view key) const noexcept {
			read_buffer_ptr keyStart{ root + *iter + 1 };
			char* unescaped{ arena->scratch() };
			char* const finish{ string_cascade::exact(keyStart, string_cascade::findClosingQuote(keyStart - 1, root + *(iter + 1)), end, unescaped) };
			return finish != nullptr && static_cast<uint64_t>(finish - unescaped) == key.size() && comparison::compare(unescaped, key.data(), key.size());
		}

		template<uint8_t value> JSONIFIER_INLINE bool charAt(read_structural_index_ptr iter) const noexcept {
			return root[*iter] == value;
		}

		JSONIFIER_INLINE uint8_t charAt(read_structural_index_ptr iter) const noexcept {
			return root[*iter];
		}

		JSONIFIER_INLINE void finishToDepth(uint64_t targetDepth) noexcept {
			uint64_t currentDepth{ depth };
			cursor = finishToDepth(root, cursor, tapeEnd, currentDepth, targetDepth);
			depth  = currentDepth;
		}

		JSONIFIER_INLINE void noteBackwardHit() noexcept {
			reverseScore += static_cast<uint8_t>(reverseScore < reverseMaxScore);
		}

		JSONIFIER_INLINE static bool isOpener(uint8_t c) noexcept {
			return (c | 0x20) == uint_c_v<'{'>;
		}

		JSONIFIER_INLINE static bool isCloser(uint8_t c) noexcept {
			return (c | 0x20) == uint_c_v<'}'>;
		}

		JSONIFIER_INLINE void noteForwardHit() noexcept {
			reverseScore -= static_cast<uint8_t>(reverseScore > 0);
		}

		JSONIFIER_INLINE bool reverseMode() const noexcept {
			return reverseScore >= reverseEngageScore;
		}

		read_structural_index_ptr tapeEnd{};
		read_structural_index_ptr cursor{};
		read_structural_index_ptr tape{};
		field_index_map* fieldIndex{};
		read_buffer_ptr root{};
		read_buffer_ptr end{};
		string_arena* arena{};
		int64_t bracketBalance{};
		uint64_t depth{};
		uint8_t reverseScore{};
	};

}
