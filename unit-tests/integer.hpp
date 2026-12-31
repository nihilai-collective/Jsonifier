/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/integer.hpp
 */
#pragma once

#include "common.hpp"

namespace int_validation_tests {

	inline constexpr jsonifier::internal::array<std::string_view, 28> inputValues{ { "0", "1", "-1", "42", "-42", "123456789", "-123456789", "2147483647", "-2147483648",
		"9223372036854775807", "-9223372036854775808", "0.0", "1.5", "-1.5", "3.14159", "-2.71828", "123.456", "-789.012", "1e5", "-2e3", "3.14e10", "-4.2e-1", "5E2",
		"10000000e-7", "1.00000000000000000000e1", "1.99999999999999999999", "1.5e-18", "9.223372036854775807e18" } };

	inline constexpr jsonifier::internal::array<int64_t, 28> outputValues{ { 0, 1, -1, 42, -42, 123456789, -123456789, 2147483647, -2147483648, 9223372036854775807LL,
		std::numeric_limits<int64_t>::min(), 0, 1, -1, 3, -2, 123, -789, 100000, -2000, 31400000000LL, 0, 500, 1, 10, 1, 0, 9223372036854775807LL } };

	inline constexpr jsonifier::internal::array<std::string_view, 14> failValues{ { "9223372036854775808", "-9223372036854775809", "-", "1.2.3", "1e", "1e+", "1e-", "\"abc\"",
		"true", "null", "{}", "1e9223372036854775809", "1.5e9223372036854775809", "9.223372036854775808e18" } };

	template<bool partial, bool knownOrder, bool nullTerminated> inline void intTestsImpl() {
		std::cout << "Int Pass Tests, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		pass_test_runner<int64_t, int64_t, inputValues, outputValues, partial, knownOrder, nullTerminated, pass_tests_runner,
			jsonifier::internal::make_integer_sequence<inputValues.size()>>::impl();
		std::cout << "Int Fail Tests, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		fail_test_runner<int64_t, failValues, partial, knownOrder, nullTerminated, fail_tests_runner, jsonifier::internal::make_integer_sequence<failValues.size()>>::impl();
		return;
	}

	template<bool nullTerminated> inline void genericIntTestsImpl() {
		std::cout << "Generic Int Pass Tests, " << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		pass_test_runner<int64_t, int64_t, inputValues, outputValues, false, false, nullTerminated, generic_number_pass_tests_runner,
			jsonifier::internal::make_integer_sequence<inputValues.size()>>::impl();
		std::cout << "Generic Int Fail Tests, " << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		fail_test_runner<int64_t, failValues, false, false, nullTerminated, generic_number_fail_tests_runner,
			jsonifier::internal::make_integer_sequence<failValues.size()>>::impl();
	}

	inline void runTests() {
		intTestsImpl<false, false, false>();
		intTestsImpl<false, true, false>();
		intTestsImpl<true, false, false>();
		intTestsImpl<true, true, false>();
		intTestsImpl<false, false, true>();
		intTestsImpl<false, true, true>();
		intTestsImpl<true, false, true>();
		intTestsImpl<true, true, true>();
		genericIntTestsImpl<false>();
		genericIntTestsImpl<true>();
		std::cout << "Int validation tests complete." << std::endl;
	}
}

namespace narrowing_tests {

	template<typename value_type> struct narrow_cases;

	template<> struct narrow_cases<uint8_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "254", "255" } };
		static constexpr jsonifier::internal::array<uint8_t, 3> passOutputs{ { 0, 254, 255 } };
		static constexpr jsonifier::internal::array<std::string_view, 4> failInputs{ { "256", "300", "1000", "2.56e2" } };
		static constexpr jsonifier::internal::array<std::string_view, 4> arrayFailInputs{ { "[256]", "[300]", "[1000]", "[2.56e2]" } };
	};

	template<> struct narrow_cases<int8_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "127", "-128" } };
		static constexpr jsonifier::internal::array<int8_t, 3> passOutputs{ { 0, 127, -128 } };
		static constexpr jsonifier::internal::array<std::string_view, 4> failInputs{ { "128", "-129", "200", "1.28e2" } };
		static constexpr jsonifier::internal::array<std::string_view, 4> arrayFailInputs{ { "[128]", "[-129]", "[200]", "[1.28e2]" } };
	};

	template<> struct narrow_cases<uint16_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "65534", "65535" } };
		static constexpr jsonifier::internal::array<uint16_t, 3> passOutputs{ { 0, 65534, 65535 } };
		static constexpr jsonifier::internal::array<std::string_view, 3> failInputs{ { "65536", "70000", "6.5536e4" } };
		static constexpr jsonifier::internal::array<std::string_view, 3> arrayFailInputs{ { "[65536]", "[70000]", "[6.5536e4]" } };
	};

	template<> struct narrow_cases<int16_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "32767", "-32768" } };
		static constexpr jsonifier::internal::array<int16_t, 3> passOutputs{ { 0, 32767, -32768 } };
		static constexpr jsonifier::internal::array<std::string_view, 3> failInputs{ { "32768", "-32769", "3.2768e4" } };
		static constexpr jsonifier::internal::array<std::string_view, 3> arrayFailInputs{ { "[32768]", "[-32769]", "[3.2768e4]" } };
	};

	template<> struct narrow_cases<uint32_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "4294967294", "4294967295" } };
		static constexpr jsonifier::internal::array<uint32_t, 3> passOutputs{ { 0u, 4294967294u, 4294967295u } };
		static constexpr jsonifier::internal::array<std::string_view, 3> failInputs{ { "4294967296", "10000000000", "4.294967296e9" } };
		static constexpr jsonifier::internal::array<std::string_view, 3> arrayFailInputs{ { "[4294967296]", "[10000000000]", "[4.294967296e9]" } };
	};

	template<> struct narrow_cases<int32_t> {
		static constexpr jsonifier::internal::array<std::string_view, 3> passInputs{ { "0", "2147483647", "-2147483648" } };
		static constexpr jsonifier::internal::array<int32_t, 3> passOutputs{ { 0, 2147483647, -2147483647 - 1 } };
		static constexpr jsonifier::internal::array<std::string_view, 3> failInputs{ { "2147483648", "-2147483649", "2.147483648e9" } };
		static constexpr jsonifier::internal::array<std::string_view, 3> arrayFailInputs{ { "[2147483648]", "[-2147483649]", "[2.147483648e9]" } };
	};

	template<typename value_type, bool partial, bool knownOrder, bool nullTerminated> inline void narrowTestsImpl() {
		using cases = narrow_cases<value_type>;
		pass_test_runner<value_type, value_type, cases::passInputs, cases::passOutputs, partial, knownOrder, nullTerminated, pass_tests_runner,
			jsonifier::internal::make_integer_sequence<cases::passInputs.size()>>::impl();
		fail_test_runner<value_type, cases::failInputs, partial, knownOrder, nullTerminated, fail_tests_runner,
			jsonifier::internal::make_integer_sequence<cases::failInputs.size()>>::impl();
		fail_test_runner<std::vector<value_type>, cases::arrayFailInputs, partial, knownOrder, nullTerminated, fail_tests_runner,
			jsonifier::internal::make_integer_sequence<cases::arrayFailInputs.size()>>::impl();
	}

	template<bool partial, bool knownOrder, bool nullTerminated> inline void narrowTypesImpl() {
		std::cout << "Integer Narrowing Tests, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		narrowTestsImpl<uint8_t, partial, knownOrder, nullTerminated>();
		narrowTestsImpl<int8_t, partial, knownOrder, nullTerminated>();
		narrowTestsImpl<uint16_t, partial, knownOrder, nullTerminated>();
		narrowTestsImpl<int16_t, partial, knownOrder, nullTerminated>();
		narrowTestsImpl<uint32_t, partial, knownOrder, nullTerminated>();
		narrowTestsImpl<int32_t, partial, knownOrder, nullTerminated>();
	}

	inline void runTests() {
		narrowTypesImpl<false, false, false>();
		narrowTypesImpl<false, true, false>();
		narrowTypesImpl<true, false, false>();
		narrowTypesImpl<true, true, false>();
		narrowTypesImpl<false, false, true>();
		narrowTypesImpl<false, true, true>();
		narrowTypesImpl<true, false, true>();
		narrowTypesImpl<true, true, true>();
		std::cout << "Integer narrowing tests complete." << std::endl;
	}
}

namespace uint_validation_tests {

	inline constexpr jsonifier::internal::array<std::string_view, 18> inputValues{ { "0", "1", "42", "123456789", "2147483647", "18446744073709551615", "0.0", "1.5", "3.14159",
		"123.456", "1e5", "2e3", "3.14e10", "4.2e-1", "5E2", "10000000e-7", "1.000000000000000000000e1", "1.8446744073709551615e19" } };

	inline constexpr jsonifier::internal::array<uint64_t, 18> outputValues{ { 0, 1, 42, 123456789, 2147483647, 18446744073709551615ULL, 0, 1, 3, 123, 100000, 2000, 31400000000ULL,
		0, 500, 1, 10, 18446744073709551615ULL } };

	inline constexpr jsonifier::internal::array<std::string_view, 13> failValues{ { "18446744073709551616", "-9223372036854775809", "-", "1.2.3", "1e", "1e+", "1e-", "\"abc\"",
		"true", "null", "{}", "3e18446744073709551617", "1.8446744073709551616e19" } };

	template<bool partial, bool knownOrder, bool nullTerminated> inline void uintTestsImpl() {
		std::cout << "Uint Pass Tests, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		pass_test_runner<uint64_t, uint64_t, inputValues, outputValues, partial, knownOrder, nullTerminated, pass_tests_runner,
			jsonifier::internal::make_integer_sequence<inputValues.size()>>::impl();
		std::cout << "Uint Fail Tests, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		fail_test_runner<uint64_t, failValues, partial, knownOrder, nullTerminated, fail_tests_runner, jsonifier::internal::make_integer_sequence<failValues.size()>>::impl();
		return;
	}

	template<bool nullTerminated> inline void genericUintTestsImpl() {
		std::cout << "Generic Uint Pass Tests, " << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		pass_test_runner<uint64_t, uint64_t, inputValues, outputValues, false, false, nullTerminated, generic_number_pass_tests_runner,
			jsonifier::internal::make_integer_sequence<inputValues.size()>>::impl();
		std::cout << "Generic Uint Fail Tests, " << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		fail_test_runner<uint64_t, failValues, false, false, nullTerminated, generic_number_fail_tests_runner,
			jsonifier::internal::make_integer_sequence<failValues.size()>>::impl();
	}

	inline void runTests() {
		uintTestsImpl<false, false, false>();
		uintTestsImpl<false, true, false>();
		uintTestsImpl<true, false, false>();
		uintTestsImpl<true, true, false>();
		uintTestsImpl<false, false, true>();
		uintTestsImpl<false, true, true>();
		uintTestsImpl<true, false, true>();
		uintTestsImpl<true, true, true>();
		genericUintTestsImpl<false>();
		genericUintTestsImpl<true>();
		std::cout << "Uint validation tests complete." << std::endl;
	}

}

namespace i_to_str_tests {

	inline constexpr jsonifier::internal::array<uint8_t, 8> uint8Boundaries{ { 0, 1, 9, 10, 99, 100, 254, 255 } };

	inline constexpr jsonifier::internal::array<uint16_t, 12> uint16Boundaries{ { 0, 1, 9, 10, 99, 100, 999, 1000, 9999, 10000, 65534, 65535 } };

	inline constexpr jsonifier::internal::array<uint32_t, 22> uint32Boundaries{ { 0u, 1u, 9u, 10u, 99u, 100u, 999u, 1000u, 9999u, 10000u, 99999u, 100000u, 999999u, 1000000u,
		9999999u, 10000000u, 99999999u, 100000000u, 999999999u, 1000000000u, 4294967294u, 4294967295u } };

	inline constexpr jsonifier::internal::array<uint64_t, 40> uint64Boundaries{ { 0ULL, 9ULL, 10ULL, 99ULL, 100ULL, 999ULL, 1000ULL, 9999ULL, 10000ULL, 99999ULL, 100000ULL,
		999999ULL, 1000000ULL, 9999999ULL, 10000000ULL, 99999999ULL, 100000000ULL, 999999999ULL, 1000000000ULL, 9999999999ULL, 10000000000ULL, 99999999999ULL, 100000000000ULL,
		999999999999ULL, 1000000000000ULL, 9999999999999ULL, 10000000000000ULL, 99999999999999ULL, 100000000000000ULL, 999999999999999ULL, 1000000000000000ULL, 9999999999999999ULL,
		10000000000000000ULL, 99999999999999999ULL, 100000000000000000ULL, 999999999999999999ULL, 1000000000000000000ULL, 9999999999999999999ULL, 10000000000000000000ULL,
		18446744073709551615ULL } };

	inline constexpr jsonifier::internal::array<int8_t, 13> int8Boundaries{ { 0, 1, -1, 9, -9, 10, -10, 99, -99, 100, -100, 127, -128 } };

	inline constexpr jsonifier::internal::array<int16_t, 21> int16Boundaries{ { 0, 1, -1, 9, -9, 10, -10, 99, -99, 100, -100, 999, -999, 1000, -1000, 9999, -9999, 10000, -10000,
		32767, -32768 } };

	inline constexpr jsonifier::internal::array<int32_t, 41> int32Boundaries{ { 0, 1, -1, 9, -9, 10, -10, 99, -99, 100, -100, 999, -999, 1000, -1000, 9999, -9999, 10000, -10000,
		99999, -99999, 100000, -100000, 999999, -999999, 1000000, -1000000, 9999999, -9999999, 10000000, -10000000, 99999999, -99999999, 100000000, -100000000, 999999999,
		-999999999, 1000000000, -1000000000, 2147483647, -2147483648 } };

	inline constexpr jsonifier::internal::array<int64_t, 27> int64Boundaries{ { 0LL, 1LL, -1LL, 9LL, -9LL, 10LL, -10LL, 99999LL, -99999LL, 100000LL, -100000LL, 9999999999LL,
		-9999999999LL, 10000000000LL, -10000000000LL, 999999999999999LL, -999999999999999LL, 1000000000000000LL, -1000000000000000LL, 999999999999999999LL, -999999999999999999LL,
		1000000000000000000LL, -1000000000000000000LL, 9223372036854775806LL, 9223372036854775807LL, -9223372036854775807LL, std::numeric_limits<int64_t>::min() } };

	template<typename value_type, const auto& values> inline void checkToCharsMatchesStdToString() {
		for (auto value: values) {
			char buffer[32]{};
			auto* bytes = std::bit_cast<jsonifier::internal::write_buffer_ptr>(+buffer);
			auto* end	= jsonifier::internal::to_chars<value_type>::impl(bytes, value);
			std::string result{ buffer, static_cast<uint64_t>(end - bytes) };
			rt_ut::unit_test<"i_to_str_digit_boundary_matches_std_to_string", true>::assert_eq(std::to_string(value), [&]() {
				return result;
			});
		}
	}

	template<typename value_type, const auto& values> inline void checkPodToCharsMatchesStdToString() {
		for (auto value: values) {
			char buffer[32]{};
			auto* bytes = std::bit_cast<jsonifier::internal::write_buffer_ptr>(+buffer);
			auto* end	= jsonifier::internal::pod_to_chars<value_type>::impl(bytes, value);
			std::string result{ buffer, static_cast<uint64_t>(end - bytes) };
			rt_ut::unit_test<"pod_i_to_str_digit_boundary_matches_std_to_string", true>::assert_eq(std::to_string(value), [&]() {
				return result;
			});
		}
	}

	template<typename value_type, const auto& values> inline void checkToStringMatchesStdToString() {
		for (auto value: values) {
			auto result = jsonifier::toString(value);
			std::string resultStr{ result.data(), result.size() };
			rt_ut::unit_test<"jsonifier_to_string_matches_std_to_string", true>::assert_eq(std::to_string(value), [&]() {
				return resultStr;
			});
		}
	}

	inline void runTests() {
		std::cout << "i_to_str Digit-Boundary Tests: " << std::endl;
		checkToCharsMatchesStdToString<uint8_t, uint8Boundaries>();
		checkToCharsMatchesStdToString<uint16_t, uint16Boundaries>();
		checkToCharsMatchesStdToString<uint32_t, uint32Boundaries>();
		checkToCharsMatchesStdToString<uint64_t, uint64Boundaries>();
		checkToCharsMatchesStdToString<int8_t, int8Boundaries>();
		checkToCharsMatchesStdToString<int16_t, int16Boundaries>();
		checkToCharsMatchesStdToString<int32_t, int32Boundaries>();
		checkToCharsMatchesStdToString<int64_t, int64Boundaries>();
		checkPodToCharsMatchesStdToString<uint64_t, uint64Boundaries>();
		checkPodToCharsMatchesStdToString<int64_t, int64Boundaries>();
		std::cout << "i_to_str Digit-Boundary tests complete." << std::endl;

		std::cout << "jsonifier::toString Narrow-Type Tests: " << std::endl;
		checkToStringMatchesStdToString<uint8_t, uint8Boundaries>();
		checkToStringMatchesStdToString<uint16_t, uint16Boundaries>();
		checkToStringMatchesStdToString<uint32_t, uint32Boundaries>();
		checkToStringMatchesStdToString<uint64_t, uint64Boundaries>();
		checkToStringMatchesStdToString<int8_t, int8Boundaries>();
		checkToStringMatchesStdToString<int16_t, int16Boundaries>();
		checkToStringMatchesStdToString<int32_t, int32Boundaries>();
		checkToStringMatchesStdToString<int64_t, int64Boundaries>();
		std::cout << "jsonifier::toString tests complete." << std::endl;
	}

}
