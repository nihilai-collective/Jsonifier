/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_tables.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/generic_common_pre.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	// Sampled from Dr. Lemire's library, simdjson: https://github.com/simdjson/simdjson
	consteval array<int8_t, 256> genDepthDeltaTable() noexcept {
		array<int8_t, 256> returnValues{};
		returnValues.fill(0);
		returnValues[uint_c_v<'{'>] = 1;
		returnValues[uint_c_v<'['>] = 1;
		returnValues[uint_c_v<'}'>] = -1;
		returnValues[uint_c_v<']'>] = -1;
		return returnValues;
	}

	alignas(64) inline constexpr auto depthDeltaTableRaw{ genDepthDeltaTable() };

	inline constexpr const int8_t* __restrict depthDeltaTable{ depthDeltaTableRaw.data() };

	using array_type_table = array<json_types, 256>;

	consteval array_type_table genTypeTable() noexcept {
		using enum json_types;
		array_type_table returnValues{};
		returnValues.fill(unset);
		returnValues[uint_c_v<'{'>] = object;
		returnValues[uint_c_v<'['>] = array;
		returnValues[uint_c_v<'"'>] = string;
		returnValues[uint_c_v<'t'>] = boolean;
		returnValues[uint_c_v<'f'>] = boolean;
		returnValues[uint_c_v<'n'>] = null;
		returnValues[uint_c_v<'-'>] = number;
		returnValues[uint_c_v<'0'>] = number;
		returnValues[uint_c_v<'1'>] = number;
		returnValues[uint_c_v<'2'>] = number;
		returnValues[uint_c_v<'3'>] = number;
		returnValues[uint_c_v<'4'>] = number;
		returnValues[uint_c_v<'5'>] = number;
		returnValues[uint_c_v<'6'>] = number;
		returnValues[uint_c_v<'7'>] = number;
		returnValues[uint_c_v<'8'>] = number;
		returnValues[uint_c_v<'9'>] = number;
		return returnValues;
	}

	alignas(64) inline constexpr auto typeTableRaw{ genTypeTable() };

	inline constexpr const json_types* __restrict typeTable{ typeTableRaw.data() };

	consteval array<bool, 256> genSeperatorByteTable() noexcept {
		array<bool, 256> returnValues{};
		for (auto& entry: returnValues) {
			entry = false;
		}
		returnValues[uint_c_v<' '>]	 = true;
		returnValues[uint_c_v<'\n'>] = true;
		returnValues[uint_c_v<'\r'>] = true;
		returnValues[uint_c_v<'\t'>] = true;
		returnValues[uint_c_v<','>]	 = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto seperatorByteTableRaw{ genSeperatorByteTable() };

	inline constexpr const bool* __restrict seperatorByteTable{ seperatorByteTableRaw.data() };

	consteval array<bool, 256ULL> genUtf8StringStopTable() noexcept {
		array<bool, 256ULL> returnValues{};
		for (uint64_t x{ 0 }; x < 0x20; ++x) {
			returnValues[x] = true;
		}
		returnValues[uint_c_v<'"'>]	 = true;
		returnValues[uint_c_v<'\\'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto utf8StringStopTableRaw{ genUtf8StringStopTable() };

	inline constexpr const bool* __restrict utf8StringStopTable{ utf8StringStopTableRaw.data() };

	consteval array<bool, 256ULL> genAsciiStringStopTable() noexcept {
		array<bool, 256ULL> returnValues{};
		for (uint64_t x{ 0 }; x < 0x20; ++x) {
			returnValues[x] = true;
		}
		for (uint64_t x{ 0x80 }; x < 0x100; ++x) {
			returnValues[x] = true;
		}
		returnValues[uint_c_v<'"'>]	 = true;
		returnValues[uint_c_v<'\\'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto asciiStringStopTableRaw{ genAsciiStringStopTable() };

	inline constexpr const bool* __restrict asciiStringStopTable{ asciiStringStopTableRaw.data() };

	consteval array<uint8_t, 128ULL> genStringStopSignTable() noexcept {
		array<uint8_t, 128ULL> returnValues{};
		for (uint64_t x{ 0 }; x < 0x20; ++x) {
			returnValues[x] = 0x80;
		}
		returnValues[uint_c_v<'"'>]	 = 0x80;
		returnValues[uint_c_v<'\\'>] = 0x80;
		return returnValues;
	}

	alignas(64) inline constexpr auto stringStopSignTableRaw{ genStringStopSignTable() };

	inline constexpr const uint8_t* __restrict stringStopSignTable{ stringStopSignTableRaw.data() };

}
