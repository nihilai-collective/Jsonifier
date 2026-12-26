/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/parse_impl.hpp
 */
#pragma once

#include <jsonifier-incl/core/defines.hpp>

#include <jsonifier-incl/utilities/number_utils.hpp>
#include <jsonifier-incl/utilities/string_utils.hpp>
#include <jsonifier-incl/parsing/parser.hpp>

namespace jsonifier::internal {

#if JSONIFIER_COMPILER_MSVC
	enum class parse_results : uint8_t {
		active_member,
		inactive_member,
		ended,
		failed,
	};
#else
	enum class parse_results : uint8_t {
		inactive_member,
		active_member,
		realigned,
		ended,
		failed,
	};

	template<typename iterator_type> struct parse_step {
		iterator_type iter;
		parse_results parse_result;
		uint32_t resumeIndex{};
	};

	inline constexpr uint64_t maxRealignGap{ 2 };

	template<uint64_t index, typename iterator_type> JSONIFIER_INLINE constexpr void realignAfter(parse_step<iterator_type>& step, const uint64_t matchedIndex) noexcept {
		if (step.parse_result == parse_results::active_member && matchedIndex - index - 1 < maxRealignGap) {
			step.parse_result = parse_results::realigned;
			step.resumeIndex  = static_cast<uint32_t>(matchedIndex + 1);
		}
	}

	template<typename iterator_type> JSONIFIER_INLINE constexpr void realignAfter(parse_step<iterator_type>& step, const uint64_t index, const uint64_t matchedIndex) noexcept {
		if (step.parse_result == parse_results::active_member && matchedIndex - index - 1 < maxRealignGap) {
			step.parse_result = parse_results::realigned;
			step.resumeIndex  = static_cast<uint32_t>(matchedIndex + 1);
		}
	}
#endif

	template<uint64_t index, typename literal_type> consteval auto makeMemberLiteralNew(const literal_type& keyLiteral) noexcept {
		if constexpr (index > 0) {
			return string_literal{ "," } + string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
		} else {
			return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
		}
	}

	template<typename literal_type> consteval auto makeQuotedKeyLiteral(const literal_type& keyLiteral) noexcept {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" };
	}

	template<typename literal_type> consteval auto makeFusedKeyLiteral(const literal_type& keyLiteral) noexcept {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	}

	template<typename literal_type> consteval auto makeSpacedKeyLiteral(const literal_type& keyLiteral) noexcept {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ": " };
	}

	template<parse_options options, typename context_type> using cursor_t = json_cursor<options, typename context_type::template_iterator_type>;

	template<parse_options options, typename context_type> struct member_skipper {
		using cursor		= cursor_t<options, context_type>;
		using iterator_type = typename context_type::iterator_type;

		template<typename iterator_type_new> JSONIFIER_INLINE bool impl(iterator_type_new& iter, context_type& context) noexcept {
			if constexpr (structural_context_types<context_type>) {
				if (cursor::skipKeyAndColon(iter, context)) [[likely]] {
					return cursor::skipValue(iter, context);
				}
			}
			if (!cursor::template checkChar<'"'>(iter, context)) [[unlikely]] {
				return cursor::template reject<parse_statuses::missing_key_start>(iter, context);
			}
			return cursor::skipString(iter, context) && cursor::collectObjectColon(iter, context) && cursor::skipValue(iter, context);
		}
	};

#if JSONIFIER_ANY_AVX
	template<parse_options options, typename context_type>
		requires(!structural_context_types<context_type>)
	struct member_skipper<options, context_type> {
		using cursor		= cursor_t<options, context_type>;
		using iterator_type = typename context_type::iterator_type;

		template<typename iterator_type_new> JSONIFIER_INLINE bool impl(iterator_type_new& iter, context_type& context) noexcept {
			if (!cursor::template checkChar<'"'>(iter, context)) [[unlikely]] {
				return cursor::template reject<parse_statuses::missing_key_start>(iter, context);
			}
			uint64_t afterOpen{ quotes != 0 && iter == blockStart + simd::countrZeroUnsafe(quotes) ? simd::blsr(quotes) : 0 };
			if (afterOpen == 0) {
				if (static_cast<uint64_t>(context.endIter - iter) > simdBytesPerBlock) [[likely]] {
					afterOpen = simd::blsr(loadQuotes(iter));
				}
				if (afterOpen == 0) [[unlikely]] {
					quotes = 0;
					return cursor::skipString(iter, context) && cursor::collectObjectColon(iter, context) && cursor::skipValue(iter, context);
				}
			}
			iter = blockStart + simd::countrZeroUnsafe(afterOpen) + 1;
			if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
				return false;
			}
			quotes = simd::blsr(afterOpen);
			if (quotes != 0 && iter == blockStart + simd::countrZeroUnsafe(quotes)) {
				quotes = simd::blsr(quotes);
				if (quotes != 0) {
					iter   = blockStart + simd::countrZeroUnsafe(quotes) + 1;
					quotes = simd::blsr(quotes);
					return true;
				}
				iter = blockStart + scannedBytes - 1;
				return cursor::skipString(iter, context);
			}
			if (!cursor::skipValue(iter, context)) [[unlikely]] {
				return false;
			}
			const uint64_t consumed{ static_cast<uint64_t>(iter - blockStart) };
			quotes = consumed < simdBytesPerBlock ? quotes & (~0ull << consumed) : 0;
			return true;
		}

	  protected:
		iterator_type blockStart{};
		uint64_t scannedBytes{};
		uint64_t quotes{};

		JSONIFIER_INLINE uint64_t loadQuotes(iterator_type iter) noexcept {
			const simd_array_t block{ container_skipper::loadBlock(iter) };
			const uint64_t backslashes{ simd::cmp_eq_op::impl(block, simd::setValues<jsonifier_simd_int_t, '\\'>()) };
			const uint64_t rawQuotes{ simd::cmp_eq_op::impl(block, simd::setValues<jsonifier_simd_int_t, '"'>()) };
			blockStart = iter;
			if (backslashes == 0) [[likely]] {
				scannedBytes = simdBytesPerBlock;
				return rawQuotes;
			}
			scannedBytes = static_cast<uint64_t>(simd::countrZeroUnsafe(backslashes));
			return rawQuotes & ((1ull << scannedBytes) - 1);
		}
	};
#endif

	template<typename value_type, typename context_type, parse_options options> struct key_index_finder {
		template<typename iterator_type> JSONIFIER_INLINE static uint64_t impl(iterator_type iter, context_type& context) noexcept {
			using cursor = cursor_t<options, context_type>;
			using map	 = hash_map<value_type, read_buffer_ptr>;
			const auto keyStart{ cursor::valuePtr(iter, context) + 1 };
			if constexpr (structural_context_types<context_type>) {
				if (iter + 1 < context.endIter) [[likely]] {
					auto keyEnd{ cursor::valuePtr(iter + 1, context) };
					while (keyEnd > keyStart && *--keyEnd != uint_c_v<'"'>) {
					}
					return map::findIndexKnownEnd(keyStart, cursor::stringEnd(context), keyEnd);
				}
			}
			return map::findIndex(keyStart, cursor::stringEnd(context));
		}
	};

#if JSONIFIER_COMPILER_MSVC
	template<parse_options options, typename value_type, typename context_type>
	JSONIFIER_INLINE parse_results parseMemberValue(value_type&& value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
		const auto iterNew{ parse<options>::impl(value, iter, depth, context) };
		if (!iterNew) [[unlikely]] {
			return parse_results::failed;
		}
		iter = iterNew;
		return parse_results::active_member;
	}

	template<typename value_type, typename context_type, parse_options options> struct parse_types_impl {
		using cursor = cursor_t<options, context_type>;
		static constexpr auto memberCount{ coreTupleSize<value_type> };

		template<uint64_t index>
		JSONIFIER_INLINE_EXCEPT_MAC_GCC static parse_results processIndex(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			if constexpr (structural_context_types<context_type>) {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				read_buffer_ptr keyStart{ cursor::valuePtr(iter, context) };
				if ((keyStart + quotedKeySize) < cursor::stringEnd(context) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(keyStart)) [[likely]] {
					++iter;
					if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
					return parseMatchedMember<index>(value, iter, depth, context);
				}
			} else {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				if constexpr (!options.minified) {
					static constexpr auto spacedKey{ makeSpacedKeyLiteral(keyLiteral) };
					static constexpr auto spacedKeySize{ spacedKey.size() };
					if (((iter + spacedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(spacedKey), spacedKey>::impl(iter)) [[likely]] {
						iter += spacedKeySize;
						return parseMatchedMember<index>(value, iter, depth, context);
					}
					if (((iter + quotedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(iter)) [[unlikely]] {
						iter += quotedKeySize;
						if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
							return parse_results::failed;
						}
						return parseMatchedMember<index>(value, iter, depth, context);
					}
				} else {
					static constexpr auto fusedKey{ makeFusedKeyLiteral(keyLiteral) };
					static constexpr auto fusedKeySize{ fusedKey.size() };
					if (((iter + fusedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(fusedKey), fusedKey>::impl(iter)) [[likely]] {
						iter += fusedKeySize;
						return parseMatchedMember<index>(value, iter, depth, context);
					}
				}
			}
			return parse_results::inactive_member;
		}

		template<uint64_t index>
		JSONIFIER_NOINLINE static parse_results parseMatchedMemberOutline(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			static constexpr auto ptrNew{ tupleElem.memberPtr };
			if constexpr (excluded_keys_types<value_type>) {
				static constexpr auto key{ keyLiteral.operator string_view() };
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
					return cursor::skipValue(iter, context) ? parse_results::active_member : parse_results::failed;
				}
			}
			return parseMemberValue<options>(getMember<ptrNew>(value), iter, depth, context);
		}

		template<uint64_t index>
		JSONIFIER_NOINLINE static parse_results processIndexOutline(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			if constexpr (structural_context_types<context_type>) {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				read_buffer_ptr keyStart{ cursor::valuePtr(iter, context) };
				if ((keyStart + quotedKeySize) < cursor::stringEnd(context) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(keyStart)) [[likely]] {
					++iter;
					if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
					return parseMatchedMemberOutline<index>(value, iter, depth, context);
				}
			} else {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				if constexpr (!options.minified) {
					static constexpr auto spacedKey{ makeSpacedKeyLiteral(keyLiteral) };
					static constexpr auto spacedKeySize{ spacedKey.size() };
					if (((iter + spacedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(spacedKey), spacedKey>::impl(iter)) [[likely]] {
						iter += spacedKeySize;
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
					if (((iter + quotedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(iter)) [[unlikely]] {
						iter += quotedKeySize;
						if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
							return parse_results::failed;
						}
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
				} else {
					static constexpr auto fusedKey{ makeFusedKeyLiteral(keyLiteral) };
					static constexpr auto fusedKeySize{ fusedKey.size() };
					if (((iter + fusedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(fusedKey), fusedKey>::impl(iter)) [[likely]] {
						iter += fusedKeySize;
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
				}
			}
			return parse_results::inactive_member;
		}

		template<uint64_t index>
		JSONIFIER_INLINE static parse_results parseMatchedMember(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			static constexpr auto ptrNew{ tupleElem.memberPtr };
			if constexpr (excluded_keys_types<value_type>) {
				static constexpr auto key{ keyLiteral.operator string_view() };
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
					return cursor::skipValue(iter, context) ? parse_results::active_member : parse_results::failed;
				}
			}
			return parseMemberValue<options>(getMember<ptrNew>(value), iter, depth, context);
		}
	};
#else
	template<typename value_type, typename context_type, parse_options options> struct parse_types_impl {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;
		using step_type		= parse_step<iterator_type>;
		static constexpr auto memberCount{ coreTupleSize<value_type> };

		template<uint64_t index> JSONIFIER_INLINE_EXCEPT_MAC_GCC static step_type parseMatchedMember(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			static constexpr auto ptrNew{ tupleElem.memberPtr };
			if constexpr (excluded_keys_types<value_type>) {
				static constexpr auto key{ keyLiteral.operator string_view() };
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
					const bool skipped{ cursor::skipValue(iter, context) };
					return { iter, skipped ? parse_results::active_member : parse_results::failed };
				}
			}
			const iterator_type iterNew{ parse<options>::impl(getMember<ptrNew>(value), iter, depth, context) };
			return { iterNew, iterNew ? parse_results::active_member : parse_results::failed };
		}

		template<uint64_t index> JSONIFIER_INLINE_EXCEPT_MAC_GCC static step_type processIndex(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			if constexpr (structural_context_types<context_type>) {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				read_buffer_ptr keyStart{ cursor::valuePtr(iter, context) };
				if ((keyStart + quotedKeySize) < cursor::stringEnd(context) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(keyStart)) [[likely]] {
					++iter;
					if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
					return parseMatchedMember<index>(value, iter, depth, context);
				}
			} else {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				if constexpr (!options.minified) {
					static constexpr auto spacedKey{ makeSpacedKeyLiteral(keyLiteral) };
					static constexpr auto spacedKeySize{ spacedKey.size() };
					if (((iter + spacedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(spacedKey), spacedKey>::impl(iter)) [[likely]] {
						iter += spacedKeySize;
						return parseMatchedMember<index>(value, iter, depth, context);
					}
					if (((iter + quotedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(iter)) [[unlikely]] {
						iter += quotedKeySize;
						if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
							return { iter, parse_results::failed };
						}
						return parseMatchedMember<index>(value, iter, depth, context);
					}
				} else {
					static constexpr auto fusedKey{ makeFusedKeyLiteral(keyLiteral) };
					static constexpr auto fusedKeySize{ fusedKey.size() };
					if (((iter + fusedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(fusedKey), fusedKey>::impl(iter)) [[likely]] {
						iter += fusedKeySize;
						return parseMatchedMember<index>(value, iter, depth, context);
					}
				}
			}
			return { iter, parse_results::inactive_member };
		}

		template<uint64_t index> JSONIFIER_NOINLINE static step_type parseMatchedMemberOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			static constexpr auto ptrNew{ tupleElem.memberPtr };
			if constexpr (excluded_keys_types<value_type>) {
				static constexpr auto key{ keyLiteral.operator string_view() };
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
					const bool skipped{ cursor::skipValue(iter, context) };
					return { iter, skipped ? parse_results::active_member : parse_results::failed };
				}
			}
			const iterator_type iterNew{ parse<options>::impl(getMember<ptrNew>(value), iter, depth, context) };
			return { iterNew, iterNew ? parse_results::active_member : parse_results::failed };
		}

		template<uint64_t index> JSONIFIER_NOINLINE static step_type processIndexOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			static constexpr auto tupleElem{ getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue) };
			static constexpr auto keyLiteral{ escapedKeyLiteral<tupleElem.name> };
			if constexpr (structural_context_types<context_type>) {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				read_buffer_ptr keyStart{ cursor::valuePtr(iter, context) };
				if ((keyStart + quotedKeySize) < cursor::stringEnd(context) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(keyStart)) [[likely]] {
					++iter;
					if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
					return parseMatchedMemberOutline<index>(value, iter, depth, context);
				}
			} else {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				if constexpr (!options.minified) {
					static constexpr auto spacedKey{ makeSpacedKeyLiteral(keyLiteral) };
					static constexpr auto spacedKeySize{ spacedKey.size() };
					if (((iter + spacedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(spacedKey), spacedKey>::impl(iter)) [[likely]] {
						iter += spacedKeySize;
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
					if (((iter + quotedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(iter)) [[unlikely]] {
						iter += quotedKeySize;
						if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
							return { iter, parse_results::failed };
						}
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
				} else {
					static constexpr auto fusedKey{ makeFusedKeyLiteral(keyLiteral) };
					static constexpr auto fusedKeySize{ fusedKey.size() };
					if (((iter + fusedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(fusedKey), fusedKey>::impl(iter)) [[likely]] {
						iter += fusedKeySize;
						return parseMatchedMemberOutline<index>(value, iter, depth, context);
					}
				}
			}
			return { iter, parse_results::inactive_member };
		}
	};
#endif

	template<template<typename, typename, parse_options> typename parsing_type, typename value_type, typename context_type, parse_options options, typename integer_sequence>
	struct generate_dispatch_table_new;

#if JSONIFIER_COMPILER_MSVC
	template<template<typename, typename, parse_options> typename parsing_type, typename value_type, typename context_type, parse_options options, uint64_t... indices>
	struct generate_dispatch_table_new<parsing_type, value_type, context_type, options, integer_sequence<indices...>> {
		JSONIFIER_INLINE static parse_results impl(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context, uint64_t currentIndex) {
			parse_results parse_result{ parse_results::inactive_member };
			static_cast<void>(
				((currentIndex == indices ? (parse_result = parsing_type<value_type, context_type, options>::template processIndex<indices>(value, iter, depth, context), true)
										  : false) ||
					...));
			return parse_result;
		}

		JSONIFIER_NOINLINE static parse_results implOutline(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context,
			uint64_t currentIndex) {
			parse_results parse_result{ parse_results::inactive_member };
			static_cast<void>(((currentIndex == indices
									   ? (parse_result = parsing_type<value_type, context_type, options>::template processIndexOutline<indices>(value, iter, depth, context), true)
									   : false) ||
				...));
			return parse_result;
		}
	};
#else
	template<template<typename, typename, parse_options> typename parsing_type, typename value_type, typename context_type, parse_options options, uint64_t... indices>
	struct generate_dispatch_table_new<parsing_type, value_type, context_type, options, integer_sequence<indices...>> {
		using iterator_type = typename context_type::iterator_type;
		using step_type		= parse_step<iterator_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static step_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context, uint64_t currentIndex) {
			step_type result{ iter, parse_results::inactive_member };
			static_cast<void>((
				(currentIndex == indices ? (result = parsing_type<value_type, context_type, options>::template processIndex<indices>(value, iter, depth, context), true) : false) ||
				...));
			return result;
		}

		JSONIFIER_NOINLINE static step_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context, uint64_t currentIndex) {
			step_type result{ iter, parse_results::inactive_member };
			static_cast<void>(
				((currentIndex == indices ? (result = parsing_type<value_type, context_type, options>::template processIndexOutline<indices>(value, iter, depth, context), true)
										  : false) ||
					...));
			return result;
		}
	};
#endif

	template<typename integer_sequence> struct anti_hash_states;

	template<uint64_t... indices> struct anti_hash_states<integer_sequence<indices...>> {
		constexpr anti_hash_states()						 = default;
		anti_hash_states& operator=(const anti_hash_states&) = delete;
		anti_hash_states(const anti_hash_states&)			 = delete;

		std::atomic<uint64_t> values[sizeof...(indices)]{ indices... };
	};

	template<uint64_t memberCount, typename value_type> constinit static anti_hash_states<make_integer_sequence<(memberCount > 0 ? memberCount : 1)>> antiHashStatesNew{};

#if !JSONIFIER_COMPILER_MSVC
	template<parse_options options, typename value_type, typename context_type> struct shared_miss_path {
		static constexpr auto memberCount{ coreTupleSize<value_type> };

		JSONIFIER_NOINLINE static parse_step<typename context_type::iterator_type> impl(value_type& value, typename context_type::iterator_type iter, uint64_t depth,
			context_type& context, const uint64_t index) {
			using cursor   = cursor_t<options, context_type>;
			using dispatch = generate_dispatch_table_new<parse_types_impl, value_type, context_type, options, make_integer_sequence<memberCount>>;
			member_skipper<options, context_type> skipper{};
			while (true) {
				if constexpr (memberCount == 1) {
					if (auto step = parse_types_impl<value_type, context_type, options>::template processIndex<0>(value, iter, depth, context);
						step.parse_result != parse_results::inactive_member) [[likely]] {
						return step;
					}
				} else {
					if constexpr (options.knownOrder) {
						if (const uint64_t indexNew = antiHashStatesNew<memberCount, value_type>.values[index].load(std::memory_order_relaxed);
							indexNew < memberCount) [[likely]] {
							if (auto step = dispatch::impl(value, iter, depth, context, indexNew); step.parse_result != parse_results::inactive_member) {
								realignAfter(step, index, indexNew);
								return step;
							}
							if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
								if (auto step2 = dispatch::impl(value, iter, depth, context, indexNew2); step2.parse_result != parse_results::inactive_member) {
									if (step2.parse_result == parse_results::active_member) {
										antiHashStatesNew<memberCount, value_type>.values[index].store(indexNew2, std::memory_order_relaxed);
									}
									realignAfter(step2, index, indexNew2);
									return step2;
								}
							}
						}
					} else {
						if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
							if (auto step2 = dispatch::impl(value, iter, depth, context, indexNew2); step2.parse_result != parse_results::inactive_member) {
								return step2;
							}
						}
					}
				}
				if (!skipper.impl(iter, context)) [[unlikely]] {
					return { iter, parse_results::failed };
				}
				switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						break;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						return { iter, parse_results::ended };
					}
					default: {
						return { iter, parse_results::failed };
					}
				}
			}
		}
	};
#endif

	template<parse_options options, typename json_entity_type> struct json_entity_parse : public json_entity_type {
		static constexpr auto memberCount{ coreTupleSize<typename json_entity_type::class_type> };

#if JSONIFIER_COMPILER_MSVC
		template<typename value_type, typename context_type>
		JSONIFIER_INLINE_EXCEPT_MAC_GCC static parse_results processIndex(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			using cursor   = cursor_t<options, context_type>;
			using dispatch = generate_dispatch_table_new<parse_types_impl, value_type, context_type, options, make_integer_sequence<memberCount>>;
			if constexpr (options.minified && options.knownOrder && !structural_context_types<context_type>) {
				if (cursor::objectMaybeEnd(iter, depth, context)) {
					return parse_results::ended;
				}
				if (const auto parse_result = tryKnownOrder(value, iter, depth, context); parse_result != parse_results::inactive_member) {
					return parse_result;
				}
				if constexpr (json_entity_type::index > 0) {
					if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
				}
			} else {
				if constexpr (json_entity_type::index > 0) {
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return parse_results::ended;
						}
						default: {
							return parse_results::failed;
						}
					}
				} else {
					if (cursor::objectMaybeEnd(iter, depth, context)) {
						return parse_results::ended;
					}
					if constexpr (!options.minified && !structural_context_types<context_type>) {
						cursor::skipWhitespaceScalar(iter, context);
					}
				}
				if constexpr (options.knownOrder) {
					if (const auto parse_result = tryKnownOrder(value, iter, depth, context); parse_result != parse_results::inactive_member) {
						return parse_result;
					}
				}
			}
			if constexpr (options.knownOrder) {
				return processMissOutline(value, iter, depth, context);
			} else {
				member_skipper<options, context_type> skipper{};
				while (true) {
					if constexpr (memberCount == 1) {
						if (const auto parse_result = parse_types_impl<value_type, context_type, options>::template processIndex<0>(value, iter, depth, context);
							parse_result != parse_results::inactive_member) [[likely]] {
							return parse_result;
						}
					} else {
						if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
							if (const auto result2 = dispatch::impl(value, iter, depth, context, indexNew2); result2 != parse_results::inactive_member) {
								return result2;
							}
						}
					}
					if (!skipper.impl(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return parse_results::ended;
						}
						default: {
							return parse_results::failed;
						}
					}
				}
			}
		}

		template<typename value_type, typename context_type>
		JSONIFIER_INLINE static parse_results tryKnownOrder(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			using cursor = cursor_t<options, context_type>;
			static constexpr auto keyLiteral{ escapedKeyLiteral<json_entity_type::name> };
			static constexpr auto ptrNew{ json_entity_type::memberPtr };
			if constexpr (options.minified && !structural_context_types<context_type>) {
				static constexpr auto memberLiteral{ makeMemberLiteralNew<json_entity_type::index>(keyLiteral) };
				static constexpr auto memberLiteralSize{ memberLiteral.size() };
				if (((iter + memberLiteralSize) < context.endIter) && string_literal_comparator_impl<decltype(memberLiteral), memberLiteral>::impl(iter)) [[likely]] {
					iter += memberLiteralSize;
					if constexpr (excluded_keys_types<value_type>) {
						static constexpr auto key{ keyLiteral.operator string_view() };
						const auto& keys{ value.jsonifierExcludedKeys };
						if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
							return cursor::skipValue(iter, context) ? parse_results::active_member : parse_results::failed;
						}
					}
					return parseMemberValue<options>(getMember<ptrNew>(value), iter, depth, context);
				}
				return parse_results::inactive_member;
			} else if constexpr (!structural_context_types<context_type>) {
				static constexpr auto quotedKey{ makeQuotedKeyLiteral(keyLiteral) };
				static constexpr auto quotedKeySize{ quotedKey.size() };
				if (((iter + quotedKeySize) < context.endIter) && string_literal_comparator_impl<decltype(quotedKey), quotedKey>::impl(iter)) [[likely]] {
					iter += quotedKeySize;
					if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
					if constexpr (excluded_keys_types<value_type>) {
						static constexpr auto key{ keyLiteral.operator string_view() };
						const auto& keys{ value.jsonifierExcludedKeys };
						if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
							return cursor::skipValue(iter, context) ? parse_results::active_member : parse_results::failed;
						}
					}
					return parseMemberValue<options>(getMember<ptrNew>(value), iter, depth, context);
				}
				return parse_results::inactive_member;
			} else {
				return parse_types_impl<value_type, context_type, options>::template processIndex<json_entity_type::index>(value, iter, depth, context);
			}
		}

		template<typename value_type, typename context_type>
		JSONIFIER_NOINLINE static parse_results processMissOutline(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			using cursor   = cursor_t<options, context_type>;
			using dispatch = generate_dispatch_table_new<parse_types_impl, value_type, context_type, options, make_integer_sequence<memberCount>>;
			member_skipper<options, context_type> skipper{};
			while (true) {
				if constexpr (memberCount == 1) {
					if (const auto parse_result = parse_types_impl<value_type, context_type, options>::template processIndex<0>(value, iter, depth, context);
						parse_result != parse_results::inactive_member) [[likely]] {
						return parse_result;
					}
				} else {
					if constexpr (options.knownOrder) {
						if (const uint64_t indexNew = antiHashStatesNew<memberCount, value_type>.values[json_entity_type::index].load(std::memory_order_relaxed);
							indexNew < memberCount) [[likely]] {
							if (const auto parse_result = dispatch::impl(value, iter, depth, context, indexNew); parse_result != parse_results::inactive_member) {
								return parse_result;
							}
							if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
								if (const auto result2 = dispatch::impl(value, iter, depth, context, indexNew2); result2 != parse_results::inactive_member) {
									if (result2 == parse_results::active_member) {
										antiHashStatesNew<memberCount, value_type>.values[json_entity_type::index].store(indexNew2, std::memory_order_relaxed);
									}
									return result2;
								}
							}
						}
					} else {
						if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
							if (const auto result2 = dispatch::impl(value, iter, depth, context, indexNew2); result2 != parse_results::inactive_member) {
								return result2;
							}
						}
					}
				}
				if (!skipper.impl(iter, context)) [[unlikely]] {
					return parse_results::failed;
				}
				switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						break;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						return parse_results::ended;
					}
					default: {
						return parse_results::failed;
					}
				}
			}
		}

		template<typename value_type, typename context_type>
		JSONIFIER_NOINLINE static parse_results processIndexOutline(value_type& __restrict value, auto&& __restrict iter, uint64_t depth, context_type& __restrict context) {
			using cursor = cursor_t<options, context_type>;
			if constexpr (options.minified && options.knownOrder && !structural_context_types<context_type>) {
				if (cursor::objectMaybeEnd(iter, depth, context)) {
					return parse_results::ended;
				}
				if (const auto parse_result = tryKnownOrder(value, iter, depth, context); parse_result != parse_results::inactive_member) {
					return parse_result;
				}
				if constexpr (json_entity_type::index > 0) {
					if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
						return parse_results::failed;
					}
				}
			} else {
				if constexpr (json_entity_type::index > 0) {
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return parse_results::ended;
						}
						default: {
							return parse_results::failed;
						}
					}
				} else {
					if (cursor::objectMaybeEnd(iter, depth, context)) {
						return parse_results::ended;
					}
					if constexpr (!options.minified && !structural_context_types<context_type>) {
						cursor::skipWhitespaceScalar(iter, context);
					}
				}
				if constexpr (options.knownOrder) {
					if (const auto parse_result = tryKnownOrder(value, iter, depth, context); parse_result != parse_results::inactive_member) {
						return parse_result;
					}
				}
			}
			return processMissOutline(value, iter, depth, context);
		}
	};
#else
		template<typename value_type, typename context_type> JSONIFIER_INLINE_EXCEPT_MAC_GCC static parse_step<typename context_type::iterator_type> processIndex(value_type& value,
			typename context_type::iterator_type iter, uint64_t depth, context_type& context) {
			using cursor   = cursor_t<options, context_type>;
			using dispatch = generate_dispatch_table_new<parse_types_impl, value_type, context_type, options, make_integer_sequence<memberCount>>;
			if constexpr (options.minified && options.knownOrder && !structural_context_types<context_type>) {
				if (cursor::objectMaybeEnd(iter, depth, context)) {
					return { iter, parse_results::ended };
				}
				if (auto step = tryKnownOrder(value, iter, depth, context); step.parse_result != parse_results::inactive_member) {
					return step;
				}
				if constexpr (json_entity_type::index > 0) {
					if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
				}
			} else {
				if constexpr (json_entity_type::index > 0) {
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return { iter, parse_results::ended };
						}
						default: {
							return { iter, parse_results::failed };
						}
					}
				} else {
					if (cursor::objectMaybeEnd(iter, depth, context)) {
						return { iter, parse_results::ended };
					}
					if constexpr (!options.minified && !structural_context_types<context_type>) {
						cursor::skipWhitespaceScalar(iter, context);
					}
				}
				if constexpr (options.knownOrder) {
					if (auto step = tryKnownOrder(value, iter, depth, context); step.parse_result != parse_results::inactive_member) {
						return step;
					}
				}
			}
			if constexpr (options.knownOrder) {
				if constexpr (json_entity_type::index + 1 < memberCount) {
					if (auto step = parse_types_impl<value_type, context_type, options>::template processIndex<json_entity_type::index + 1>(value, iter, depth, context);
						step.parse_result != parse_results::inactive_member) [[likely]] {
						realignAfter<json_entity_type::index>(step, json_entity_type::index + 1);
						return step;
					}
				}
				return processMissOutline(value, iter, depth, context);
			} else {
				member_skipper<options, context_type> skipper{};
				while (true) {
					if constexpr (memberCount == 1) {
						if (auto step = parse_types_impl<value_type, context_type, options>::template processIndex<0>(value, iter, depth, context);
							step.parse_result != parse_results::inactive_member) [[likely]] {
							return step;
						}
					} else {
						if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
							if (auto step2 = dispatch::impl(value, iter, depth, context, indexNew2); step2.parse_result != parse_results::inactive_member) {
								return step2;
							}
						}
					}
					if (!skipper.impl(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return { iter, parse_results::ended };
						}
						default: {
							return { iter, parse_results::failed };
						}
					}
				}
			}
		}

		template<typename value_type, typename context_type> JSONIFIER_INLINE_EXCEPT_MAC_GCC static parse_step<typename context_type::iterator_type> tryKnownOrder(
			value_type& value, typename context_type::iterator_type iter, uint64_t depth, context_type& context) {
			using cursor = cursor_t<options, context_type>;
			static constexpr auto keyLiteral{ escapedKeyLiteral<json_entity_type::name> };
			static constexpr auto ptrNew{ json_entity_type::memberPtr };
			if constexpr (options.minified && !structural_context_types<context_type>) {
				static constexpr auto memberLiteral{ makeMemberLiteralNew<json_entity_type::index>(keyLiteral) };
				static constexpr auto memberLiteralSize{ memberLiteral.size() };
				if (((iter + memberLiteralSize) < context.endIter) && string_literal_comparator_impl<decltype(memberLiteral), memberLiteral>::impl(iter)) [[likely]] {
					iter += memberLiteralSize;
					if constexpr (excluded_keys_types<value_type>) {
						static constexpr auto key{ keyLiteral.operator string_view() };
						const auto& keys{ value.jsonifierExcludedKeys };
						if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
							const bool skipped{ cursor::skipValue(iter, context) };
							return { iter, skipped ? parse_results::active_member : parse_results::failed };
						}
					}
					const auto iterNew{ parse<options>::impl(getMember<ptrNew>(value), iter, depth, context) };
					return { iterNew, iterNew ? parse_results::active_member : parse_results::failed };
				}
				return { iter, parse_results::inactive_member };
			} else {
				return parse_types_impl<value_type, context_type, options>::template processIndex<json_entity_type::index>(value, iter, depth, context);
			}
		}

		template<typename value_type, typename context_type> JSONIFIER_INLINE static parse_step<typename context_type::iterator_type> processMissOutline(value_type& value,
			typename context_type::iterator_type iter, uint64_t depth, context_type& context) {
			return shared_miss_path<options, value_type, context_type>::impl(value, iter, depth, context, json_entity_type::index);
		}

		template<typename value_type, typename context_type> JSONIFIER_NOINLINE static parse_step<typename context_type::iterator_type> processIndexOutline(value_type& value,
			typename context_type::iterator_type iter, uint64_t depth, context_type& context) {
			using cursor   = cursor_t<options, context_type>;
			using dispatch = generate_dispatch_table_new<parse_types_impl, value_type, context_type, options, make_integer_sequence<memberCount>>;
			if constexpr (options.minified && options.knownOrder && !structural_context_types<context_type>) {
				if (cursor::objectMaybeEnd(iter, depth, context)) {
					return { iter, parse_results::ended };
				}
				if (auto step = tryKnownOrderOutline(value, iter, depth, context); step.parse_result != parse_results::inactive_member) {
					return step;
				}
				if constexpr (json_entity_type::index > 0) {
					if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
				}
			} else {
				if constexpr (json_entity_type::index > 0) {
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return { iter, parse_results::ended };
						}
						default: {
							return { iter, parse_results::failed };
						}
					}
				} else {
					if (cursor::objectMaybeEnd(iter, depth, context)) {
						return { iter, parse_results::ended };
					}
					if constexpr (!options.minified && !structural_context_types<context_type>) {
						cursor::skipWhitespaceScalar(iter, context);
					}
				}
				if constexpr (options.knownOrder) {
					if (auto step = tryKnownOrder(value, iter, depth, context); step.parse_result != parse_results::inactive_member) {
						return step;
					}
				}
			}
			if constexpr (options.knownOrder) {
				if constexpr (json_entity_type::index + 1 < memberCount) {
					if (auto step = parse_types_impl<value_type, context_type, options>::template processIndex<json_entity_type::index + 1>(value, iter, depth, context);
						step.parse_result != parse_results::inactive_member) [[likely]] {
						realignAfter<json_entity_type::index>(step, json_entity_type::index + 1);
						return step;
					}
				}
				return processMissOutline(value, iter, depth, context);
			} else {
				member_skipper<options, context_type> skipper{};
				while (true) {
					if constexpr (memberCount == 1) {
						if (auto step = parse_types_impl<value_type, context_type, options>::template processIndex<0>(value, iter, depth, context);
							step.parse_result != parse_results::inactive_member) [[likely]] {
							return step;
						}
					} else {
						if (auto indexNew2 = key_index_finder<value_type, context_type, options>::impl(iter, context); indexNew2 < memberCount) [[likely]] {
							if (auto step2 = dispatch::impl(value, iter, depth, context, indexNew2); step2.parse_result != parse_results::inactive_member) {
								return step2;
							}
						}
					}
					if (!skipper.impl(iter, context)) [[unlikely]] {
						return { iter, parse_results::failed };
					}
					switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, depth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							break;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							return { iter, parse_results::ended };
						}
						default: {
							return { iter, parse_results::failed };
						}
					}
				}
			}
		}

		template<typename value_type, typename context_type> JSONIFIER_NOINLINE static parse_step<typename context_type::iterator_type> tryKnownOrderOutline(value_type& value,
			typename context_type::iterator_type iter, uint64_t depth, context_type& context) {
			using cursor = cursor_t<options, context_type>;
			static constexpr auto keyLiteral{ escapedKeyLiteral<json_entity_type::name> };
			static constexpr auto ptrNew{ json_entity_type::memberPtr };
			if constexpr (options.minified && !structural_context_types<context_type>) {
				static constexpr auto memberLiteral{ makeMemberLiteralNew<json_entity_type::index>(keyLiteral) };
				static constexpr auto memberLiteralSize{ memberLiteral.size() };
				if (((iter + memberLiteralSize) < context.endIter) && string_literal_comparator_impl<decltype(memberLiteral), memberLiteral>::impl(iter)) [[likely]] {
					iter += memberLiteralSize;
					if constexpr (excluded_keys_types<value_type>) {
						static constexpr auto key{ keyLiteral.operator string_view() };
						const auto& keys{ value.jsonifierExcludedKeys };
						if (keys.find(static_cast<typename remove_cvref_t<decltype(keys)>::key_type>(key)) != keys.end()) [[unlikely]] {
							const bool skipped{ cursor::skipValue(iter, context) };
							return { iter, skipped ? parse_results::active_member : parse_results::failed };
						}
					}
					const auto iterNew{ parse<options>::impl(getMember<ptrNew>(value), iter, depth, context) };
					return { iterNew, iterNew ? parse_results::active_member : parse_results::failed };
				}
				return { iter, parse_results::inactive_member };
			} else {
				return parse_types_impl<value_type, context_type, options>::template processIndex<json_entity_type::index>(value, iter, depth, context);
			}
		}
	};
#endif

#if JSONIFIER_COMPILER_MSVC
	template<typename... bases> struct parse_map : public bases... {
		template<typename value_type, typename context_type> JSONIFIER_NOINLINE static parse_results iterateValuesOutline([[maybe_unused]] value_type& __restrict value,
			[[maybe_unused]] auto&& __restrict iter, [[maybe_unused]] uint64_t depth, [[maybe_unused]] context_type& __restrict context) {
			parse_results parse_result{ parse_results::active_member };
			static_cast<void>(((parse_result = bases::processIndexOutline(value, iter, depth, context), parse_result == parse_results::active_member) && ...));
			return parse_result;
		}

		template<typename value_type, typename context_type> JSONIFIER_INLINE static parse_results iterateValues([[maybe_unused]] value_type& __restrict value,
			[[maybe_unused]] auto&& __restrict iter, [[maybe_unused]] uint64_t depth, [[maybe_unused]] context_type& __restrict context) {
			parse_results parse_result{ parse_results::active_member };
			static_cast<void>(((parse_result = bases::processIndex(value, iter, depth, context), parse_result == parse_results::active_member) && ...));
			return parse_result;
		}
	};
#else
	template<parse_options optionsNew, typename... bases> struct parse_map : public bases... {
		template<typename value_type, typename iterator_type, typename context_type> JSONIFIER_INLINE_EXCEPT_MAC_GCC static parse_step<typename context_type::iterator_type>
		iterateValues([[maybe_unused]] value_type& value, iterator_type iter, [[maybe_unused]] uint64_t depth, [[maybe_unused]] context_type& context) {
			parse_step<typename context_type::iterator_type> step{ iter, parse_results::active_member };
			static_cast<void>(((step = bases::processIndex(value, step.iter, depth, context), step.parse_result == parse_results::active_member) && ...));
			if constexpr (optionsNew.knownOrder) {
				if (step.parse_result == parse_results::realigned) [[unlikely]] {
					step = iterateResumed(value, step, depth, context);
				}
			}
			return step;
		}

		template<typename value_type, typename iterator_type, typename context_type> JSONIFIER_NOINLINE static parse_step<typename context_type::iterator_type>
		iterateValuesOutline([[maybe_unused]] value_type& value, iterator_type iter, [[maybe_unused]] uint64_t depth, [[maybe_unused]] context_type& context) {
			parse_step<typename context_type::iterator_type> step{ iter, parse_results::active_member };
			static_cast<void>(((step = bases::processIndexOutline(value, step.iter, depth, context), step.parse_result == parse_results::active_member) && ...));
			if constexpr (optionsNew.knownOrder) {
				if (step.parse_result == parse_results::realigned) [[unlikely]] {
					step = iterateResumed(value, step, depth, context);
				}
			}
			return step;
		}

		template<typename value_type, typename iterator_type, typename context_type> JSONIFIER_NOINLINE static parse_step<iterator_type>
		iterateResumed(value_type& value, parse_step<iterator_type> step, uint64_t depth, context_type& context) {
			static_cast<void>(((bases::index < step.resumeIndex ||
								   (step = bases::processIndex(value, step.iter, depth, context),
									   step.parse_result == parse_results::active_member || step.parse_result == parse_results::realigned)) &&
				...));
			return step.parse_result == parse_results::active_member || step.parse_result == parse_results::realigned ? iterateRemaining(value, step.iter, depth, context) : step;
		}

		template<typename value_type, typename iterator_type, typename context_type> JSONIFIER_NOINLINE static parse_step<typename context_type::iterator_type>
		iterateRemaining(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			using cursor = cursor_t<optionsNew, context_type>;
			parse_step<typename context_type::iterator_type> step{ iter, parse_results::active_member };
			while (step.parse_result == parse_results::active_member) {
				switch (static_cast<uint64_t>(cursor::collectObjectSeparator(step.iter, depth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						break;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						step.parse_result = parse_results::ended;
						return step;
					}
					default: {
						step.parse_result = parse_results::failed;
						return step;
					}
				}
				static_cast<void>(((bases::index + 1 == sizeof...(bases) && (step = bases::processMissOutline(value, step.iter, depth, context), true)) || ...));
			}
			return step;
		}
	};
#endif

	template<parse_options options, typename value_type, typename context_type, typename integer_sequence> struct get_parse_base;

	template<parse_options options, typename value_type, typename context_type, uint64_t... index>
	struct get_parse_base<options, value_type, context_type, integer_sequence<index...>> {
#if JSONIFIER_COMPILER_MSVC
		using type = parse_map<json_entity_parse<options, remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue))>>...>;
#else
		using type = parse_map<options, json_entity_parse<options, remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue))>>...>;
#endif
	};

	template<parse_options options, typename value_type, typename context_type> using parse_base_t =
		typename get_parse_base<options, value_type, context_type, make_integer_sequence<coreTupleSize<value_type>>>::type;

#if JSONIFIER_COMPILER_MSVC
	template<jsonifier_object_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& __restrict value, iterator_type iter, uint64_t depth, context_type& __restrict context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			const auto parse_result = parse_base_t<options, value_type, context_type>::iterateValues(value, iter, innerDepth, context);
			if (parse_result == parse_results::ended) {
				return iter;
			}
			if (parse_result != parse_results::active_member) [[unlikely]] {
				return nullptr;
			}
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) {
				return iter;
			}
			if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
				return nullptr;
			}
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			return cursor::skipRemainingObject(iter, innerDepth, context) ? iter : nullptr;
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& __restrict value, iterator_type iter, uint64_t depth, context_type& __restrict context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			const auto parse_result = parse_base_t<options, value_type, context_type>::iterateValuesOutline(value, iter, innerDepth, context);
			if (parse_result == parse_results::ended) {
				return iter;
			}
			if (parse_result != parse_results::active_member) [[unlikely]] {
				return nullptr;
			}
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) {
				return iter;
			}
			if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
				return nullptr;
			}
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			return cursor::skipRemainingObject(iter, innerDepth, context) ? iter : nullptr;
		}
	};
#else
	template<jsonifier_object_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			const auto step = parse_base_t<options, value_type, context_type>::iterateValues(value, iter, innerDepth, context);
			if (step.parse_result == parse_results::ended) {
				return step.iter;
			}
			if (step.parse_result != parse_results::active_member) [[unlikely]] {
				return nullptr;
			}
			iter = step.iter;
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) {
				return iter;
			}
			if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
				return nullptr;
			}
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			return cursor::skipRemainingObject(iter, innerDepth, context) ? iter : nullptr;
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			const auto step = parse_base_t<options, value_type, context_type>::iterateValuesOutline(value, iter, innerDepth, context);
			if (step.parse_result == parse_results::ended) {
				return step.iter;
			}
			if (step.parse_result != parse_results::active_member) [[unlikely]] {
				return nullptr;
			}
			iter = step.iter;
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) {
				return iter;
			}
			if (!cursor::collectObjectComma(iter, context)) [[unlikely]] {
				return nullptr;
			}
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			return cursor::skipRemainingObject(iter, innerDepth, context) ? iter : nullptr;
		}
	};
#endif

#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic push
	#pragma clang diagnostic ignored "-Wexit-time-destructors"
#endif
	template<typename key_type> JSONIFIER_INLINE key_type& getKeyNew() {
		thread_local static key_type key{};
		return key;
	}
#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic pop
#endif

	template<map_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			while (true) {
				iter = parse<options>::impl(getKeyNew<typename value_type::key_type>(), iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
					return nullptr;
				}
				iter = parse<options>::impl(value[getKeyNew<typename value_type::key_type>()], iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, innerDepth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						continue;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						return iter;
					}
					default: {
						return nullptr;
					}
				}
			}
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::objectStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::objectMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			while (true) {
				iter = parse<options>::impl(getKeyNew<typename value_type::key_type>(), iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if (!cursor::collectObjectColon(iter, context)) [[unlikely]] {
					return nullptr;
				}
				iter = parse<options>::impl(value[getKeyNew<typename value_type::key_type>()], iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				switch (static_cast<uint64_t>(cursor::collectObjectSeparator(iter, innerDepth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						continue;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						return iter;
					}
					default: {
						return nullptr;
					}
				}
			}
		}
	};

	struct element_count_hint {
		uint64_t previousMean{};
		uint64_t previous{};
		uint64_t current{};
		uint64_t epoch{};
		uint64_t count{};
		uint64_t sum{};
	};

	template<typename value_type> static thread_local element_count_hint elementCountHint{};

	struct shape_hint {
		uint64_t epoch{};
		number_shapes shape{};
	};

	template<typename value_type> static thread_local shape_hint floatShapeHint{};

	template<typename value_type> JSONIFIER_INLINE element_count_hint& documentHint() {
		element_count_hint& hint{ elementCountHint<value_type> };
		if (hint.epoch != parseEpoch) [[unlikely]] {
			hint.previousMean = hint.count > 0 ? (hint.sum + hint.count - 1) / hint.count : 0;
			hint.previous	  = hint.current;
			hint.current	  = 0;
			hint.count		  = 0;
			hint.sum		  = 0;
			hint.epoch		  = parseEpoch;
		}
		return hint;
	}

	template<typename value_type>
	inline constexpr uint64_t maxHintedElements{ sizeof(typename value_type::value_type) <= 4096 ? 4096 / sizeof(typename value_type::value_type) : 1 };

	template<typename value_type> JSONIFIER_INLINE void reserveFromHint(value_type& value) {
		if constexpr (reserveable_types<value_type> && !raw_json_types<typename value_type::value_type>) {
			const element_count_hint& hint{ documentHint<value_type>() };
			const uint64_t mean{ hint.previousMean > 0 ? hint.previousMean : (hint.count > 0 ? (hint.sum + hint.count - 1) / hint.count : 0) };
			const uint64_t target{ mean < maxHintedElements<value_type> ? mean : maxHintedElements<value_type> };
			if constexpr (requires { value.capacity(); }) {
				if (value.capacity() >= target) {
					return;
				}
			}
			value.reserve(target);
		}
	}

	template<typename value_type> JSONIFIER_INLINE void finishInPlace(value_type& value, uint64_t oldSize, uint64_t newSize) {
		if (newSize < oldSize) {
			value.resize(newSize);
		}
		element_count_hint& hint{ documentHint<value_type>() };
		hint.sum += newSize;
		++hint.count;
		if (newSize > hint.current) {
			hint.current = newSize;
		}
	}

#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic push
	#pragma clang diagnostic ignored "-Wexit-time-destructors"
	#pragma clang diagnostic ignored "-Wglobal-constructors"
#endif
	template<typename value_type> static thread_local value_type valueTemp;
#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic pop
#endif

	template<typename element_type> inline constexpr bool fullyOverwritten{ std::is_arithmetic_v<element_type> };

	template<vector_types element_type> inline constexpr bool fullyOverwritten<element_type>{ fullyOverwritten<typename element_type::value_type> };

	template<typename value_type, typename iterator_type> JSONIFIER_INLINE void moveAssignVec(value_type& value, iterator_type first, iterator_type last) {
		if constexpr (std::is_trivially_copyable_v<typename value_type::value_type>) {
			value.assign(first, last);
		} else {
			value.assign(std::make_move_iterator(first), std::make_move_iterator(last));
		}
	}

	template<vector_types value_type, typename context_type, parse_options optionsNew> struct parse_impl<value_type, context_type, optionsNew> {
		static constexpr parse_options options{ optionsNew };
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				value.clear();
				return iter;
			}
			if constexpr (fullyOverwritten<typename value_type::value_type>) {
				uint64_t oldSize{ valueTemp<value_type>.size() };
				uint64_t newSize{};
				if (oldSize > 0) {
					auto beginIter{ getBeginIterVec(valueTemp<value_type>) };
					for (uint64_t x{ 0 }; x < oldSize; ++x) {
						iter = parse<options>::impl(beginIter[static_cast<int64_t>(x)], iter, innerDepth, context);
						if (!iter) [[unlikely]] {
							return nullptr;
						}
						++newSize;
						switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
							case static_cast<uint64_t>(sep_results::cont): {
								continue;
							}
							case static_cast<uint64_t>(sep_results::ended): {
								moveAssignVec(value, beginIter, beginIter + static_cast<int64_t>(newSize));
								return iter;
							}
							default: {
								return nullptr;
							}
						}
					}
				}
				while (cursor::notAtEnd(iter, context)) {
					iter = parse<options>::impl(valueTemp<value_type>.emplace_back(), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					++newSize;
					switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							continue;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							moveAssignVec(value, getBeginIterVec(valueTemp<value_type>), getEndIterVec(valueTemp<value_type>));
							return iter;
						}
						default: {
							return nullptr;
						}
					}
				}
			} else {
				const uint64_t oldSize{ value.size() };
				reserveFromHint(value);
				uint64_t newSize{};
				while (cursor::notAtEnd(iter, context)) {
					iter = parse<options>::impl(newSize < oldSize ? value[newSize] : value.emplace_back(), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					++newSize;
					switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							continue;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							finishInPlace(value, oldSize, newSize);
							return iter;
						}
						default: {
							return nullptr;
						}
					}
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				value.clear();
				return iter;
			}
			if constexpr (fullyOverwritten<typename value_type::value_type>) {
				uint64_t oldSize{ valueTemp<value_type>.size() };
				uint64_t newSize{};
				if (oldSize > 0) {
					auto beginIter{ getBeginIterVec(valueTemp<value_type>) };
					for (uint64_t x{ 0 }; x < oldSize; ++x) {
						iter = parse<options>::impl(beginIter[static_cast<int64_t>(x)], iter, innerDepth, context);
						if (!iter) [[unlikely]] {
							return nullptr;
						}
						++newSize;
						switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
							case static_cast<uint64_t>(sep_results::cont): {
								continue;
							}
							case static_cast<uint64_t>(sep_results::ended): {
								moveAssignVec(value, beginIter, beginIter + static_cast<int64_t>(newSize));
								return iter;
							}
							default: {
								return nullptr;
							}
						}
					}
				}
				while (cursor::notAtEnd(iter, context)) {
					iter = parse<options>::impl(valueTemp<value_type>.emplace_back(), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					++newSize;
					switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							continue;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							moveAssignVec(value, getBeginIterVec(valueTemp<value_type>), getEndIterVec(valueTemp<value_type>));
							return iter;
						}
						default: {
							return nullptr;
						}
					}
				}
			} else {
				const uint64_t oldSize{ value.size() };
				reserveFromHint(value);
				uint64_t newSize{};
				while (cursor::notAtEnd(iter, context)) {
					iter = parse<options>::impl(newSize < oldSize ? value[newSize] : value.emplace_back(), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					++newSize;
					switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							continue;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							finishInPlace(value, oldSize, newSize);
							return iter;
						}
						default: {
							return nullptr;
						}
					}
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}
	};

	template<number_shapes shape, typename value_type, typename context_type, parse_options options> struct array_value_loop {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t innerDepth, context_type& context) {
			const uint64_t existingSize{ value.size() };
			if (existingSize > 0) {
				return implInPlace(value, iter, innerDepth, context, existingSize);
			}
			const element_count_hint& hint{ documentHint<value_type>() };
			const uint64_t highWater{ hint.previous > hint.current ? hint.previous : hint.current };
			const bool smallArrays{ highWater > 0 && highWater <= maxHintedElements<value_type> };
			const iterator_type result{ smallArrays ? implDirect(value, iter, innerDepth, context, highWater) : implStaged(value, iter, innerDepth, context) };
			if (result) [[likely]] {
				finishInPlace(value, value.size(), value.size());
			}
			return result;
		}

		JSONIFIER_INLINE static iterator_type implDirect(value_type& value, iterator_type iter, uint64_t innerDepth, context_type& context, const uint64_t highWater) {
			if (value.capacity() < highWater) {
				value.reserve(highWater);
			}
			return appendDirect(value, iter, innerDepth, context);
		}

		JSONIFIER_INLINE static void commitStaged(value_type& value, const uint64_t prefix, typename value_type::value_type* staged, const uint64_t stagedCount) {
			if (prefix == 0) {
				moveAssignVec(value, staged, staged + stagedCount);
				return;
			}
			value.resize(prefix + stagedCount);
			std::copy(staged, staged + stagedCount, value.data() + prefix);
		}

		JSONIFIER_INLINE static iterator_type implStaged(value_type& value, iterator_type iter, uint64_t innerDepth, context_type& context, const uint64_t prefix = 0) {
			auto& temp{ valueTemp<value_type> };
			const uint64_t oldSize{ temp.size() };
			uint64_t newSize{};
			if (oldSize > 0) {
				auto beginIter{ getBeginIterVec(temp) };
				while (newSize < oldSize) {
					if (!cursor::template iterateNumber<shape>(beginIter[static_cast<int64_t>(newSize)], iter, context)) [[unlikely]] {
						return nullptr;
					}
					++newSize;
					switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
						case static_cast<uint64_t>(sep_results::cont): {
							continue;
						}
						case static_cast<uint64_t>(sep_results::ended): {
							commitStaged(value, prefix, beginIter, newSize);
							return iter;
						}
						default: {
							return nullptr;
						}
					}
				}
			}
			while (cursor::notAtEnd(iter, context)) {
				if (!cursor::template iterateNumber<shape>(temp.emplace_back(), iter, context)) [[unlikely]] {
					return nullptr;
				}
				++newSize;
				switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						continue;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						commitStaged(value, prefix, temp.data(), newSize);
						return iter;
					}
					default: {
						return nullptr;
					}
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}

		JSONIFIER_INLINE static iterator_type implInPlace(value_type& value, iterator_type iter, uint64_t innerDepth, context_type& context, const uint64_t existingSize) {
			auto* const slots{ value.data() };
			uint64_t newSize{};
			while (newSize < existingSize) {
				if (!cursor::template iterateNumber<shape>(slots[newSize], iter, context)) [[unlikely]] {
					return nullptr;
				}
				++newSize;
				switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						continue;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						if (newSize < existingSize) [[unlikely]] {
							value.resize(newSize);
						}
						return iter;
					}
					default: {
						return nullptr;
					}
				}
			}
			return implStaged(value, iter, innerDepth, context, existingSize);
		}

		JSONIFIER_INLINE static iterator_type appendDirect(value_type& value, iterator_type iter, uint64_t innerDepth, context_type& context) {
			while (cursor::notAtEnd(iter, context)) {
				if (!cursor::template iterateNumber<shape>(value.emplace_back(), iter, context)) [[unlikely]] {
					return nullptr;
				}
				switch (static_cast<uint64_t>(cursor::collectArraySeparator(iter, innerDepth, context))) {
					case static_cast<uint64_t>(sep_results::cont): {
						continue;
					}
					case static_cast<uint64_t>(sep_results::ended): {
						return iter;
					}
					default: {
						return nullptr;
					}
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}
	};

	template<typename value_type, typename context_type, parse_options options> struct array_value_reader;

	template<float_types value_type, typename context_type, parse_options options> struct array_value_reader<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		template<typename vector_type> JSONIFIER_INLINE static iterator_type impl(vector_type& value, iterator_type iter, uint64_t innerDepth, context_type& context) {
			shape_hint& hint{ floatShapeHint<vector_type> };
			if (hint.epoch != parseEpoch) [[unlikely]] {
				hint.shape = float_shape_profiler::impl(cursor::valuePtr(iter, context), cursor::stringEnd(context));
				hint.epoch = parseEpoch;
			}
			switch (static_cast<uint64_t>(hint.shape)) {
				case static_cast<uint64_t>(number_shapes::short_fraction): {
					return array_value_loop<number_shapes::short_fraction, vector_type, context_type, options>::impl(value, iter, innerDepth, context);
				}
				case static_cast<uint64_t>(number_shapes::long_integer): {
					return array_value_loop<number_shapes::long_integer, vector_type, context_type, options>::impl(value, iter, innerDepth, context);
				}
				default: {
					return array_value_loop<number_shapes::general, vector_type, context_type, options>::impl(value, iter, innerDepth, context);
				}
			}
		}
	};

	template<integer_types value_type, typename context_type, parse_options options> struct array_value_reader<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		template<typename vector_type> JSONIFIER_INLINE static iterator_type impl(vector_type& value, iterator_type iter, uint64_t innerDepth, context_type& context) {
			if (integer_shape_profiler::impl(cursor::valuePtr(iter, context), cursor::stringEnd(context)) == number_shapes::short_integer) {
				return array_value_loop<number_shapes::short_integer, vector_type, context_type, options>::impl(value, iter, innerDepth, context);
			}
			return array_value_loop<number_shapes::general, vector_type, context_type, options>::impl(value, iter, innerDepth, context);
		}
	};

	template<float_vector_types value_type, typename context_type, parse_options optionsNew> struct parse_impl<value_type, context_type, optionsNew> {
		static constexpr parse_options options{ optionsNew };
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				value.clear();
				return iter;
			}
			return array_value_reader<base_t<typename value_type::value_type>, context_type, options>::impl(value, iter, innerDepth, context);
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			return impl(value, iter, depth, context);
		}
	};

	template<integer_vector_types value_type, typename context_type, parse_options optionsNew> struct parse_impl<value_type, context_type, optionsNew> {
		static constexpr parse_options options{ optionsNew };
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE_EXCEPT_MAC_GCC static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				value.clear();
				return iter;
			}
			return array_value_reader<base_t<typename value_type::value_type>, context_type, options>::impl(value, iter, innerDepth, context);
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			return impl(value, iter, depth, context);
		}
	};

	template<raw_array_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			if (const uint64_t nLocal = std::size(value); nLocal > 0) [[likely]] {
				auto iterNew{ std::begin(value) };
				for (uint64_t i{ 0 }; i < nLocal; ++i) {
					iter = parse<options>::impl(*(iterNew++), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
						return iter;
					}
					if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
						return nullptr;
					}
				}
			}
			while (cursor::notAtEnd(iter, context)) {
				if (!cursor::skipValue(iter, context)) [[unlikely]] {
					return nullptr;
				}
				if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
					return iter;
				}
				if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
					return nullptr;
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			if (const uint64_t nLocal = std::size(value); nLocal > 0) [[likely]] {
				auto iterNew{ std::begin(value) };
				for (uint64_t i{ 0 }; i < nLocal; ++i) {
					iter = parse<options>::impl(*(iterNew++), iter, innerDepth, context);
					if (!iter) [[unlikely]] {
						return nullptr;
					}
					if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
						return iter;
					}
					if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
						return nullptr;
					}
				}
			}
			while (cursor::notAtEnd(iter, context)) {
				if (!cursor::skipValue(iter, context)) [[unlikely]] {
					return nullptr;
				}
				if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
					return iter;
				}
				if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
					return nullptr;
				}
			}
			cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
			return nullptr;
		}
	};

	template<tuple_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;
		static constexpr auto memberCount{ tupleSizeOf<value_type> };

		template<uint64_t... indices>
		JSONIFIER_NOINLINE static iterator_type parseRestOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context, integer_sequence<indices...>) {
			static_cast<void>((parseMemberOutline<indices + 1>(value, iter, depth, context) && ...));
			return iter;
		}

		template<uint64_t... indices>
		JSONIFIER_INLINE static iterator_type parseRest(value_type& value, iterator_type iter, uint64_t depth, context_type& context, integer_sequence<indices...>) {
			static_cast<void>((parseMember<indices + 1>(value, iter, depth, context) && ...));
			return iter;
		}

		template<uint64_t index> JSONIFIER_NOINLINE static bool parseMemberOutline(value_type& value, iterator_type& iter, uint64_t depth, context_type& context) {
			return parseMember<index>(value, iter, depth, context);
		}

		template<uint64_t index> JSONIFIER_INLINE static bool parseMember(value_type& value, iterator_type& iter, uint64_t depth, context_type& context) {
			if (!cursor::template incrementIfEquals<','>(iter, context)) [[unlikely]] {
				return false;
			}
			iter = parse<options>::impl(get<index>(value), iter, depth, context);
			return iter != nullptr;
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			if constexpr (memberCount > 0) {
				iter = parse<options>::impl(get<0>(value), iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if constexpr (memberCount > 1) {
					iter = parseRestOutline(value, iter, innerDepth, context, make_integer_sequence<memberCount - 1>{});
					if (!iter) [[unlikely]] {
						return nullptr;
					}
				}
			}
			while (!cursor::arrayMaybeEnd(iter, innerDepth, context)) {
				if (!cursor::notAtEnd(iter, context)) [[unlikely]] {
					cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
					return nullptr;
				}
				if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
					return nullptr;
				}
				if (!cursor::skipValue(iter, context)) [[unlikely]] {
					return nullptr;
				}
			}
			return iter;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!cursor::arrayStart(iter, depth, context)) [[unlikely]] {
				return nullptr;
			}
			const uint64_t innerDepth{ depth + 1 };
			if (cursor::arrayMaybeEnd(iter, innerDepth, context)) [[unlikely]] {
				return iter;
			}
			if constexpr (memberCount > 0) {
				iter = parse<options>::impl(get<0>(value), iter, innerDepth, context);
				if (!iter) [[unlikely]] {
					return nullptr;
				}
				if constexpr (memberCount > 1) {
					iter = parseRest(value, iter, innerDepth, context, make_integer_sequence<memberCount - 1>{});
					if (!iter) [[unlikely]] {
						return nullptr;
					}
				}
			}
			while (!cursor::arrayMaybeEnd(iter, innerDepth, context)) {
				if (!cursor::notAtEnd(iter, context)) [[unlikely]] {
					cursor::template reject<parse_statuses::unexpected_string_end>(iter, context);
					return nullptr;
				}
				if (!cursor::collectArrayComma(iter, context)) [[unlikely]] {
					return nullptr;
				}
				if (!cursor::skipValue(iter, context)) [[unlikely]] {
					return nullptr;
				}
			}
			return iter;
		}
	};

	template<string_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t, context_type& context) {
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			if (!cursor::template checkChar<'"'>(iter, context)) [[unlikely]] {
				static_cast<void>(cursor::template reject<parse_statuses::invalid_string_characters>(iter, context));
				return nullptr;
			}
			return cursor::iterateString(value, iter, context) ? iter : nullptr;
		}
	};

	template<char_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t, context_type& context) noexcept {
			if (!cursor::hasMoreInput(iter, context)) [[unlikely]] {
				return nullptr;
			}
			value = static_cast<value_type>(cursor::valuePtr(iter, context)[1]);
			if constexpr (structural_context_types<context_type>) {
				++iter;
			} else {
				iter += sizeof(value_type) + 2;
			}
			return iter;
		}
	};

	template<any_enum_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t, context_type& context) noexcept {
			uint64_t newValue{};
			if (!cursor::iterateNumber(newValue, iter, context)) [[unlikely]] {
				return nullptr;
			}
			value = static_cast<value_type>(newValue);
			return iter;
		}
	};

	template<number_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t, context_type& context) noexcept {
			return cursor::iterateNumber(value, iter, context) ? iter : nullptr;
		}
	};

	template<bool_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t, context_type& context) noexcept {
			return cursor::iterateBool(value, iter, context) ? iter : nullptr;
		}
	};

	template<always_null_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type&, iterator_type iter, uint64_t, context_type& context) noexcept {
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}
	};

	template<json_types json_type, typename element_type>
	inline constexpr bool variant_alternative_matches{ (jsonifier_object_types<element_type> && json_type == json_types::object) ||
		((vector_types<element_type> || raw_array_types<element_type>) && json_type == json_types::array) ||
		((string_types<element_type> || string_view_types<element_type>) && json_type == json_types::string) || (bool_types<element_type> && json_type == json_types::boolean) ||
		((number_types<element_type> || any_enum_types<element_type>) && json_type == json_types::number) || (always_null_types<element_type> && json_type == json_types::null) };

	template<json_types json_type, typename variant_type, typename> struct variant_match_index;

	template<json_types json_type, typename variant_type, uint64_t... indices> struct variant_match_index<json_type, variant_type, integer_sequence<indices...>> {
		template<uint64_t index> static consteval bool tryMatch(uint64_t& result) noexcept {
			if constexpr (variant_alternative_matches<json_type, std::variant_alternative_t<index, variant_type>>) {
				result = index;
				return true;
			} else {
				return false;
			}
		}

		static consteval uint64_t impl() noexcept {
			uint64_t result{ sizeof...(indices) };
			static_cast<void>((tryMatch<indices>(result) || ...));
			return result;
		}

		static constexpr uint64_t value{ impl() };
	};

	template<variant_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		template<json_types json_type, typename variant_type>
		JSONIFIER_NOINLINE static iterator_type iterateVariantTypesOutline(variant_type&& variant, iterator_type iter, uint64_t depth, context_type& context) {
			using variant_t = remove_cvref_t<variant_type>;
			static constexpr uint64_t matchIndex{ variant_match_index<json_type, variant_t, make_integer_sequence<std::variant_size_v<variant_t>>>::value };
			if constexpr (matchIndex < std::variant_size_v<variant_t>) {
				using element_type = std::variant_alternative_t<matchIndex, variant_t>;
				return parse<options>::impl(variant.template emplace<element_type>(element_type{}), iter, depth, context);
			} else {
				static_cast<void>(cursor::template reject<parse_statuses::unexpected_token>(iter, context));
				return nullptr;
			}
		}

		template<json_types json_type, typename variant_type>
		JSONIFIER_INLINE static iterator_type iterateVariantTypes(variant_type&& variant, iterator_type iter, uint64_t depth, context_type& context) {
			using variant_t = remove_cvref_t<variant_type>;
			static constexpr uint64_t matchIndex{ variant_match_index<json_type, variant_t, make_integer_sequence<std::variant_size_v<variant_t>>>::value };
			if constexpr (matchIndex < std::variant_size_v<variant_t>) {
				using element_type = std::variant_alternative_t<matchIndex, variant_t>;
				return parse<options>::impl(variant.template emplace<element_type>(element_type{}), iter, depth, context);
			} else {
				static_cast<void>(cursor::template reject<parse_statuses::unexpected_token>(iter, context));
				return nullptr;
			}
		}

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			if (!cursor::hasMoreInput(iter, context)) [[unlikely]] {
				return nullptr;
			}
			switch (static_cast<uint8_t>(*cursor::valuePtr(iter, context))) {
				case uint_c_v<'{'>: {
					return iterateVariantTypesOutline<json_types::object>(value, iter, depth, context);
				}
				case uint_c_v<'['>: {
					return iterateVariantTypesOutline<json_types::array>(value, iter, depth, context);
				}
				case uint_c_v<'"'>: {
					return iterateVariantTypesOutline<json_types::string>(value, iter, depth, context);
				}
				case uint_c_v<'t'>:
					[[fallthrough]];
				case uint_c_v<'f'>: {
					return iterateVariantTypesOutline<json_types::boolean>(value, iter, depth, context);
				}
				case uint_c_v<'-'>:
					[[fallthrough]];
				case uint_c_v<'0'>:
					[[fallthrough]];
				case uint_c_v<'1'>:
					[[fallthrough]];
				case uint_c_v<'2'>:
					[[fallthrough]];
				case uint_c_v<'3'>:
					[[fallthrough]];
				case uint_c_v<'4'>:
					[[fallthrough]];
				case uint_c_v<'5'>:
					[[fallthrough]];
				case uint_c_v<'6'>:
					[[fallthrough]];
				case uint_c_v<'7'>:
					[[fallthrough]];
				case uint_c_v<'8'>:
					[[fallthrough]];
				case uint_c_v<'9'>: {
					return iterateVariantTypesOutline<json_types::number>(value, iter, depth, context);
				}
				case uint_c_v<'n'>: {
					return iterateVariantTypesOutline<json_types::null>(value, iter, depth, context);
				}
				default: {
					return iter;
				}
			}
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			if (!cursor::hasMoreInput(iter, context)) [[unlikely]] {
				return nullptr;
			}
			switch (static_cast<uint8_t>(*cursor::valuePtr(iter, context))) {
				case uint_c_v<'{'>: {
					return iterateVariantTypes<json_types::object>(value, iter, depth, context);
				}
				case uint_c_v<'['>: {
					return iterateVariantTypes<json_types::array>(value, iter, depth, context);
				}
				case uint_c_v<'"'>: {
					return iterateVariantTypes<json_types::string>(value, iter, depth, context);
				}
				case uint_c_v<'t'>:
					[[fallthrough]];
				case uint_c_v<'f'>: {
					return iterateVariantTypes<json_types::boolean>(value, iter, depth, context);
				}
				case uint_c_v<'-'>:
					[[fallthrough]];
				case uint_c_v<'0'>:
					[[fallthrough]];
				case uint_c_v<'1'>:
					[[fallthrough]];
				case uint_c_v<'2'>:
					[[fallthrough]];
				case uint_c_v<'3'>:
					[[fallthrough]];
				case uint_c_v<'4'>:
					[[fallthrough]];
				case uint_c_v<'5'>:
					[[fallthrough]];
				case uint_c_v<'6'>:
					[[fallthrough]];
				case uint_c_v<'7'>:
					[[fallthrough]];
				case uint_c_v<'8'>:
					[[fallthrough]];
				case uint_c_v<'9'>: {
					return iterateVariantTypes<json_types::number>(value, iter, depth, context);
				}
				case uint_c_v<'n'>: {
					return iterateVariantTypes<json_types::null>(value, iter, depth, context);
				}
				default: {
					return iter;
				}
			}
		}
	};

	template<parse_options options, typename iterator_type, typename context_type> JSONIFIER_INLINE bool isNullValue(iterator_type& iter, context_type& context) noexcept {
		using cursor = cursor_t<options, context_type>;
		if constexpr (!options.minified && !structural_context_types<context_type>) {
			cursor::skipWhitespaceScalar(iter, context);
		}
		return !cursor::notAtEnd(iter, context) || *cursor::valuePtr(iter, context) == uint_c_v<'n'>;
	}

	template<optional_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				return parse<options>::impl(value.emplace(), iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				return parse<options>::impl(value.emplace(), iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}
	};

	template<shared_ptr_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				using member_type = decltype(*value);
				if (!value) {
					value = std::make_shared<remove_pointer_t<remove_cvref_t<member_type>>>();
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				using member_type = decltype(*value);
				if (!value) {
					value = std::make_shared<remove_pointer_t<remove_cvref_t<member_type>>>();
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}
	};

	template<unique_ptr_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				using member_type = decltype(*value);
				if (!value) {
					value = std::make_unique<remove_pointer_t<remove_cvref_t<member_type>>>();
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				using member_type = decltype(*value);
				if (!value) {
					value = std::make_unique<remove_pointer_t<remove_cvref_t<member_type>>>();
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			value.reset();
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}
	};

	template<pointer_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_NOINLINE static iterator_type implOutline(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				if (!value) [[unlikely]] {
					value = new remove_pointer_t<value_type>{};
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if (!isNullValue<options>(iter, context)) [[likely]] {
				if (!value) [[unlikely]] {
					value = new remove_pointer_t<value_type>{};
				}
				return parse<options>::impl(*value, iter, depth, context);
			}
			return cursor::iterateNull(iter, context) ? iter : nullptr;
		}
	};

	struct digit_run_scanner {
		template<typename char_ptr_type> JSONIFIER_INLINE static bool impl(char_ptr_type& iter, const char_ptr_type end) noexcept {
			const auto start{ iter };
			while (iter < end && isDigit(static_cast<uint8_t>(*iter))) {
				++iter;
			}
			return iter != start;
		}
	};

	template<raw_json_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type& value, iterator_type iter, uint64_t depth, context_type& context) {
			if constexpr (!options.minified && !structural_context_types<context_type>) {
				cursor::skipWhitespaceScalar(iter, context);
			}
			if (!cursor::hasMoreInput(iter, context)) [[unlikely]] {
				return nullptr;
			}
			read_buffer_ptr newPtr{ cursor::valuePtr(iter, context) };
			switch (*newPtr) {
				case uint_c_v<'{'>:
					return parse<options>::impl(value.value.template emplace<typename value_type::object_type>(), iter, depth, context);
				case uint_c_v<'['>:
					return parse<options>::impl(value.value.template emplace<typename value_type::array_type>(), iter, depth, context);
				case uint_c_v<'"'>:
					return parse<options>::impl(value.value.template emplace<typename value_type::string_type>(), iter, depth, context);
				default:
					break;
			}
			const iterator_type tokenIter{ iter };
			if (!cursor::skipValue(iter, context)) [[unlikely]] {
				return nullptr;
			}
			read_buffer_ptr endPtr{ cursor::notAtEnd(iter, context) ? cursor::valuePtr(iter, context) : cursor::stringEnd(context) };
			uint64_t newSize{ static_cast<uint64_t>(endPtr - newPtr) };
			if constexpr (!options.minified) {
				while (newSize > 0 && whitespaceTable[static_cast<uint64_t>(newPtr[newSize - 1])]) {
					--newSize;
				}
			}
			const string_view token{ std::bit_cast<const char*>(newPtr), newSize };
			if (token == "true") {
				value.value.template emplace<typename value_type::bool_type>(true);
			} else if (token == "false") {
				value.value.template emplace<typename value_type::bool_type>(false);
			} else if (token == "null") {
				value.value.template emplace<typename value_type::null_type>();
			} else if (isJsonNumber(token)) {
				value.value.template emplace<typename value_type::number_type>(token);
			} else {
				return cursor::template reject<parse_statuses::unexpected_token>(tokenIter, context) ? iter : nullptr;
			}
			return iter;
		}

		JSONIFIER_INLINE static bool isJsonNumber(string_view token) noexcept {
			auto iter{ token.data() };
			const auto end{ iter + token.size() };
			if (iter < end && *iter == uint_c_v<'-'>) {
				++iter;
			}
			if (iter < end && *iter == uint_c_v<'0'>) {
				++iter;
			} else if (!digit_run_scanner::impl(iter, end)) {
				return false;
			}
			if (iter < end && *iter == uint_c_v<'.'>) {
				++iter;
				if (!digit_run_scanner::impl(iter, end)) {
					return false;
				}
			}
			if (iter < end && ( *iter == uint_c_v<'e'> || *iter == uint_c_v<'E'> )) {
				++iter;
				if (iter < end && ( *iter == uint_c_v<'+'> || *iter == uint_c_v<'-'> )) {
					++iter;
				}
				if (!digit_run_scanner::impl(iter, end)) {
					return false;
				}
			}
			return iter == end;
		}
	};

	template<skip_types value_type, typename context_type, parse_options options> struct parse_impl<value_type, context_type, options> {
		using iterator_type = typename context_type::iterator_type;
		using cursor		= cursor_t<options, context_type>;

		JSONIFIER_INLINE static iterator_type impl(value_type&, iterator_type iter, uint64_t, context_type& context) noexcept {
			return cursor::skipValue(iter, context) ? iter : nullptr;
		}
	};

}
