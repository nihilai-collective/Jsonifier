/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/validator.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/utility.hpp>
#include <jsonifier-incl/utilities/string_utils.hpp>
#include <jsonifier-incl/utilities/json_iterator.hpp>
#include <jsonifier-incl/parsing/validation_scanner.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<pointer_types value_type> JSONIFIER_INLINE unrestrict_t<read_buffer_ptr> getBeginIter(value_type value) noexcept {
		return std::bit_cast<read_buffer_ptr>(value);
	}

	template<data_accessible_types value_type> JSONIFIER_INLINE unrestrict_t<read_buffer_ptr> getBeginIter(value_type& value) noexcept {
		return std::bit_cast<read_buffer_ptr>(value.data());
	}

	template<pointer_types value_type> JSONIFIER_INLINE unrestrict_t<read_buffer_ptr> getEndIter(value_type value) noexcept {
		return std::bit_cast<read_buffer_ptr>(value + strLen(value));
	}

	template<data_accessible_types value_type> JSONIFIER_INLINE unrestrict_t<read_buffer_ptr> getEndIter(value_type& value) noexcept {
		return std::bit_cast<read_buffer_ptr>(value.data() + value.size());
	}

	template<typename derived_type_new> struct validator {
		using derived_type = derived_type_new;

		static constexpr parse_options optionsVal{};

		using cursor = json_cursor<optionsVal, unrestrict_t<write_structural_index_ptr>>;

		template<string_types string_type> inline bool validateJson(string_type&& in) noexcept {
			auto rootIter{ getBeginIter(in) };
			auto endIter{ getEndIter(in) };
			if (validation_scanner::impl(rootIter, static_cast<uint64_t>(endIter - rootIter))) [[likely]] {
				derivedRef.lastError.clear();
				return true;
			}
			derivedRef.section.template reset<optionsVal.minified>(rootIter, static_cast<uint64_t>(endIter - rootIter));
			parse_context<optionsVal, unrestrict_t<write_structural_index_ptr>, remove_reference_t<decltype(derivedRef.stringBuffer)>> context{ &derivedRef.stringBuffer,
				&derivedRef.lastError, rootIter, endIter, derivedRef.section.end() };
			auto newSize{ static_cast<uint64_t>(endIter - rootIter) / 2 };
			if (derivedRef.stringBuffer.size() < newSize) {
				derivedRef.stringBuffer.resize(newSize);
			}
			derivedRef.lastError.clear();
			write_structural_index_ptr iter{ derivedRef.section.begin() };
			if (!cursor::anyInput(iter, context)) {
				return false;
			}
			if (!validateUtf8(rootIter, static_cast<uint64_t>(endIter - rootIter))) [[unlikely]] {
				return context.template reject<parse_statuses::invalid_string_characters>(findInvalidUtf8(rootIter, endIter));
			}
			write_structural_index_ptr iterNew{ impl(iter, 0, context) };
			if (!iterNew) {
				return false;
			}
			static_cast<void>(cursor::checkIfDone(iterNew, context));
			return !derivedRef.lastError.hasError();
		}

	  protected:
		inline validator() noexcept					 = default;
		validator& operator=(validator&& other)		 = delete;
		validator(validator&& other)				 = delete;
		validator& operator=(const validator& other) = delete;
		validator(const validator& other)			 = delete;

		template<parse_statuses status, typename context_type>
		JSONIFIER_COLD static unrestrict_t<write_structural_index_ptr> fail(read_buffer_ptr errorPos, context_type& context) noexcept {
			static_cast<void>(context.template reject<status>(errorPos));
			return nullptr;
		}

		JSONIFIER_COLD static unrestrict_t<read_buffer_ptr> findInvalidUtf8(read_buffer_ptr rootIter, read_buffer_ptr endIter) noexcept {
			unrestrict_t<read_buffer_ptr> iter{ rootIter };
			while (iter < endIter) {
				const uint64_t leadingOnes{ static_cast<uint64_t>(std::countl_one(static_cast<uint8_t>(*iter))) };
				const uint64_t length{ std::min(std::max(leadingOnes, static_cast<uint64_t>(1)), static_cast<uint64_t>(endIter - iter)) };
				if (leadingOnes != 0 && !validateUtf8(iter, length)) {
					return iter;
				}
				iter += length;
			}
			return endIter;
		}

		template<typename context_type>
		inline static unrestrict_t<write_structural_index_ptr> impl(write_structural_index_ptr iter, uint64_t depth, context_type& context) noexcept {
			if (!cursor::notAtEnd(iter, context)) {
				return fail<parse_statuses::unexpected_end_of_input>(context.stringEnd, context);
			}
			const auto c{ *cursor::valuePtr(iter, context) };
			if (c == uint_c_v<'{'>) {
				return validateObject(iter, depth, context);
			} else if (c == uint_c_v<'['>) {
				return validateArray(iter, depth, context);
			} else if (c == uint_c_v<'"'>) {
				return validateString(iter, context);
			} else if (numberTable[static_cast<uint64_t>(c)]) {
				return validateNumber(iter, context);
			} else if (boolTable[static_cast<uint64_t>(c)]) {
				return validateBool(iter, context);
			} else if (c == uint_c_v<'n'>) {
				return validateNull(iter, context);
			} else {
				return fail<parse_statuses::unexpected_token>(cursor::valuePtr(iter, context), context);
			}
		}

		template<typename context_type> JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> scalarBound(write_structural_index_ptr nextIter, context_type& context) noexcept {
			return cursor::notAtEnd(nextIter, context) ? cursor::valuePtr(nextIter, context) : context.stringEnd;
		}

		template<typename context_type>
		inline static unrestrict_t<write_structural_index_ptr> validateObject(write_structural_index_ptr iter, uint64_t depth, context_type& context) noexcept {
			if (!(cursor::checkDepth(iter, depth, context) && cursor::template checkChar<'{'>(iter, context))) [[unlikely]] {
				return nullptr;
			}
			++iter;
			if (cursor::template checkChar<'}'>(iter, context)) [[unlikely]] {
				return ++iter;
			}
			while (cursor::notAtEnd(iter, context)) {
				iter = validateString(iter, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if (!cursor::template checkChar<':'>(iter, context)) [[unlikely]] {
					return fail<parse_statuses::missing_colon>(scalarBound(iter, context), context);
				}
				++iter;
				iter = validator<derived_type_new>::impl(iter, depth + 1, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if (cursor::template checkChar<','>(iter, context)) [[likely]] {
					++iter;
				} else if (cursor::template checkChar<'}'>(iter, context)) {
					return ++iter;
				} else if (cursor::notAtEnd(iter, context)) {
					return fail<parse_statuses::missing_comma>(scalarBound(iter, context), context);
				} else {
					return fail<parse_statuses::missing_object_end>(context.stringEnd, context);
				}
			}
			return fail<parse_statuses::missing_object_end>(context.stringEnd, context);
		}

		template<typename context_type>
		inline static unrestrict_t<write_structural_index_ptr> validateArray(write_structural_index_ptr iter, uint64_t depth, context_type& context) noexcept {
			if (!(cursor::checkDepth(iter, depth, context) && cursor::template checkChar<'['>(iter, context))) [[unlikely]] {
				return nullptr;
			}
			++iter;
			if (cursor::template checkChar<']'>(iter, context)) [[unlikely]] {
				return ++iter;
			}
			while (cursor::notAtEnd(iter, context)) {
				iter = validator<derived_type_new>::impl(iter, depth + 1, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if (cursor::template checkChar<','>(iter, context)) [[likely]] {
					++iter;
				} else if (cursor::template checkChar<']'>(iter, context)) {
					return ++iter;
				} else if (cursor::notAtEnd(iter, context)) {
					return fail<parse_statuses::missing_comma>(scalarBound(iter, context), context);
				} else {
					return fail<parse_statuses::missing_array_end>(context.stringEnd, context);
				}
			}
			return fail<parse_statuses::missing_array_end>(context.stringEnd, context);
		}

		template<typename context_type>
		JSONIFIER_INLINE static unrestrict_t<write_structural_index_ptr> validateString(write_structural_index_ptr iter, context_type& context) noexcept {
			if (!cursor::template checkChar<'"'>(iter, context)) [[unlikely]] {
				return fail<parse_statuses::missing_key_start>(scalarBound(iter, context), context);
			}
			const auto contentPtr{ cursor::valuePtr(iter, context) + 1 };
			++iter;
			const auto bound{ scalarBound(iter, context) };
			auto ptr{ contentPtr };
			bool found{ false };
			if constexpr (std::endian::native == std::endian::little) {
				while (bound - ptr >= 8) {
					uint64_t chunk{ val_loader<uint64_t>::impl(ptr) };
					const uint64_t quotes{ chunk ^ 0x2222222222222222ull };
					const uint64_t backslashes{ chunk ^ 0x5C5C5C5C5C5C5C5Cull };
					const uint64_t flagged{ (((quotes - 0x0101010101010101ull) & ~quotes) | ((backslashes - 0x0101010101010101ull) & ~backslashes) |
												((chunk - 0x2020202020202020ull) & ~chunk)) &
						0x8080808080808080ull };
					if (flagged != 0) {
						ptr += static_cast<uint64_t>(simd::countrZeroUnsafe(flagged)) >> 3;
						found = true;
						break;
					}
					ptr += 8;
				}
			}
			if (!found) {
				while (ptr < bound && *ptr != uint_c_v<'"'> && *ptr != uint_c_v<'\\'> && *ptr >= 0x20) {
					++ptr;
				}
				if (ptr >= bound) [[unlikely]] {
					return fail<parse_statuses::unexpected_end_of_input>(contentPtr - 1, context);
				}
			}
			if (*ptr == uint_c_v<'"'>) [[likely]] {
				return onlyWhitespace(ptr + 1, bound) ? iter : fail<parse_statuses::unexpected_token>(ptr + 1, context);
			}
			if (*ptr < 0x20) [[unlikely]] {
				return fail<parse_statuses::invalid_string_characters>(ptr, context);
			}

			auto& scratch{ context.getStringBuffer() };
			const auto needed{ static_cast<uint64_t>(bound - contentPtr) + cascadeWidestBytes };
			if (scratch.size() < needed) [[unlikely]] {
				scratch.resize(needed);
			}
			const auto result{ string_cascade::open(contentPtr, bound, scratch.data()) };
			if (result.outLength == std::numeric_limits<uint64_t>::max()) [[unlikely]] {
				return fail<parse_statuses::invalid_string_characters>(ptr, context);
			}
			return onlyWhitespace(contentPtr + result.rawLength + 1, bound) ? iter : fail<parse_statuses::unexpected_token>(contentPtr + result.rawLength + 1, context);
		}

		template<typename context_type>
		JSONIFIER_INLINE static unrestrict_t<write_structural_index_ptr> validateNumber(write_structural_index_ptr iter, context_type& context) noexcept {
			auto newPtr{ cursor::valuePtr(iter, context) };
			++iter;
			const auto bound{ scalarBound(iter, context) };
			const auto readEnd{ context.stringEnd };
			consumeChar(uint_c_v<'-'>, newPtr, bound);
			if (consumeChar(uint_c_v<'0'>, newPtr, bound)) {
				if (newPtr < bound && isDigit(static_cast<uint8_t>(*newPtr))) [[unlikely]] {
					return fail<parse_statuses::invalid_number_value>(newPtr, context);
				}
			} else if (!consumeDigits(newPtr, bound, readEnd)) [[unlikely]] {
				return fail<parse_statuses::invalid_number_value>(newPtr, context);
			}
			if (consumeChar(uint_c_v<'.'>, newPtr, bound) && !consumeDigits(newPtr, bound, readEnd)) [[unlikely]] {
				return fail<parse_statuses::invalid_number_value>(newPtr, context);
			}
			if (consumeChar(uint_c_v<'e'>, newPtr, bound) || consumeChar(uint_c_v<'E'>, newPtr, bound)) {
				if (!consumeChar(uint_c_v<'-'>, newPtr, bound)) {
					consumeChar(uint_c_v<'+'>, newPtr, bound);
				}
				if (!consumeDigits(newPtr, bound, readEnd)) [[unlikely]] {
					return fail<parse_statuses::invalid_number_value>(newPtr, context);
				}
			}
			return onlyWhitespace(newPtr, bound) ? iter : fail<parse_statuses::invalid_number_value>(newPtr, context);
		}

		template<typename context_type>
		JSONIFIER_INLINE static unrestrict_t<write_structural_index_ptr> validateBool(write_structural_index_ptr iter, context_type& context) noexcept {
			const auto newPtr{ cursor::valuePtr(iter, context) };
			if (!internal::validateBool(newPtr, context.stringEnd)) [[unlikely]] {
				return fail<parse_statuses::invalid_bool_value>(newPtr, context);
			}
			++iter;
			const auto literalEnd{ newPtr + (*newPtr == uint_c_v<'t'> ? 4 : 5) };
			return onlyWhitespace(literalEnd, scalarBound(iter, context)) ? iter : fail<parse_statuses::invalid_bool_value>(literalEnd, context);
		}

		template<typename context_type>
		JSONIFIER_INLINE static unrestrict_t<write_structural_index_ptr> validateNull(write_structural_index_ptr iter, context_type& context) noexcept {
			const auto newPtr{ cursor::valuePtr(iter, context) };
			if (!internal::validateNull(newPtr, context.stringEnd)) [[unlikely]] {
				return fail<parse_statuses::invalid_null_value>(newPtr, context);
			}
			++iter;
			return onlyWhitespace(newPtr + 4, scalarBound(iter, context)) ? iter : fail<parse_statuses::invalid_null_value>(newPtr + 4, context);
		}

		JSONIFIER_INLINE static bool consumeDigits(read_buffer_ptr& newerPtr, read_buffer_ptr bound, read_buffer_ptr readEnd) noexcept {
			const auto start{ newerPtr };
			if constexpr (std::endian::native == std::endian::little) {
				while (readEnd - newerPtr >= 8) {
					uint64_t chunk{ val_loader<uint64_t>::impl(newerPtr) };
					chunk ^= 0x3030303030303030ull;
					uint64_t nonDigits{ ((chunk + 0x7676767676767676ull) | chunk) & 0x8080808080808080ull };
					const auto remaining{ bound - newerPtr };
					if (remaining < 8) {
						nonDigits |= 0x80ull << (remaining * 8);
					}
					if (nonDigits != 0) {
						newerPtr += static_cast<uint64_t>(simd::countrZeroUnsafe(nonDigits)) >> 3;
						return newerPtr != start;
					}
					newerPtr += 8;
				}
			}
			while (newerPtr < bound && isDigit(static_cast<uint8_t>(*newerPtr))) {
				++newerPtr;
			}
			return newerPtr != start;
		}

		JSONIFIER_INLINE static bool consumeChar(uint8_t expected, read_buffer_ptr& newerPtr, read_buffer_ptr bound) noexcept {
			if (newerPtr < bound && *newerPtr == expected) {
				++newerPtr;
				return true;
			}
			return false;
		}

		JSONIFIER_INLINE static bool onlyWhitespace(read_buffer_ptr ptr, read_buffer_ptr bound) noexcept {
			if (ptr == bound) [[likely]] {
				return true;
			}
			for (; ptr < bound; ++ptr) {
				if (*ptr != uint_c_v<' '> && *ptr != uint_c_v<'\t'> && *ptr != uint_c_v<'\n'> && *ptr != uint_c_v<'\r'>) {
					return false;
				}
			}
			return true;
		}

		inline ~validator() noexcept = default;

		derived_type& __restrict derivedRef{ *static_cast<derived_type*>(this) };
	};

}
