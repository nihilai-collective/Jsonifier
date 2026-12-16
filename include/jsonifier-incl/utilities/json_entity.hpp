/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/json_entity.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/reflection.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<auto memberPtrNew, string_literal nameNew> struct json_entity_temp {
		using member_type = remove_class_pointer_t<decltype(memberPtrNew)>;
		using class_type  = remove_member_pointer_t<decltype(memberPtrNew)>;
		static constexpr member_type class_type::* memberPtr{ memberPtrNew };
		static constexpr string_literal name{ nameNew };
	};

	template<auto memberPtrNew, string_literal nameNew, uint64_t indexNew, uint64_t maxIndex> struct json_entity {
		using member_type = remove_class_pointer_t<decltype(memberPtrNew)>;
		using class_type  = remove_member_pointer_t<decltype(memberPtrNew)>;
		static constexpr member_type class_type::* memberPtr{ memberPtrNew };
		static constexpr bool isItLast{ indexNew == maxIndex - 1 };
		static constexpr string_literal name{ nameNew };
		static constexpr uint64_t index{ indexNew };
	};

	template<uint64_t maxIndex, uint64_t index, auto value> inline constexpr decltype(auto) makeJsonEntityAuto() noexcept {
		if constexpr (json_entity_types<decltype(value)>) {
			return json_entity<value.memberPtr, value.name, index, maxIndex>{};
		} else {
			constexpr auto nameNew{ getName<value>() };
			return json_entity<value, stringLiteralFromView<nameNew.size()>(nameNew), index, maxIndex>{};
		}
	}

	template<typename sequence_type, auto... values> struct create_value_impl;

	template<uint64_t... indices, auto... values> struct create_value_impl<integer_sequence<indices...>, values...> {
		static consteval auto impl() noexcept {
			static_assert((json_entity_convertible_types<decltype(values)> && ...), "All arguments passed to createValue must be convertible to a json_entity.");
			return makeTuple(makeJsonEntityAuto<sizeof...(values), indices, values>()...);
		}
	};

	template<auto element, typename value_type_new> JSONIFIER_INLINE decltype(auto) getMember(value_type_new& value) noexcept {
		using value_type = remove_cvref_t<decltype(element)>;
		if constexpr (std::is_member_object_pointer_v<value_type>) {
			return value.*element;
		} else if constexpr (std::is_pointer_v<value_type>) {
			return *element;
		} else {
			return element;
		}
	}

}

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE {

	template<auto... values> constexpr auto createValue() noexcept {
		return internal::create_value_impl<internal::make_integer_sequence<sizeof...(values)>, values...>::impl();
	}

	template<auto memberPtr, internal::string_literal nameNew> consteval auto makeJsonEntity() noexcept {
		return internal::json_entity_temp<memberPtr, nameNew>{};
	}

}
