/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/printer.hpp
 */
#pragma once

#include <jsonifier-incl/core/fastio.hpp>
#include <jsonifier-incl/utilities/raw_json_data.hpp>
#include <jsonifier-incl/utilities/json_entity.hpp>
#include <jsonifier-incl/utilities/hash_map.hpp>
#include <jsonifier-incl/parsing/validator.hpp>
#include <jsonifier-incl/utilities/string.hpp>
#include <jsonifier-incl/utilities/error.hpp>
#include <jsonifier-incl/utilities/simd.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<typename value_type, typename = void> struct print_impl;

	struct print {
		template<typename value_type_new, basic_stream_types basic_stream_type> static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth = 0) noexcept {
			using value_type = remove_cvref_t<value_type_new>;
			print_impl<value_type>::impl(internal::forward<value_type_new>(value), os, depth);
		}
	};

	template<typename derived_type_new> struct json_printer {
		template<typename value_type_new, basic_stream_types basic_stream_type> static void printJson(value_type_new&& value, basic_stream_type& os, uint64_t depth = 0) noexcept {
			os << "Printing Json" << '\n';
			print::impl(internal::forward<value_type_new>(value), os, depth);
		}

	  protected:
		inline json_printer() noexcept					   = default;
		json_printer& operator=(json_printer&& other)	   = delete;
		json_printer(json_printer&& other)				   = delete;
		json_printer& operator=(const json_printer& other) = delete;
		json_printer(const json_printer& other)			   = delete;
		inline ~json_printer() noexcept					   = default;
	};

	template<basic_stream_types basic_stream_type> inline void printIndent(basic_stream_type& os, uint64_t depth) noexcept {
		for (uint64_t x{ 0 }; x < depth; ++x) {
			os << "  ";
		}
	}

	template<typename entity_type> struct json_entity_print : public entity_type {
		template<typename value_type, basic_stream_types basic_stream_type>
		inline static void processIndex(const value_type& value, basic_stream_type& os, uint64_t depth) noexcept {
			printIndent(os, depth);
			os << entity_type::name.operator string_view() << " (size: " << sizeof(decltype(value.*entity_type::memberPtr)) << "): ";
			print::impl(value.*entity_type::memberPtr, os, depth + 1);
		}
	};

	template<typename... bases> struct print_map : public bases... {
		template<typename entity_type, typename... arg_types> inline static void iterateValuesImpl(arg_types&&... args) noexcept {
			entity_type::processIndex(internal::forward<arg_types>(args)...);
		}

		template<typename... arg_types> inline static void iterateValues(arg_types&&... args) noexcept {
			(iterateValuesImpl<bases>(internal::forward<arg_types>(args)...), ...);
		}
	};

	template<typename value_type, typename integer_sequence, typename... value_types> struct get_print_base;

	template<typename value_type, uint64_t... index> struct get_print_base<value_type, integer_sequence<index...>> {
		using type = print_map<json_entity_print<remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue))>>...>;
	};

	template<typename value_type> using print_base_t = typename get_print_base<value_type, make_integer_sequence<coreTupleSize<value_type>>>::type;

	template<jsonifier_object_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			static constexpr auto memberCount{ coreTupleSize<value_type> };
			printIndent(os, depth);
			os << "object (members: " << memberCount << ", size: " << sizeof(remove_cvref_t<value_type_new>) << ") {" << '\n';
			if constexpr (memberCount > 0) {
				print_base_t<remove_cvref_t<value_type>>::iterateValues(value, os, depth + 1);
			}
			printIndent(os, depth);
			os << "}" << '\n';
		}
	};

	template<map_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			printIndent(os, depth);
			os << "map (entries: " << value.size() << ", size: " << sizeof(remove_cvref_t<value_type_new>) << ") {" << '\n';
			for (auto iter{ value.begin() }; iter != value.end(); ++iter) {
				printIndent(os, depth + 1);
				os << "key: ";
				print::impl(iter->first, os, depth + 1);
				printIndent(os, depth + 1);
				os << "value: ";
				print::impl(iter->second, os, depth + 1);
			}
			printIndent(os, depth);
			os << "}" << '\n';
		}
	};

	template<typename> struct tuple_element_printer;

	template<uint64_t... indices> struct tuple_element_printer<integer_sequence<indices...>> {
		template<uint64_t index, typename value_type_new, basic_stream_types basic_stream_type>
		inline static void printElement(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			printIndent(os, depth);
			os << "[" << index << "]: ";
			print::impl(get<index>(value), os, depth + 1);
		}

		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			(printElement<indices>(value, os, depth), ...);
		}
	};

	template<tuple_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			static constexpr auto size{ std::tuple_size_v<remove_cvref_t<value_type>> };
			printIndent(os, depth);
			os << "tuple (elements: " << size << ", size: " << sizeof(remove_cvref_t<value_type_new>) << ") {" << '\n';
			tuple_element_printer<make_integer_sequence<size>>::impl(value, os, depth + 1);
			printIndent(os, depth);
			os << "}" << '\n';
		}
	};

	template<vector_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			const auto newSize{ value.size() };
			printIndent(os, depth);
			os << "vector (elements: " << newSize << ", size: " << sizeof(remove_cvref_t<value_type_new>) << ") [" << '\n';
			auto iter{ getBeginIterVec(value) };
			for (int64_t index{ 0 }; index != static_cast<int64_t>(newSize); ++index) {
				printIndent(os, depth + 1);
				os << "[" << index << "]: ";
				print::impl(iter[index], os, depth + 1);
			}
			printIndent(os, depth);
			os << "]" << '\n';
		}
	};

	template<raw_array_types value_type> struct print_impl<value_type> {
		template<template<typename, uint64_t> typename value_type_new, typename value_type_internal, uint64_t size, basic_stream_types basic_stream_type>
		inline static void impl(const value_type_new<value_type_internal, size>& value, basic_stream_type& os, uint64_t depth) noexcept {
			printIndent(os, depth);
			os << "array (elements: " << size << ", size: " << sizeof(value_type_new<value_type_internal, size>) << ") [" << '\n';
			auto iter{ getBeginIterVec(value) };
			for (int64_t index{ 0 }; index != static_cast<int64_t>(size); ++index) {
				printIndent(os, depth + 1);
				os << "[" << index << "]: ";
				print::impl(iter[index], os, depth + 1);
			}
			printIndent(os, depth);
			os << "]" << '\n';
		}
	};

	template<string_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			os << "\"" << value << "\" (length: " << value.size() << ", size: " << sizeof(remove_cvref_t<value_type_new>) << ")" << '\n';
		}
	};

	template<char_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			os << "'" << value << "' (size: " << sizeof(remove_cvref_t<value_type_new>) << ")" << '\n';
		}
	};

	template<any_enum_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			os << static_cast<int64_t>(value) << " (size: " << sizeof(remove_cvref_t<value_type_new>) << ")" << '\n';
		}
	};

	template<number_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			os << value << " (size: " << sizeof(remove_cvref_t<value_type_new>) << ")" << '\n';
		}
	};

	template<bool_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			os << (value ? string_view{ "true" } : string_view{ "false" }) << " (size: " << sizeof(remove_cvref_t<value_type_new>) << ")" << '\n';
		}
	};

	template<always_null_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&&, basic_stream_type& os, uint64_t) noexcept {
			os << "null" << '\n';
		}
	};

	template<pointer_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type>
		inline static void impl(value_type_new&& value, basic_stream_type& os, [[maybe_unused]] uint64_t depth) noexcept {
			if (!value) {
				os << "null" << '\n';
				return;
			}
			os << "* -> ";
			print::impl(*value, os, depth);
		}
	};

	template<unique_ptr_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			if (!value) {
				os << "null" << '\n';
				return;
			}
			os << "unique_ptr -> ";
			print::impl(*value, os, depth);
		}
	};

	template<shared_ptr_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			if (!value) {
				os << "null" << '\n';
				return;
			}
			os << "shared_ptr -> ";
			print::impl(*value, os, depth);
		}
	};

	template<optional_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			if (!value) {
				os << "nullopt" << '\n';
				return;
			}
			print::impl(value.value(), os, depth);
		}
	};

	struct print_visit_functor {
		template<typename value_type, basic_stream_types basic_stream_type>
		JSONIFIER_INLINE static void impl(value_type&& valueNewer, basic_stream_type& osNew, uint64_t depthNew) noexcept {
			print::impl(valueNewer, osNew, depthNew);
		}
	};

	template<variant_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			os << "variant (active index: " << value.index() << ", size: " << sizeof(remove_cvref_t<value_type_new>) << "): ";
			internal::visit<print_visit_functor>(value, os, depth);
		}
	};

	template<raw_json_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&& value, basic_stream_type& os, uint64_t depth) noexcept {
			switch (static_cast<uint64_t>(value.getType())) {
				case static_cast<uint64_t>(json_types::object): {
					const auto& object{ value.getObject() };
					os << "object (size: " << object.size() << ")" << '\n';
					for (const auto& [key, entry]: object) {
						printIndent(os, depth + 1);
						os << key << ": ";
						impl(entry, os, depth + 1);
					}
					return;
				}
				case static_cast<uint64_t>(json_types::array): {
					const auto& array{ value.getArray() };
					os << "array (size: " << array.size() << ")" << '\n';
					for (uint64_t x{ 0 }; x < array.size(); ++x) {
						printIndent(os, depth + 1);
						os << "[" << x << "]: ";
						impl(array[x], os, depth + 1);
					}
					return;
				}
				case static_cast<uint64_t>(json_types::string): {
					const auto& string{ value.getString() };
					os << "\"" << string << "\" (length: " << string.size() << ")" << '\n';
					return;
				}
				case static_cast<uint64_t>(json_types::number): {
					printNumber(value.getNumber(), os);
					os << '\n';
					return;
				}
				case static_cast<uint64_t>(json_types::boolean): {
					os << (value.getBool() ? string_view{ "true" } : string_view{ "false" }) << '\n';
					return;
				}
				case static_cast<uint64_t>(json_types::null): {
					os << "null" << '\n';
					return;
				}
				default: {
					os << "unset" << '\n';
					return;
				}
			}
		}

		template<basic_stream_types basic_stream_type> inline static void printNumber(const json_number& number, basic_stream_type& os) noexcept {
			switch (static_cast<uint64_t>(number.getType())) {
				case static_cast<uint64_t>(json_number::number_types::uint64): {
					os << number.getUint() << " (uint64)";
					return;
				}
				case static_cast<uint64_t>(json_number::number_types::int64): {
					os << number.getInt() << " (int64)";
					return;
				}
				case static_cast<uint64_t>(json_number::number_types::double64): {
					os << number.getDouble() << " (double64)";
					return;
				}
				default: {
					os << "<invalid number>";
					return;
				}
			}
		}

		template<basic_stream_types basic_stream_type> inline static void printIndent(basic_stream_type& os, uint64_t depth) noexcept {
			for (uint64_t x{ 0 }; x < depth; ++x) {
				os << "  ";
			}
		}
	};

	template<skip_types value_type> struct print_impl<value_type> {
		template<typename value_type_new, basic_stream_types basic_stream_type> inline static void impl(value_type_new&&, basic_stream_type& os, uint64_t) noexcept {
			os << "skipped" << '\n';
		}
	};

};
