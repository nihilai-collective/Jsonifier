/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/printer.hpp
 */
#pragma once

#include "common.hpp"


namespace printer_tests {

	struct leaf_struct {
		std::string label{};
		int32_t id{};
	};

	struct nested_printer_struct {
		std::vector<int32_t> numbers{};
		leaf_struct inner{};
		bool flag{};
	};

	enum class printer_enums : uint8_t { first, second };

}

template<> struct jsonifier::core<printer_tests::leaf_struct> {
	using value_type				 = printer_tests::leaf_struct;
	static constexpr auto parseValue = createValue<&value_type::id, &value_type::label>();
};

template<> struct jsonifier::core<printer_tests::nested_printer_struct> {
	using value_type				 = printer_tests::nested_printer_struct;
	static constexpr auto parseValue = createValue<&value_type::inner, &value_type::numbers, &value_type::flag>();
};

namespace printer_tests {

	inline void runTests() {
		std::cout << "JSON Printer Tests" << std::endl;

		jsonifier::jsonifier_core<> parser{};

		rt_ut::unit_test<"printer_print_json_writes_header_line", true>::assert_eq(true, [&] {
			leaf_struct obj{ "hello", 7 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(obj, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("Printing Json") == 0;
			return printResult;
		});

		rt_ut::unit_test<"printer_print_json_impl_omits_header", true>::assert_eq(false, [&] {
			leaf_struct obj{ "hello", 7 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			jsonifier::internal::print::impl(obj, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("Printing Json") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_object_reports_member_count_and_field_names", true>::assert_eq(true, [&] {
			leaf_struct obj{ "hello", 7 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(obj, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("object (members: 2") != std::string::npos && text.find("id (size:") != std::string::npos && text.find("label (size:") != std::string::npos;
		});

		rt_ut::unit_test<"printer_int_field_prints_value", true>::assert_eq(true, [&] {
			leaf_struct obj{ "hi", 42 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(obj, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("42 (size:") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_string_field_is_quoted_with_length", true>::assert_eq(true, [&] {
			leaf_struct obj{ "hi", 1 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(obj, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("\"hi\" (length: 2") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_bool_prints_true", true>::assert_eq(true, [&] {
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(true, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("true") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_bool_prints_false", true>::assert_eq(true, [&] {
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(false, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("false") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_char_is_single_quoted", true>::assert_eq(true, [&] {
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson('Q', os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("'Q'") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_enum_prints_underlying_integer", true>::assert_eq(true, [&] {
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(printer_enums::second, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("1 (size:") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_vector_reports_element_count", true>::assert_eq(true, [&] {
			std::vector<int32_t> vec{ 1, 2, 3, 4 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(vec, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("vector (elements: 4") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_array_reports_element_count", true>::assert_eq(true, [&] {
			jsonifier::internal::array<int32_t, 3> arr{ { 5, 6, 7 } };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(arr, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("array (elements: 3") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_map_reports_entry_count_and_key", true>::assert_eq(true, [&] {
			std::map<std::string, int32_t> map{ { "a", 1 }, { "b", 2 } };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(map, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("map (entries: 2") != std::string::npos && text.find("\"a\"") != std::string::npos;
		});

		rt_ut::unit_test<"printer_tuple_reports_element_indices", true>::assert_eq(true, [&] {
			std::tuple<int32_t, std::string> tup{ 5, "five" };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(tup, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("tuple (elements: 2") != std::string::npos && text.find("[0]:") != std::string::npos && text.find("[1]:") != std::string::npos;
		});

		rt_ut::unit_test<"printer_optional_with_value_unwraps_contents", true>::assert_eq(true, [&] {
			std::optional<double> opt{ 3.5 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(opt, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("3.5") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_optional_without_value_prints_nullopt", true>::assert_eq(true, [&] {
			std::optional<double> opt{};
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(opt, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("nullopt") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_null_shared_ptr_prints_null", true>::assert_eq(true, [&] {
			std::shared_ptr<leaf_struct> ptr{};
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(ptr, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("null") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_populated_shared_ptr_unwraps_contents", true>::assert_eq(true, [&] {
			auto ptr = std::make_shared<leaf_struct>(leaf_struct{ "nine", 9 });
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(ptr, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("shared_ptr ->") != std::string::npos && text.find("nine") != std::string::npos;
		});

		rt_ut::unit_test<"printer_null_raw_pointer_prints_null", true>::assert_eq(true, [&] {
			int32_t* ptr{ nullptr };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(ptr, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("null") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_populated_raw_pointer_unwraps_contents", true>::assert_eq(true, [&] {
			int32_t value{ 17 };
			int32_t* ptr{ &value };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(ptr, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("* ->") != std::string::npos && text.find("17 (size:") != std::string::npos;
		});

		rt_ut::unit_test<"printer_nullptr_t_prints_null", true>::assert_eq(true, [&] {
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(nullptr, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("null") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_variant_reports_active_index_and_value", true>::assert_eq(true, [&] {
			std::variant<int32_t, std::string> var{ std::string{ "picked" } };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(var, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("variant (active index: 1") != std::string::npos && text.find("picked") != std::string::npos;
		});

		rt_ut::unit_test<"printer_skip_type_prints_skipped", true>::assert_eq(true, [&] {
			jsonifier::skip skipped{};
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(skipped, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("skipped") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_raw_json_data_reports_raw_length", true>::assert_eq(true, [&] {
			jsonifier::raw_json_data data{};
			parser.parseJson(data, std::string{ R"({"a":1})" });
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(data, os);
			const std::string captured{ capture.finish() };
			auto printResult = captured.find("object (size: 1)") != std::string::npos;
			return printResult;
		});

		rt_ut::unit_test<"printer_nested_object_recurses_into_inner_fields", true>::assert_eq(true, [&] {
			nested_printer_struct obj{};
			obj.inner	= { "nested", 3 };
			obj.numbers = { 1, 2 };
			jsonifier::internal::basic_stream<> os{};
			fastio_tests::stream_capture capture{};
			parser.printJson(obj, os);
			const std::string captured{ capture.finish() };
			auto text = captured;
			return text.find("inner (size:") != std::string::npos && text.find("\"nested\"") != std::string::npos && text.find("vector (elements: 2") != std::string::npos;
		});

		std::cout << "JSON Printer validation tests complete." << std::endl;
	}

}
