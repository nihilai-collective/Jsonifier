/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/utility.hpp
 */
#pragma once

#include <jsonifier-incl/containers/array.hpp>
#include <jsonifier-incl/utilities/concepts.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<char valueNew> inline constexpr uint8_t uint_c_v{ static_cast<uint8_t>(valueNew) };

	template<typename value_type> using base_t = remove_cvref_t<value_type>;

	consteval array<bool, 256ULL> genWhitespaceTable() noexcept {
		array<bool, 256ULL> returnValues{};
		returnValues[uint_c_v<'\t'>] = true;
		returnValues[uint_c_v<' '>]	 = true;
		returnValues[uint_c_v<'\n'>] = true;
		returnValues[uint_c_v<'\r'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto whitespaceTableRaw{ genWhitespaceTable() };

	inline constexpr const bool* __restrict whitespaceTable{ whitespaceTableRaw.data() };

	consteval array<int8_t, 256ULL> genNestingDeltaTable() noexcept {
		array<int8_t, 256ULL> returnValues{};
		returnValues[uint_c_v<'{'>] = 1;
		returnValues[uint_c_v<'['>] = 1;
		returnValues[uint_c_v<'}'>] = -1;
		returnValues[uint_c_v<']'>] = -1;
		return returnValues;
	}

	alignas(64) inline constexpr auto nestingDeltaTableRaw{ genNestingDeltaTable() };

	inline constexpr const int8_t* __restrict nestingDeltaTable{ nestingDeltaTableRaw.data() };

	consteval array<bool, 256ULL> genNewlineTable() noexcept {
		array<bool, 256ULL> returnValues{};
		returnValues[uint_c_v<'\n'>] = true;
		returnValues[uint_c_v<'\r'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto newlineTableRaw{ genNewlineTable() };

	inline constexpr const bool* __restrict newlineTable{ newlineTableRaw.data() };

	consteval array<bool, 256ULL> genNumberTable() noexcept {
		array<bool, 256ULL> returnValues{};
		returnValues[uint_c_v<'-'>] = true;
		returnValues[uint_c_v<'0'>] = true;
		returnValues[uint_c_v<'1'>] = true;
		returnValues[uint_c_v<'2'>] = true;
		returnValues[uint_c_v<'3'>] = true;
		returnValues[uint_c_v<'4'>] = true;
		returnValues[uint_c_v<'5'>] = true;
		returnValues[uint_c_v<'6'>] = true;
		returnValues[uint_c_v<'7'>] = true;
		returnValues[uint_c_v<'8'>] = true;
		returnValues[uint_c_v<'9'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto numberTableRaw{ genNumberTable() };

	inline constexpr const bool* __restrict numberTable{ numberTableRaw.data() };

	struct alignas(8) char_escape_entry {
		uint64_t size{};
		char values[8]{};
	};

	consteval array<char_escape_entry, 256ULL> genCharEscapeEntries() noexcept {
		constexpr char hexDigits[]{ "0123456789ABCDEF" };
		array<char_escape_entry, 256ULL> returnValue{};
		for (uint64_t x{ 0 }; x < 256ULL; ++x) {
			if (x < 0x20) {
				returnValue[x].values[0] = '\\';
				returnValue[x].values[1] = 'u';
				returnValue[x].values[2] = '0';
				returnValue[x].values[3] = '0';
				returnValue[x].values[4] = hexDigits[(x >> 4) & 0xF];
				returnValue[x].values[5] = hexDigits[x & 0xF];
				returnValue[x].size		 = 6;
			} else if (x < 0x80) {
				returnValue[x].values[0] = static_cast<char>(x);
				returnValue[x].size		 = 1;
			} else {
				returnValue[x].values[0] = static_cast<char>(0xEF);
				returnValue[x].values[1] = static_cast<char>(0xBF);
				returnValue[x].values[2] = static_cast<char>(0xBD);
				returnValue[x].size		 = 3;
			}
		}
		auto setEscape = [&](char value, char escaped) {
			auto& entry{ returnValue[static_cast<uint8_t>(value)] };
			entry			= char_escape_entry{};
			entry.values[0] = '\\';
			entry.values[1] = escaped;
			entry.size		= 2;
		};
		setEscape('\b', 'b');
		setEscape('\t', 't');
		setEscape('\n', 'n');
		setEscape('\f', 'f');
		setEscape('\r', 'r');
		setEscape('\"', '\"');
		setEscape('\\', '\\');
		return returnValue;
	}

	alignas(64) inline constexpr auto charEscapeEntriesRaw{ genCharEscapeEntries() };

	inline constexpr const char_escape_entry* charEscapeEntries{ charEscapeEntriesRaw.data() };

	template<typename value_type> JSONIFIER_INLINE constexpr value_type&& forward(remove_reference_t<value_type>& t JSONIFIER_LIFETIME_BOUND) noexcept {
		return static_cast<value_type&&>(t);
	}

	template<typename value_type> JSONIFIER_INLINE constexpr remove_reference_t<value_type>&& move(value_type&& value) noexcept {
		return static_cast<remove_reference_t<value_type>&&>(value);
	}

	template<typename value_type>
		requires(std::is_rvalue_reference_v<value_type>)
	JSONIFIER_INLINE constexpr value_type&& forward(remove_reference_t<value_type>&& t) noexcept {
		static_assert(!std::is_lvalue_reference_v<value_type>, "value_type cannot be an lvalue reference (e.g., U&).");
		return static_cast<value_type&&>(t);
	}

	struct swap_fn {
		template<typename value_type, std::size_t size> JSONIFIER_INLINE constexpr void operator()(value_type (&lhs)[size], value_type (&rhs)[size]) const
			noexcept(noexcept((*this)(lhs[0], rhs[0]))) {
			for (std::size_t index{ 0 }; index < size; ++index) {
				(*this)(lhs[index], rhs[index]);
			}
		}

		template<typename value_type>
			requires(std::is_move_constructible_v<value_type> && std::is_move_assignable_v<value_type>)
		JSONIFIER_INLINE constexpr void operator()(value_type& lhs, value_type& rhs) const
			noexcept(std::is_nothrow_move_constructible_v<value_type> && std::is_nothrow_move_assignable_v<value_type>) {
			value_type temp{ internal::move(lhs) };
			lhs = internal::move(rhs);
			rhs = internal::move(temp);
		}
	};

	inline constexpr swap_fn swap{};

	template<uint64_t bytesProcessedNew, typename simd_type, typename integer_type_new, integer_type_new maskNew> struct type_holder {
		static constexpr uint64_t bytesProcessed{ bytesProcessedNew };
		static constexpr integer_type_new mask{ maskNew };
		using type		   = simd_type;
		using integer_type = integer_type_new;
	};

	template<typename value_type> struct get_int_type {
		using type = conditional_t<std::is_unsigned_v<value_type>, uint8_t, int8_t>;
	};

	template<uint64_t valueNew> struct integral_constant {
		static constexpr uint64_t value{ valueNew };

		JSONIFIER_INLINE constexpr uint64_t operator()() const noexcept {
			return value;
		}

		JSONIFIER_INLINE constexpr operator uint64_t() const noexcept {
			return value;
		}
	};

	template<uint64_t index> using tag = integral_constant<index>;

	template<uint64_t... indices> struct integer_sequence {};

	template<typename sequence_one, typename sequence_two> struct concat_sequence;

	template<uint64_t... firstValues, uint64_t... secondValues> struct concat_sequence<integer_sequence<firstValues...>, integer_sequence<secondValues...>> {
		using type = integer_sequence<firstValues..., (secondValues + sizeof...(firstValues))...>;
	};

	template<uint64_t count> struct make_sequence_impl {
		using half_type		 = typename make_sequence_impl<count / 2>::type;
		using remainder_type = typename make_sequence_impl<count - count / 2>::type;
		using type			 = typename concat_sequence<half_type, remainder_type>::type;
	};

	template<> struct make_sequence_impl<0ULL> {
		using type = integer_sequence<>;
	};

	template<> struct make_sequence_impl<1ULL> {
		using type = integer_sequence<0>;
	};

	template<uint64_t count> using make_integer_sequence = typename make_sequence_impl<count>::type;

	template<typename integer_sequence, uint64_t offset> struct offset_sequence;

	template<uint64_t... indices, uint64_t offset> struct offset_sequence<integer_sequence<indices...>, offset> {
		using type = integer_sequence<indices + offset...>;
	};

	template<typename integer_sequence, uint64_t step> struct step_sequence;

	template<uint64_t... indices, uint64_t stepNew> struct step_sequence<integer_sequence<indices...>, stepNew> {
		using type = integer_sequence<indices * stepNew...>;
	};

	template<typename integer_sequence, uint64_t step> using step_sequence_t = typename step_sequence<integer_sequence, step>::type;

	template<uint64_t start, uint64_t end, uint64_t step>
		requires(end >= start && step > 0)
	using make_stepped_range_sequence = typename offset_sequence<step_sequence_t<make_integer_sequence<(end - start + step - 1) / step>, step>, start>::type;

	template<template<auto...> typename functor_type, typename integer_sequence, auto...> struct functor_runner;

	template<template<auto...> typename functor_type, uint64_t... indices, auto... values> struct functor_runner<functor_type, integer_sequence<indices...>, values...> {
		template<typename... arg_types> JSONIFIER_INLINE static auto implAnd([[maybe_unused]] arg_types&&... args) noexcept {
			return (functor_type<values...>::template impl<indices>(internal::forward<arg_types>(args)...) && ...);
		}

		template<typename... arg_types> JSONIFIER_INLINE static auto impl([[maybe_unused]] arg_types&&... args) noexcept {
			return (functor_type<values...>::template impl<indices>(internal::forward<arg_types>(args)...), ...);
		}
	};

	template<template<auto...> typename functor_type, uint64_t... indices, uint64_t offsetVal, auto... values>
	struct functor_runner<functor_type, offset_sequence<integer_sequence<indices...>, offsetVal>, values...> {
		template<typename... arg_types> JSONIFIER_INLINE static auto implAnd([[maybe_unused]] arg_types&&... args) noexcept {
			return (functor_type<values...>::template impl<indices + offsetVal>(internal::forward<arg_types>(args)...) && ...);
		}

		template<typename... arg_types> JSONIFIER_INLINE static auto impl([[maybe_unused]] arg_types&&... args) noexcept {
			return (functor_type<values...>::template impl<indices + offsetVal>(internal::forward<arg_types>(args)...), ...);
		}
	};

	template<auto multiple, typename value_type = decltype(multiple)> JSONIFIER_INLINE constexpr value_type roundDownToMultiple(value_type value) noexcept {
		if constexpr ((multiple & (multiple - 1)) == 0) {
			constexpr auto notMulSub1{ ~(multiple - 1) };
			return value & notMulSub1;
		} else {
			if constexpr (std::is_signed_v<value_type>) {
				return value >= 0 ? (value / multiple) * multiple : ((value - multiple + 1) / multiple) * multiple;
			} else {
				return (value / multiple) * multiple;
			}
		}
	}

	template<auto multiple, typename value_type = decltype(multiple)> JSONIFIER_INLINE constexpr value_type roundUpToMultiple(value_type value) noexcept {
		if constexpr ((multiple & (multiple - 1)) == 0) {
			constexpr auto mulSub1{ multiple - 1 };
			constexpr auto notMulSub1{ ~mulSub1 };
			return (value + static_cast<value_type>(mulSub1)) & static_cast<value_type>(notMulSub1);
		} else {
			const auto remainder{ value % multiple };
			return remainder == 0 ? value : value + (multiple - remainder);
		}
	}

	template<typename function_type, typename sequence_type> struct visit_impl;

	template<typename function_type, uint64_t... indices> struct visit_impl<function_type, integer_sequence<indices...>> {
		template<typename variant_type, typename... arg_types> JSONIFIER_INLINE static constexpr void impl(variant_type&& variant, arg_types&&... args) noexcept {
			const auto idx{ variant.index() };
			static_cast<void>((
				(idx == indices ? (function_type::impl(std::get<indices>(internal::forward<variant_type>(variant)), internal::forward<arg_types>(args)...), true) : false) || ...));
		}
	};

	template<typename function_type, typename variant_type, typename... arg_types> JSONIFIER_INLINE constexpr void visit(variant_type&& variant, arg_types&&... args) noexcept {
		visit_impl<function_type, make_integer_sequence<std::variant_size_v<base_t<variant_type>>>>::impl(internal::forward<variant_type>(variant),
			internal::forward<arg_types>(args)...);
	}

	template<integral_types value_type01, integral_types value_type02> JSONIFIER_INLINE constexpr value_type01 max(value_type01 value1, value_type02 value2) noexcept {
		return value1 > static_cast<value_type01>(value2) ? value1 : static_cast<value_type01>(value2);
	}

	template<integral_types value_type01, integral_types value_type02> JSONIFIER_INLINE constexpr value_type01 min(value_type01 value1, value_type02 value2) noexcept {
		return value1 < static_cast<value_type01>(value2) ? value1 : static_cast<value_type01>(value2);
	}

	JSONIFIER_INLINE constexpr uint64_t strLen(const char* input) noexcept {
		uint64_t returnVal{};
		if (input) {
			while (input[returnVal] != '\0') {
				++returnVal;
			}
		}
		return returnVal;
	}

	template<uint_types value_type> struct val_loader {
		static constexpr uint64_t typeSize{ sizeof(value_type) };
		template<typename char_type>
			requires(sizeof(char_type) == 1 && integral_types<char_type>)
		JSONIFIER_INLINE static constexpr value_type impl(const char_type* chars) noexcept {
			if constexpr (typeSize == 1) {
				return static_cast<value_type>(static_cast<uint8_t>(*chars));
			} else {
				if consteval {
					value_type value{};
					for (size_t index = 0; index < typeSize; ++index) {
						value |= static_cast<value_type>(static_cast<uint8_t>(chars[index])) << (index * 8);
					}
					return value;
				} else {
					value_type value;
					pow2_memcpy::template impl<typeSize>(&value, chars);
					if constexpr (std::endian::native == std::endian::big) {
						value = std::byteswap(value);
					}
					return value;
				}
			}
		}
	};

	template<typename value_type> struct digit_sizes;

	template<uint64_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 20 };
	};

	template<int64_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 20 };
	};

	template<uint32_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 10 };
	};

	template<int32_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 11 };
	};

	template<uint16_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 5 };
	};

	template<int16_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 6 };
	};

	template<uint8_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 3 };
	};

	template<int8_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 4 };
	};

	template<float32_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 17 };
	};

	template<float64_types value_type> struct digit_sizes<value_type> {
		static constexpr uint64_t value{ 34 };
	};

	template<typename value_type> inline constexpr uint64_t digit_size_v{ digit_sizes<value_type>::value };

	template<char_types value_type> struct char_sizes {
		static constexpr uint64_t value{ 16 };
	};

	template<typename value_type> inline constexpr uint64_t char_size_v{ char_sizes<value_type>::value };

	inline constexpr uint64_t registerWidth{ cpu_properties::getValue(cpu_property_types::simd_alignment) };

	template<uint64_t size> struct mem_chunk {
		std::byte bytes[size];
	};

	template<uint64_t size> JSONIFIER_INLINE void storeChunk(std::byte* dst, const mem_chunk<size>& chunk) noexcept {
		pow2_memcpy::template impl<size>(dst, &chunk);
	}

	struct copy_load {
		template<uint64_t size> JSONIFIER_INLINE static mem_chunk<size> impl(const std::byte* src) noexcept {
			mem_chunk<size> chunk;
			pow2_memcpy::template impl<size>(&chunk, src);
			return chunk;
		}
	};

	struct fill_load {
		template<std::byte value, uint64_t size> JSONIFIER_INLINE static mem_chunk<size> impl() noexcept {
			mem_chunk<size> chunk;
			pow2_memset::template impl<value, size>(&chunk);
			return chunk;
		}
	};

	template<typename load_op_type, uint64_t chunkSize> struct memop_chunk {
		template<auto... values, typename... arg_types> JSONIFIER_INLINE static mem_chunk<chunkSize> load([[maybe_unused]] uint64_t offset, arg_types... args) noexcept {
			return load_op_type::template impl<values..., chunkSize>((args + offset)...);
		}
	};

	template<uint64_t bucketSize, typename load_op_type, typename sequence_type> struct memop_runner_impl;

	template<uint64_t bucketSize, typename load_op_type, uint64_t... indices> struct memop_runner_impl<bucketSize, load_op_type, integer_sequence<indices...>> {
		static_assert(std::has_single_bit(bucketSize), "Sorry, but buckets must be a power-of-2 size.");
		static constexpr uint64_t chunkSize{ bucketSize < registerWidth ? bucketSize : registerWidth };
		using chunk_type = memop_chunk<load_op_type, chunkSize>;

		template<auto... values, typename... arg_types> JSONIFIER_INLINE static void impl(std::byte* dst, uint64_t byteCount, arg_types... args) noexcept {
			const uint64_t tailOffset = byteCount - bucketSize;
			const mem_chunk<chunkSize> head[]{ chunk_type::template load<values...>(indices * chunkSize, args...)... };
			const mem_chunk<chunkSize> tail[]{ chunk_type::template load<values...>(tailOffset + indices * chunkSize, args...)... };
			(storeChunk<chunkSize>(dst + indices * chunkSize, head[indices]), ...);
			(storeChunk<chunkSize>(dst + tailOffset + indices * chunkSize, tail[indices]), ...);
		}
	};

	template<typename load_op_type, uint64_t bucketSize> struct memop_runner {
		static_assert(std::has_single_bit(bucketSize), "Sorry, but buckets must be a power-of-2 size.");
		static constexpr uint64_t chunkSize{ bucketSize < registerWidth ? bucketSize : registerWidth };
		static constexpr uint64_t chunkCount{ bucketSize / chunkSize };

		template<auto... values, typename... arg_types> JSONIFIER_INLINE static void impl(std::byte* dst, uint64_t byteCount, arg_types... args) noexcept {
			memop_runner_impl<bucketSize, load_op_type, make_integer_sequence<chunkCount>>::template impl<values...>(dst, byteCount, args...);
		}
	};

	template<uint64_t bucketSize> using copy_runner = memop_runner<copy_load, bucketSize>;

	template<uint64_t bucketSize> using fill_runner = memop_runner<fill_load, bucketSize>;

	inline constexpr uint64_t smallCopyLimit{ 16 };

	struct small_memcpy {
		template<auto... values> JSONIFIER_INLINE static void impl(std::byte* __restrict dst, uint64_t byteCount, const std::byte* __restrict src) noexcept {
			if (byteCount >= 4) {
				const uint64_t inner = static_cast<uint64_t>(byteCount >= 8) << 2;
				const uint64_t outer = byteCount - 4;
				pow2_memcpy::template impl<4>(dst, src);
				pow2_memcpy::template impl<4>(dst + inner, src + inner);
				pow2_memcpy::template impl<4>(dst + outer - inner, src + outer - inner);
				pow2_memcpy::template impl<4>(dst + outer, src + outer);
			} else if (byteCount != 0) {
				const uint64_t middle = byteCount >> 1;
				const std::byte first = src[0];
				const std::byte mid	  = src[middle];
				const std::byte last  = src[byteCount - 1];
				dst[0]				  = first;
				dst[middle]			  = mid;
				dst[byteCount - 1]	  = last;
			}
		}
	};

	struct small_memset {
		template<std::byte value> JSONIFIER_INLINE static void impl(std::byte* __restrict dst, uint64_t byteCount) noexcept {
			if (byteCount >= 8) {
				pow2_memset::template impl<value, 8>(dst);
				pow2_memset::template impl<value, 8>(dst + byteCount - 8);
			} else if (byteCount >= 4) {
				pow2_memset::template impl<value, 4>(dst);
				pow2_memset::template impl<value, 4>(dst + byteCount - 4);
			} else if (byteCount >= 2) {
				pow2_memset::template impl<value, 2>(dst);
				pow2_memset::template impl<value, 2>(dst + byteCount - 2);
			} else if (byteCount != 0) {
				*dst = value;
			}
		}
	};

	inline constexpr uint64_t firstPairSize{ std::bit_floor(smallCopyLimit + 1) };
	inline constexpr uint64_t largestPairSize{ 128 };

	template<uint64_t maxBytes> inline constexpr uint64_t topPairSize{ std::bit_floor(maxBytes) < largestPairSize ? std::bit_floor(maxBytes) : largestPairSize };

	template<uint64_t maxBytes> inline constexpr uint64_t pairClassCount{
		topPairSize<maxBytes> < firstPairSize ? 0 : static_cast<uint64_t>(std::bit_width(topPairSize<maxBytes>) - std::bit_width(firstPairSize)) + 1
	};

	struct small_memmove {
		template<auto... values> JSONIFIER_INLINE static void impl(std::byte* dst, uint64_t byteCount, const std::byte* src) noexcept {
			if (byteCount >= 8) {
				const mem_chunk<8> head = copy_load::template impl<8>(src);
				const mem_chunk<8> tail = copy_load::template impl<8>(src + byteCount - 8);
				storeChunk<8>(dst, head);
				storeChunk<8>(dst + byteCount - 8, tail);
			} else if (byteCount >= 4) {
				const mem_chunk<4> head = copy_load::template impl<4>(src);
				const mem_chunk<4> tail = copy_load::template impl<4>(src + byteCount - 4);
				storeChunk<4>(dst, head);
				storeChunk<4>(dst + byteCount - 4, tail);
			} else if (byteCount != 0) {
				const uint64_t middle = byteCount >> 1;
				const std::byte first = src[0];
				const std::byte mid	  = src[middle];
				const std::byte last  = src[byteCount - 1];
				dst[0]				  = first;
				dst[middle]			  = mid;
				dst[byteCount - 1]	  = last;
			}
		}
	};

	template<template<uint64_t> typename runner_type, typename small_op_type, typename fallback_op_type, typename sequence_type> struct fold_dispatcher;

	template<template<uint64_t> typename runner_type, typename small_op_type, typename fallback_op_type, uint64_t... classIndices>
	struct fold_dispatcher<runner_type, small_op_type, fallback_op_type, integer_sequence<classIndices...>> {
		template<uint64_t pairSize, auto... values, typename... arg_types> JSONIFIER_INLINE static bool tryPair(std::byte* dst, uint64_t byteCount, arg_types... args) noexcept {
			if (byteCount <= pairSize * 2) {
				runner_type<pairSize>::template impl<values...>(dst, byteCount, args...);
				return true;
			}
			return false;
		}

		template<auto... values, typename... arg_types> JSONIFIER_INLINE static void impl(std::byte* dst, uint64_t byteCount, arg_types... args) noexcept {
			if (byteCount <= smallCopyLimit) {
				small_op_type::template impl<values...>(dst, byteCount, args...);
			} else if (!(tryPair<(firstPairSize << classIndices), values...>(dst, byteCount, args...) || ...)) {
				fallback_op_type::template impl<values...>(dst, byteCount, args...);
			}
		}
	};

	constexpr bool pairsCover(uint64_t maxBytes, uint64_t pairSize, uint64_t classCount) noexcept {
		return classCount != 0 && maxBytes <= pairSize * 2;
	}

	template<uint64_t maxBytes> inline constexpr bool pairsCoverMax{ pairsCover(maxBytes, topPairSize<maxBytes>, pairClassCount<maxBytes>) };

	template<uint64_t maxBytes, template<uint64_t> typename runner_type, typename wrapper_type> using bounded_fallback =
		conditional_t<pairsCoverMax<maxBytes>, runner_type<topPairSize<maxBytes>>, wrapper_type>;

	template<uint64_t maxBytes> using memcpy_dispatcher =
		fold_dispatcher<copy_runner, small_memcpy, bounded_fallback<maxBytes, copy_runner, memcpy_wrapper>, make_integer_sequence<pairClassCount<maxBytes>>>;

	template<uint64_t maxBytes> using memset_dispatcher =
		fold_dispatcher<fill_runner, small_memset, bounded_fallback<maxBytes, fill_runner, memset_wrapper>, make_integer_sequence<pairClassCount<maxBytes>>>;

	template<uint64_t maxBytes> using memmove_dispatcher =
		fold_dispatcher<copy_runner, small_memmove, bounded_fallback<maxBytes, copy_runner, memmove_wrapper>, make_integer_sequence<pairClassCount<maxBytes>>>;

#if JSONIFIER_AVX512 && JSONIFIER_HAS_BMI2
	inline constexpr uint64_t maskedWidth{ 64 };

	JSONIFIER_INLINE __mmask64 lengthMask(uint64_t byteCount) noexcept {
		return _bzhi_u64(~0ull, static_cast<uint32_t>(byteCount));
	}

	struct masked_memset {
		template<std::byte value> JSONIFIER_INLINE static void impl(std::byte* dst, uint64_t byteCount) noexcept {
			const __m512i fill{ _mm512_set1_epi8(static_cast<char>(value)) };
			if (byteCount <= maskedWidth) {
				_mm512_mask_storeu_epi8(dst, lengthMask(byteCount), fill);
			} else {
				_mm512_storeu_si512(dst, fill);
				_mm512_mask_storeu_epi8(dst + maskedWidth, lengthMask(byteCount - maskedWidth), fill);
			}
		}
	};

	template<uint64_t maxBytes> JSONIFIER_INLINE bool fitsMasked(uint64_t byteCount) noexcept {
		return maxBytes <= maskedWidth * 2 || byteCount <= maskedWidth * 2;
	}

	template<std::byte value, uint64_t maxBytes> JSONIFIER_INLINE void jsonifierMemsetUpTo(void* __restrict dst, uint64_t byteCount) noexcept {
		if (fitsMasked<maxBytes>(byteCount)) {
			masked_memset::template impl<value>(static_cast<std::byte*>(dst), byteCount);
		} else {
			memset_dispatcher<maxBytes>::template impl<value>(static_cast<std::byte*>(dst), byteCount);
		}
	}
#else
	template<std::byte value, uint64_t maxBytes> JSONIFIER_INLINE void jsonifierMemsetUpTo(void* __restrict dst, uint64_t byteCount) noexcept {
		memset_dispatcher<maxBytes>::template impl<value>(static_cast<std::byte*>(dst), byteCount);
	}
#endif

	template<uint64_t maxBytes> JSONIFIER_INLINE void jsonifierMemcpyUpTo(void* __restrict dst, const void* __restrict src, uint64_t byteCount) noexcept {
		memcpy_dispatcher<maxBytes>::impl(static_cast<std::byte*>(dst), byteCount, static_cast<const std::byte*>(src));
	}

	JSONIFIER_INLINE void jsonifierMemcpy(void* __restrict dst, const void* __restrict src, uint64_t byteCount) noexcept {
		jsonifierMemcpyUpTo<std::numeric_limits<uint64_t>::max()>(dst, src, byteCount);
	}

	template<std::byte value> JSONIFIER_INLINE void jsonifierMemset(void* __restrict dst, uint64_t byteCount) noexcept {
		jsonifierMemsetUpTo<value, std::numeric_limits<uint64_t>::max()>(dst, byteCount);
	}

	template<uint64_t maxBytes> JSONIFIER_INLINE void jsonifierMemmoveUpTo(void* dst, const void* src, uint64_t byteCount) noexcept {
		memmove_dispatcher<maxBytes>::impl(static_cast<std::byte*>(dst), byteCount, static_cast<const std::byte*>(src));
	}

	JSONIFIER_INLINE void jsonifierMemmove(void* dst, const void* src, uint64_t byteCount) noexcept {
		jsonifierMemmoveUpTo<std::numeric_limits<uint64_t>::max()>(dst, src, byteCount);
	}

}
#include <jsonifier-incl/containers/tuple.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal::simd {

#if JSONIFIER_NEON || JSONIFIER_SVE2
	using avx_integer_list = type_list_t<type_holder<64, simd_type_wrapper<avx_types::m512>, uint64_t, 64>, type_holder<32, simd_type_wrapper<avx_types::m256>, uint32_t, 32>,
		type_holder<16, simd_type_wrapper<avx_types::m128>, uint64_t, 16>>;
	using avx_list		   = type_list_t<type_holder<64, simd_type_wrapper<avx_types::m512>, uint64_t, std::numeric_limits<uint64_t>::max()>,
		type_holder<32, simd_type_wrapper<avx_types::m256>, uint32_t, std::numeric_limits<uint32_t>::max()>,
		type_holder<16, simd_type_wrapper<avx_types::m128>, uint64_t, std::numeric_limits<uint64_t>::max()>>;
#else
	using avx_integer_list = type_list_t<type_holder<64, simd_type_wrapper<avx_types::m512>, uint64_t, 64>, type_holder<32, simd_type_wrapper<avx_types::m256>, uint32_t, 32>,
		type_holder<16, simd_type_wrapper<avx_types::m128>, uint16_t, 16>>;
	using avx_list		   = type_list_t<type_holder<64, simd_type_wrapper<avx_types::m512>, uint64_t, std::numeric_limits<uint64_t>::max()>,
		type_holder<32, simd_type_wrapper<avx_types::m256>, uint32_t, std::numeric_limits<uint32_t>::max()>,
		type_holder<16, simd_type_wrapper<avx_types::m128>, uint16_t, std::numeric_limits<uint16_t>::max()>>;
#endif
}
