/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/bounds_test.hpp
 */
#pragma once

#include "parsing_tests.hpp"
#include "conformance.hpp"
#include "common.hpp"
#include <chrono>

namespace bounds_tests {

	struct random_die {
		inline void seedState(uint64_t seedVal) noexcept {
			uint64_t z = seedVal;
			for (int32_t i = 0; i < 4; ++i) {
				z += 0x9e3779b97f4a7c15ULL;
				uint64_t x = z;
				x		   = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
				x		   = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
				x		   = x ^ (x >> 31);
				s[i]	   = x;
			}
		}

		inline uint64_t next() noexcept {
			uint64_t result = rotl(s[1] * 5, 7) * 9;
			uint64_t t		= s[1] << 17;
			s[2] ^= s[0];
			s[3] ^= s[1];
			s[1] ^= s[2];
			s[0] ^= s[3];
			s[2] ^= t;
			s[3] = rotl(s[3], 45);
			return result;
		}

		inline random_die() : seed{ static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()) } {
			seedState(seed);
			std::cout << "random_die seed: " << seed << std::endl;
		}

		inline explicit random_die(uint64_t seedNew) : seed{ seedNew } {
			seedState(seed);
			std::cout << "random_die seed: " << seed << std::endl;
		}

		inline static uint64_t rotl(uint64_t x, int32_t k) noexcept {
			return (x << k) | (x >> (64 - k));
		}

		inline uint64_t operator()() {
			return (next() % 8) + 1;
		}

		inline uint64_t getSeed() const noexcept {
			return seed;
		}

		uint64_t seed;
		uint64_t s[4];
	};

	inline void sliceStringBySize(std::string& input, random_die& randomDie) {
		if (input.empty()) {
			return;
		}

		const uint64_t size = input.size();
		if (size >= 2000) {
			int64_t newSize = static_cast<int64_t>((input.size() * 9 / 10) - randomDie());
			if (newSize > 0) {
				input.resize(static_cast<uint64_t>(newSize));
			} else {
				input.pop_back();
			}
		} else {
			input.pop_back();
		}
	}

	template<rt_ut::string_literal testNameNew, typename test_data_type, bool prettified, bool partial, bool knownOrder, bool nullTerminated> inline void boundsTestsImpl() {
		static constexpr rt_ut::string_literal testName{ testNameNew };
		static constexpr rt_ut::string_literal testNameRtUt{ testNameNew + ", " + testTypePartial<partial> + testTypeKnownOrder<knownOrder> +
			testTypeNullTerminated<nullTerminated> };
		auto dataToParse = file_handler::get(basePath.operator std::string() + "/json/" + testName.operator std::string() + ".json");
		jsonifier::jsonifier_core<> parser{};
		rt_ut::unit_test<testNameRtUt, true>::run(
			[&](std::string s) {
				test_data_type jsonifierValue;
				parser.parseJson<jsonifier::parse_options{ .nullTerminated = nullTerminated, .partialRead = partial, .knownOrder = knownOrder, .minified = !prettified }>(
					jsonifierValue, s);
				if (parser.hasError()) {
					std::cout << "FULL PARSE FAILURE: " << parser.getError().reportError() << std::endl;
					return false;
				}
				random_die randomDie{};
				s.pop_back();
				test_data_type jsonifierValueLocal;
				while (!s.empty()) {
					parser.parseJson<jsonifier::parse_options{ .nullTerminated = nullTerminated, .partialRead = partial, .knownOrder = knownOrder, .minified = !prettified }>(
						jsonifierValueLocal, s);
					if (!parser.hasError()) {
						std::cout << "BOUNDS TEST FAILURE, test: " << testNameRtUt.operator std::string() << ", repro seed: " << randomDie.getSeed() << std::endl;
						return false;
					} else {
						parser.getError().clear();
					}
					sliceStringBySize(s, randomDie);
				}
				return true;
			},
			dataToParse);
	}

	template<rt_ut::string_literal testNameNew, bool prettified, bool nullTerminated> inline void genericBoundsTestsImpl() {
		static constexpr rt_ut::string_literal testName{ testNameNew };
		static constexpr rt_ut::string_literal testNameRtUt{ testNameNew + ", Generic, " + testTypeNullTerminated<nullTerminated> };
		auto dataToParse = file_handler::get(basePath.operator std::string() + "/json/" + testName.operator std::string() + ".json");
		jsonifier::jsonifier_core<> parser{};
		rt_ut::unit_test<testNameRtUt, true>::run(
			[&](std::string s) {
				if (const auto status = conformance_tests::genericStatus<nullTerminated, !prettified>(s, parser); status != jsonifier::internal::parse_statuses::success) {
					std::cout << "FULL GENERIC PARSE FAILURE, status: " << static_cast<uint32_t>(status) << std::endl;
					return false;
				}
				random_die randomDie{};
				s.pop_back();
				while (!s.empty()) {
					if (conformance_tests::genericStatus<nullTerminated, !prettified>(s, parser) == jsonifier::internal::parse_statuses::success) {
						std::cout << "GENERIC BOUNDS TEST FAILURE, test: " << testNameRtUt.operator std::string() << ", repro seed: " << randomDie.getSeed() << std::endl;
						return false;
					}
					sliceStringBySize(s, randomDie);
				}
				return true;
			},
			dataToParse);
	}

	template<bool nullTerminated> inline void genericBoundsTestsImpl() {
		std::cout << "Starting Generic Bounds-Truncation Test, " << testTypeNullTerminated<nullTerminated> << ": " << std::endl;
		genericBoundsTestsImpl<"Apache Builds Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Apache Builds Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Canada Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Canada Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"CitmCatalog Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"CitmCatalog Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Discord Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Discord Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Github Events Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Github Events Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Google Maps Response Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Google Maps Response Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Instruments Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Instruments Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Marine IK Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Marine IK Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Mesh Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Mesh Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Semantic Scholar Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Semantic Scholar Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Twitter Partial Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Twitter Partial Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Twitter Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Twitter Test (Prettified)", true, nullTerminated>();
		genericBoundsTestsImpl<"Update Center Test (Minified)", false, nullTerminated>();
		genericBoundsTestsImpl<"Update Center Test (Prettified)", true, nullTerminated>();
	}

	template<bool partial, bool knownOrder, bool nullTerminated> inline void boundsTestsImpl() {
		std::cout << "Starting Bounds-Truncation Test, " << testTypePartial<partial> << testTypeKnownOrder<knownOrder> << testTypeNullTerminated<nullTerminated> << ": "
				  << std::endl;
		boundsTestsImpl<"Apache Builds Test (Minified)", apache_builds_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Apache Builds Test (Prettified)", apache_builds_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Canada Test (Minified)", canada_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Canada Test (Prettified)", canada_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"CitmCatalog Test (Minified)", citm_catalog_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"CitmCatalog Test (Prettified)", citm_catalog_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Discord Test (Minified)", discord_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Discord Test (Prettified)", discord_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Github Events Test (Minified)", github_events_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Github Events Test (Prettified)", github_events_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Google Maps Response Test (Minified)", google_maps_response_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Google Maps Response Test (Prettified)", google_maps_response_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Instruments Test (Minified)", instruments_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Instruments Test (Prettified)", instruments_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Marine IK Test (Minified)", marine_ik, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Marine IK Test (Prettified)", marine_ik, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Mesh Test (Minified)", mesh_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Mesh Test (Prettified)", mesh_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Semantic Scholar Test (Minified)", semantic_scholar_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Semantic Scholar Test (Prettified)", semantic_scholar_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Twitter Partial Test (Minified)", twitter_partial_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Twitter Partial Test (Prettified)", twitter_partial_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Twitter Test (Minified)", twitter_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Twitter Test (Prettified)", twitter_message, true, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Update Center Test (Minified)", update_center_message, false, partial, knownOrder, nullTerminated>();
		boundsTestsImpl<"Update Center Test (Prettified)", update_center_message, true, partial, knownOrder, nullTerminated>();
	}

	inline void runTests() {
		boundsTestsImpl<false, false, false>();
		boundsTestsImpl<false, true, false>();
		boundsTestsImpl<true, false, false>();
		boundsTestsImpl<true, true, false>();
		boundsTestsImpl<false, false, true>();
		boundsTestsImpl<false, true, true>();
		boundsTestsImpl<true, false, true>();
		boundsTestsImpl<true, true, true>();
		genericBoundsTestsImpl<false>();
		genericBoundsTestsImpl<true>();
		std::cout << "Bounds truncation validation tests complete." << std::endl;
	}

}
