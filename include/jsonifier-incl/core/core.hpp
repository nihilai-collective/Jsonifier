/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/core/core.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/utility.hpp>
#include <jsonifier-incl/utilities/string_view.hpp>
#include <jsonifier-incl/utilities/string_literal.hpp>
#include <jsonifier-incl/containers/tuple.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	struct tuple_reference {
		string_view key{};
		uint8_t oldIndex{};
	};

	struct tuple_references {
		const tuple_reference* rootPtr{};
		uint64_t count{};
	};

	template<typename integer_sequence> struct tuple_ref_collector;

	template<uint64_t... indices> struct tuple_ref_collector<integer_sequence<indices...>> {
		template<uint64_t index, typename tuple_type, uint64_t maxIndex>
		static consteval void impl(const tuple_type& tuple, array<tuple_reference, maxIndex>& tupleRefsRaw) noexcept {
			tupleRefsRaw[index].oldIndex = static_cast<uint8_t>(index);
			const auto& potentialKey{ getBecauseOtherLibAuthorsResolve<index>(tuple) };
			if constexpr (named_types<decltype(potentialKey)>) {
				tupleRefsRaw[index].key = escapedKeyLiteral<remove_cvref_t<decltype(potentialKey)>::name>.operator string_view();
			}
		}

		template<typename tuple_type, uint64_t maxIndex> static consteval void impl(const tuple_type& tuple, array<tuple_reference, maxIndex>& tupleRefsRaw) noexcept {
			(impl<indices>(tuple, tupleRefsRaw), ...);
		}
	};

	template<typename tuple_type> consteval auto collectTupleRefs(const tuple_type& tuple) noexcept -> array<tuple_reference, tupleSizeOf<remove_cvref_t<tuple_type>>> {
		static constexpr auto tupleSize{ tupleSizeOf<remove_cvref_t<tuple_type>> };
		array<tuple_reference, tupleSize> tupleRefsRaw{};
		tuple_ref_collector<make_integer_sequence<tupleSize>>::impl(tuple, tupleRefsRaw);
		return tupleRefsRaw;
	}

	template<typename comparator_type, uint64_t size> consteval array<tuple_reference, size> sortTupleRefs(const array<tuple_reference, size>& tupleRefsRaw) noexcept {
		array<tuple_reference, size> returnValues{ tupleRefsRaw };
		for (uint64_t i{ 1 }; i < size; ++i) {
			auto key{ returnValues[i] };
			int64_t j{ static_cast<int64_t>(i) - 1 };
			while (j >= 0 && comparator_type::impl(returnValues[static_cast<uint64_t>(j)], key)) {
				returnValues[static_cast<uint64_t>(j + 1)] = returnValues[static_cast<uint64_t>(j)];
				--j;
			}
			returnValues[static_cast<uint64_t>(j + 1)] = key;
		}
		return returnValues;
	}

	struct by_first_byte {
		static consteval bool impl(const tuple_reference& lhs, const tuple_reference& rhs) noexcept {
			const uint64_t lhsByte{ lhs.key.size() ? static_cast<uint8_t>(lhs.key[0]) : 0ull };
			const uint64_t rhsByte{ rhs.key.size() ? static_cast<uint8_t>(rhs.key[0]) : 0ull };
			return lhsByte < rhsByte;
		}
	};

	struct by_length {
		static consteval bool impl(const tuple_reference& lhs, const tuple_reference& rhs) noexcept {
			return lhs.key.size() < rhs.key.size();
		}
	};

	template<uint64_t size> consteval tuple_references consolidateTupleRefs(const array<tuple_reference, size>& tupleRefsRaw) noexcept {
		tuple_references returnValues{};
		if constexpr (size > 0) {
			returnValues.rootPtr = &tupleRefsRaw[0];
			returnValues.count	 = size;
		}
		return returnValues;
	}

	template<typename value_type> inline constexpr auto tupleRefs{ collectTupleRefs(core<remove_cvref_t<value_type>>::parseValue) };
	template<typename value_type> inline constexpr auto tupleReferences{ consolidateTupleRefs(tupleRefs<value_type>) };
	template<typename value_type> inline constexpr auto sortedTupleReferencesByLength{ sortTupleRefs<by_length>(tupleRefs<value_type>) };
	template<typename value_type> inline constexpr auto tupleReferencesByLength{ consolidateTupleRefs(sortedTupleReferencesByLength<value_type>) };
	template<typename value_type> inline constexpr auto sortedTupleReferencesByFirstByte{ sortTupleRefs<by_first_byte>(tupleRefs<value_type>) };
	template<typename value_type> inline constexpr auto tupleReferencesByFirstByte{ consolidateTupleRefs(sortedTupleReferencesByFirstByte<value_type>) };

	// Idea for this interface sampled from Stephen Berry and his library, Glaze library: https://github.com/stephenberry/glaze
	template<typename value_type> using core_tuple_type = decltype(core<base_t<value_type>>::parseValue);
	template<typename value_type> inline constexpr uint64_t coreTupleSize{ tupleSizeOf<core_tuple_type<value_type>> };

	enum class codegen_directions {
		parse,
		serialize,
	};

	template<codegen_directions direction> struct codegen_weights;

	template<> struct codegen_weights<codegen_directions::parse> {
		static constexpr uint64_t containerOverhead{ 2 };
		static constexpr uint64_t optionalOverhead{ 1 };
		static constexpr uint64_t memberOverhead{ 1 };
		static constexpr uint64_t floatLeaf{ 3 };
		static constexpr uint64_t stringLeaf{ 2 };
		static constexpr uint64_t plainLeaf{ 1 };
	};

	template<> struct codegen_weights<codegen_directions::serialize> {
		static constexpr uint64_t containerOverhead{ 2 };
		static constexpr uint64_t optionalOverhead{ 1 };
		static constexpr uint64_t memberOverhead{ 1 };
		static constexpr uint64_t floatLeaf{ 4 };
		static constexpr uint64_t stringLeaf{ 2 };
		static constexpr uint64_t plainLeaf{ 1 };
	};

#if JSONIFIER_COMPILER_MSVC
	inline constexpr uint64_t maxParseInlineCost{ 16 };
	inline constexpr uint64_t maxSerializeInlineCost{ 8 };
#elif JSONIFIER_COMPILER_CLANG && JSONIFIER_PLATFORM_MAC
	inline constexpr uint64_t maxParseInlineCost{ 128 };
	inline constexpr uint64_t maxSerializeInlineCost{ 24 };
#else
	inline constexpr uint64_t maxParseInlineCost{ 64 };
	inline constexpr uint64_t maxSerializeInlineCost{ 17 };
#endif

	template<typename value_type, codegen_directions direction, uint64_t budget> struct codegen_cost;

	template<uint64_t budget> consteval bool fitsCodegenBudget(uint64_t total) noexcept {
		return total <= budget;
	}

	template<uint64_t budget> consteval uint64_t saturateCodegenCost(uint64_t total) noexcept {
		return total > budget ? budget + 1 : total;
	}

	template<codegen_directions direction, uint64_t budget, typename... child_types> struct summed_codegen_cost {
		static constexpr uint64_t value{ saturateCodegenCost<budget>((0ull + ... + codegen_cost<base_t<child_types>, direction, budget>::value)) };
	};

	template<codegen_directions direction, uint64_t budget, uint64_t overhead, typename child_type> struct wrapped_codegen_cost {
		static consteval uint64_t impl() noexcept {
			if constexpr (budget < overhead) {
				return budget + 1;
			} else {
				return saturateCodegenCost<budget>(overhead + codegen_cost<base_t<child_type>, direction, budget - overhead>::value);
			}
		}

		static constexpr uint64_t value{ impl() };
	};

	template<typename value_type, codegen_directions direction, uint64_t budget, typename index_sequence> struct object_codegen_cost;

	template<typename value_type, codegen_directions direction, uint64_t budget, uint64_t... indices>
	struct object_codegen_cost<value_type, direction, budget, integer_sequence<indices...>> {
		static constexpr uint64_t memberOverheads{ codegen_weights<direction>::memberOverhead * sizeof...(indices) };
		static constexpr uint64_t value{ saturateCodegenCost<budget>(memberOverheads +
			summed_codegen_cost<direction, budget,
				typename remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<indices>(core<value_type>::parseValue))>::member_type...>::value) };
	};

	template<typename value_type, codegen_directions direction, uint64_t budget, typename index_sequence> struct tuple_codegen_cost;

	template<typename value_type, codegen_directions direction, uint64_t budget, uint64_t... indices>
	struct tuple_codegen_cost<value_type, direction, budget, integer_sequence<indices...>> {
		static constexpr uint64_t value{ summed_codegen_cost<direction, budget, decltype(get<indices>(std::declval<value_type&>()))...>::value };
	};

	template<typename value_type, codegen_directions direction, uint64_t budget, typename index_sequence> struct variant_codegen_cost;

	template<typename value_type, codegen_directions direction, uint64_t budget, uint64_t... indices>
	struct variant_codegen_cost<value_type, direction, budget, integer_sequence<indices...>> {
		static constexpr uint64_t value{ summed_codegen_cost<direction, budget, decltype(std::get<indices>(std::declval<value_type&>()))...>::value };
	};

	template<typename value_type, codegen_directions direction, uint64_t budget> struct codegen_cost {
		using weights = codegen_weights<direction>;

		static consteval uint64_t impl() noexcept {
			if constexpr (float_types<value_type>) {
				return weights::floatLeaf;
			} else if constexpr (string_types<value_type> || string_view_types<value_type>) {
				return weights::stringLeaf;
			} else if constexpr (bool_types<value_type> || number_types<value_type> || any_enum_types<value_type> || always_null_types<value_type>) {
				return weights::plainLeaf;
			} else if constexpr (budget == 0) {
				return 1;
			} else if constexpr (jsonifier_object_types<value_type>) {
				return object_codegen_cost<value_type, direction, budget, make_integer_sequence<coreTupleSize<value_type>>>::value;
			} else if constexpr (map_types<value_type>) {
				return wrapped_codegen_cost<direction, budget, weights::containerOverhead, typename value_type::mapped_type>::value;
			} else if constexpr (vector_types<value_type>) {
				return wrapped_codegen_cost<direction, budget, weights::containerOverhead, typename value_type::value_type>::value;
			} else if constexpr (raw_array_types<value_type>) {
				return wrapped_codegen_cost<direction, budget, weights::containerOverhead, decltype(std::declval<value_type&>()[0])>::value;
			} else if constexpr (tuple_types<value_type>) {
				return tuple_codegen_cost<value_type, direction, budget, make_integer_sequence<tupleSizeOf<value_type>>>::value;
			} else if constexpr (variant_types<value_type>) {
				return variant_codegen_cost<value_type, direction, budget, make_integer_sequence<std::variant_size_v<value_type>>>::value;
			} else if constexpr (optional_types<value_type>) {
				return wrapped_codegen_cost<direction, budget, weights::optionalOverhead, typename value_type::value_type>::value;
			} else if constexpr (unique_ptr_types<value_type> || shared_ptr_types<value_type> || pointer_types<value_type>) {
				return wrapped_codegen_cost<direction, budget, weights::optionalOverhead, decltype(*std::declval<value_type&>())>::value;
			} else {
				return 1;
			}
		}

		static constexpr uint64_t value{ impl() };
	};

	template<typename value_type, codegen_directions direction, uint64_t budget> inline constexpr bool inlineCodegen{
		fitsCodegenBudget<budget>(codegen_cost<base_t<value_type>, direction, budget>::value)
	};

}
