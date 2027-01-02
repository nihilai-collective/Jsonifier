/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/jsonifier_core.hpp
 */
#pragma once

#include "common.hpp"

namespace core_tests {

	struct validate_error_case {
		std::string_view json{};
		uint64_t position{};
		jsonifier::internal::parse_statuses status{};
	};

	inline constexpr validate_error_case validateErrorCases[]{
		{ "{\"a\" 1}", 5, jsonifier::internal::parse_statuses::missing_colon },
		{ "{\"a\":1 \"b\":2}", 7, jsonifier::internal::parse_statuses::missing_comma },
		{ "[1 2]", 3, jsonifier::internal::parse_statuses::missing_comma },
		{ "{\"a\":1,}", 7, jsonifier::internal::parse_statuses::missing_key_start },
		{ "{a:1}", 1, jsonifier::internal::parse_statuses::missing_key_start },
		{ "[1,]", 3, jsonifier::internal::parse_statuses::unexpected_token },
		{ "[1", 2, jsonifier::internal::parse_statuses::missing_array_end },
		{ "{\"a\":1", 6, jsonifier::internal::parse_statuses::missing_object_end },
		{ "{\"a\":", 5, jsonifier::internal::parse_statuses::unexpected_end_of_input },
		{ "[01]", 2, jsonifier::internal::parse_statuses::invalid_number_value },
		{ "[1.]", 3, jsonifier::internal::parse_statuses::invalid_number_value },
		{ "[tru]", 1, jsonifier::internal::parse_statuses::invalid_bool_value },
		{ "[nul]", 1, jsonifier::internal::parse_statuses::invalid_null_value },
		{ "[\"\x01\"]", 2, jsonifier::internal::parse_statuses::invalid_string_characters },
		{ "[\"\\q\"]", 2, jsonifier::internal::parse_statuses::invalid_string_characters },
		{ "[\"\x80\"]", 2, jsonifier::internal::parse_statuses::invalid_string_characters },
		{ "[\"\xC3\xA9\xC3\"]", 4, jsonifier::internal::parse_statuses::invalid_string_characters },
		{ "1 2", 2, jsonifier::internal::parse_statuses::unfinished_input },
	};

	inline bool validateRecordsError(const validate_error_case& testCase) {
		jsonifier::jsonifier_core<> parser{};
		const std::string json{ testCase.json };
		if (parser.validateJson(json) || !parser.hasError()) {
			std::cout << "validateJson recorded no error for: " << json << std::endl;
			return false;
		}
		const auto& error = parser.getError();
		const std::string expectedPosition{ "at global index: " + std::to_string(testCase.position) + "," };
		if (error.operator jsonifier::internal::parse_statuses() != testCase.status || error.reportError().find(expectedPosition) == std::string::npos) {
			std::cout << "validateJson recorded the wrong error for: " << json << "\n" << error << std::endl;
			return false;
		}
		return parser.validateJson(std::string{ "[1]" }) && !parser.hasError();
	}

	template<typename value_type> inline bool rootParseClearsError(const std::string& json) {
		jsonifier::jsonifier_core<> parser{};
		value_type value{};
		if (parser.validateJson(std::string{ "[1" }) || !parser.hasError()) {
			return false;
		}
		return parser.parseJson(value, json) && !parser.hasError();
	}

	inline void runTests() {
		{
			jsonifier::jsonifier_core<> parserA{};
			static constexpr std::string_view testInput{ R"({"test_string":"hello","test_int":42,"test_bool":true})" };
			abc_in_order_partial_test_struct data{};
			parserA.parseJson(data, testInput);

			jsonifier::jsonifier_core<> parserB{ jsonifier::internal::move(parserA) };
			abc_in_order_partial_test_struct dataB{};

			rt_ut::unit_test<"core, move-construct-remains-functional", true>::assert_eq(true, [&]() {
				return parserB.parseJson(dataB, testInput) && dataB.test_string == "hello" && dataB.test_int == 42 && dataB.test_bool == true;
			});
		}

		{
			jsonifier::jsonifier_core<> parserA{};
			static constexpr std::string_view testInput{ R"({"test_string":"world","test_int":7,"test_bool":false})" };
			abc_in_order_partial_test_struct data{};
			parserA.parseJson(data, testInput);

			jsonifier::jsonifier_core<> parserB{};
			parserB = jsonifier::internal::move(parserA);
			abc_in_order_partial_test_struct dataB{};

			rt_ut::unit_test<"core, move-assign-remains-functional", true>::assert_eq(true, [&]() {
				return parserB.parseJson(dataB, testInput) && dataB.test_string == "world" && dataB.test_int == 7 && dataB.test_bool == false;
			});
		}

		{
			jsonifier::jsonifier_core<> parserA{};
			static constexpr std::string_view goodInput{ R"({"test_string":"orig","test_int":5,"test_bool":false})" };
			abc_in_order_partial_test_struct dataA{};
			parserA.parseJson(dataA, goodInput);

			jsonifier::jsonifier_core<> parserB{};
			static constexpr std::string_view badInput{ R"({"test_string":)" };
			abc_in_order_partial_test_struct dataB{};
			parserB.parseJson(dataB, badInput);

			parserB = jsonifier::internal::move(parserA);

			rt_ut::unit_test<"core, move-assign-overwrites-errors", true>::assert_eq(false, [&]() {
				return parserB.hasError();
			});
		}

		{
			jsonifier::jsonifier_core<> parserA{};
			static constexpr std::string_view testInput{ R"({"test_string":"selfmove","test_int":8,"test_bool":false})" };
			abc_in_order_partial_test_struct data{};
			parserA.parseJson(data, testInput);

			jsonifier::jsonifier_core<>* selfPtr = &parserA;
			parserA								 = jsonifier::internal::move(*selfPtr);

			abc_in_order_partial_test_struct dataOut{};
			rt_ut::unit_test<"core, self-move-assign-remains-functional", true>::assert_eq(true, [&]() {
				return parserA.parseJson(dataOut, testInput) && dataOut.test_string == "selfmove" && dataOut.test_int == 8 && dataOut.test_bool == false;
			});
		}

		{
			jsonifier::jsonifier_core<> parser{};
			static constexpr std::string_view badInput{ R"({"test_string":)" };
			abc_in_order_partial_test_struct data{};
			parser.parseJson(data, badInput);

			rt_ut::unit_test<"core, records-parse-errors", true>::assert_eq(true, [&]() {
				return parser.hasError();
			});
		}

		{
			jsonifier::jsonifier_core<> parserA{};
			static constexpr std::string_view badInput{ R"({"test_string":)" };
			abc_in_order_partial_test_struct data{};
			parserA.parseJson(data, badInput);

			jsonifier::jsonifier_core<> parserB{ jsonifier::internal::move(parserA) };
			static constexpr std::string_view testInput{ R"({"test_string":"rebound","test_int":3,"test_bool":true})" };
			abc_in_order_partial_test_struct dataB{};

			rt_ut::unit_test<"core, move-construct-keeps-errors", true>::assert_eq(true, [&]() {
				return parserB.hasError() && parserB.parseJson(dataB, testInput) && dataB.test_string == "rebound" && dataB.test_int == 3;
			});
		}

		rt_ut::unit_test<"core, validate-records-errors", true>::assert_eq(true, [&]() {
			bool passed{ true };
			for (const auto& testCase: validateErrorCases) {
				passed = validateRecordsError(testCase) && passed;
			}
			return passed;
		});

		rt_ut::unit_test<"core, root-parse-clears-errors", true>::assert_eq(true, [&]() {
			return rootParseClearsError<bool>("true") && rootParseClearsError<int64_t>("42") && rootParseClearsError<double>("1.5") && rootParseClearsError<std::string>("\"a\"");
		});

		std::cout << "Core copy/move validation tests complete." << std::endl;
	}

}
