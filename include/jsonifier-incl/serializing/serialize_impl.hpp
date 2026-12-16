/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/serializing/serialize_impl.hpp
 */
#pragma once

#include <jsonifier-incl/serializing/serializer.hpp>
#include <jsonifier-incl/parsing/parser.hpp>
#include <jsonifier-incl/utilities/utility.hpp>
#include <jsonifier-incl/utilities/json_entity.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<typename value_type> consteval uint64_t getValueSize(value_type value) noexcept {
		if constexpr (integral_types<value_type>) {
			return sizeof(value_type);
		} else {
			return value.size();
		}
	}

	template<string_literal string> struct char_blitter {
		static constexpr uint64_t lengthToAdvance{ string.size() };
		static constexpr uint64_t lengthToCopy{ getValueSize(pack_values<string>::value) };
		static constexpr auto value{ pack_values<string>::value };
	};

	template<serialize_options options, string_literal key> consteval uint64_t objectEntrySize() noexcept {
		if constexpr (options.prettify) {
			return key.size() + 4;
		} else {
			return key.size() + 3;
		}
	}

	template<serialize_options options, typename json_entity_type> struct json_entity_size : public json_entity_type {
		template<typename value_type> JSONIFIER_INLINE static void processIndex(value_type& __restrict value, uint64_t& requiredSize, uint64_t& __restrict indent) noexcept {
			if constexpr (excluded_keys_types<value_type>) {
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_reference_t<decltype(keys)>::key_type>(json_entity_type::name)) != keys.end()) [[unlikely]] {
					return;
				}
			}
			requiredSize += objectEntrySize<options, escapedKeyLiteral<json_entity_type::name>>();
			using v_type = remove_cv_t<decltype(getMember<json_entity_type::memberPtr>(value))>;
			if constexpr (static_sized_types<get_size_impl<v_type, options>>) {
				requiredSize += get_size_impl<v_type, options>::staticSize;
			} else {
				requiredSize += get_size<options>::impl(getMember<json_entity_type::memberPtr>(value), indent);
			}
			if constexpr (!json_entity_type::isItLast) {
				if constexpr (options.prettify) {
					requiredSize += 2 + indent;
				} else {
					++requiredSize;
				}
			}
		}
	};

	template<typename... bases> struct size_getter_map : public bases... {
#if JSONIFIER_PLATFORM_MAC && JSONIFIER_COMPILER_GCC
		template<typename... arg_types> JSONIFIER_INLINE static constexpr void iterateValues([[maybe_unused]] arg_types&&... args) noexcept {
#else
		template<typename... arg_types> JSONIFIER_INLINE_LINUX_GCC static constexpr void iterateValues([[maybe_unused]] arg_types&&... args) noexcept {
#endif
			((bases::processIndex(internal::forward<arg_types>(args)...)), ...);
		}
	};

	template<serialize_options options, typename value_type, typename integer_sequence> struct get_size_getter_base;

	template<serialize_options options, typename value_type, uint64_t... index> struct get_size_getter_base<options, value_type, integer_sequence<index...>> {
		using type = size_getter_map<json_entity_size<options, remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue))>>...>;
	};

	template<serialize_options options, typename value_type> using size_getter_base_t =
		typename get_size_getter_base<options, value_type, make_integer_sequence<coreTupleSize<value_type>>>::type;

	template<jsonifier_object_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			static constexpr auto memberCount{ coreTupleSize<value_type> };

			if constexpr (memberCount > 0) {
				if constexpr (options.prettify) {
					indent += options.indentSize;
					requiredSize += 2 + indent;
				} else {
					++requiredSize;
				}

				size_getter_base_t<options, value_type>::iterateValues(value, requiredSize, indent);

				if constexpr (options.prettify) {
					indent -= options.indentSize;
					requiredSize += 1 + indent;
				}
				++requiredSize;
			} else {
				requiredSize += 2;
			}
			return requiredSize;
		}
	};

	template<map_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			using key_type	  = remove_cvref_t<typename remove_cvref_t<value_type_new>::key_type>;
			using mapped_type = remove_cvref_t<typename remove_cvref_t<value_type_new>::mapped_type>;
			const auto newSize{ value.size() };
			if (newSize > 0) [[likely]] {
				if constexpr (options.prettify) {
					indent += options.indentSize;
					requiredSize += 2 + indent;
				} else {
					++requiredSize;
				}

				requiredSize += options.prettify ? (newSize - 1) * (2 + indent) : (newSize - 1);
				requiredSize += newSize * (options.prettify ? 2 : 1);

				if constexpr (static_sized_types<get_size_impl<key_type, options>> && static_sized_types<get_size_impl<mapped_type, options>>) {
					requiredSize += newSize * (get_size_impl<key_type, options>::staticSize + get_size_impl<mapped_type, options>::staticSize);
				} else if constexpr (static_sized_types<get_size_impl<key_type, options>>) {
					auto iter{ value.begin() };
					if constexpr (!string_types<key_type>) {
						requiredSize += newSize * (get_size_impl<key_type, options>::staticSize + 2);
					} else {
						requiredSize += newSize * get_size_impl<key_type, options>::staticSize;
					}
					const auto end{ value.end() };
					for (; iter != end; ++iter) {
						requiredSize += get_size<options>::impl(iter->second, indent);
					}
				} else if constexpr (static_sized_types<get_size_impl<mapped_type, options>>) {
					requiredSize += newSize * get_size_impl<mapped_type, options>::staticSize;
					auto iter{ value.begin() };
					if constexpr (!string_types<key_type>) {
						requiredSize += newSize * 2;
					}
					const auto end{ value.end() };
					for (; iter != end; ++iter) {
						requiredSize += get_size<options>::impl(iter->first, indent);
					}
				} else {
					auto iter{ value.begin() };
					if constexpr (!string_types<key_type>) {
						requiredSize += newSize * 2;
					}
					const auto end{ value.end() };
					for (; iter != end; ++iter) {
						requiredSize += get_size<options>::impl(iter->first, indent);
						requiredSize += get_size<options>::impl(iter->second, indent);
					}
				}

				if constexpr (options.prettify) {
					indent -= options.indentSize;
					requiredSize += 1 + indent;
				}
				++requiredSize;
			} else {
				requiredSize += 2;
			}
			return requiredSize;
		}
	};

	template<vector_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			using elem_type = remove_cvref_t<typename remove_cvref_t<value_type_new>::value_type>;
			const auto newSize{ value.size() };
			if constexpr (!options.prettify) {
				if constexpr (static_sized_types<get_size_impl<elem_type, options>>) {
					return 2 + newSize * (get_size_impl<elem_type, options>::staticSize + 1);
				} else if constexpr (options.deferVectorSizing) {
					return 2 + newSize;
				} else {
					requiredSize = 2 + newSize;
					auto iter{ getBeginIterVec(value) };
					for (uint64_t index{}; index != newSize; ++index) {
						requiredSize += get_size<options>::impl(iter[static_cast<uint64_t>(index)], indent);
					}
					return requiredSize;
				}
			} else {
				if (newSize > 0) [[likely]] {
					indent += options.indentSize;
					requiredSize += 2 + indent;
					requiredSize += (newSize - 1) * (2 + indent);

					if constexpr (static_sized_types<get_size_impl<elem_type, options>>) {
						requiredSize += newSize * get_size_impl<elem_type, options>::staticSize;
					} else {
						auto iter{ getBeginIterVec(value) };
						for (uint64_t index{}; index != newSize; ++index) {
							requiredSize += get_size<options>::impl(iter[static_cast<uint64_t>(index)], indent);
						}
					}

					indent -= options.indentSize;
					requiredSize += 1 + indent;
					++requiredSize;
				} else {
					requiredSize += 2;
				}
				return requiredSize;
			}
		}
	};

	template<raw_array_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<template<typename, auto> typename value_type_new, typename value_type_internal, auto size>
		JSONIFIER_INLINE static uint64_t impl(const value_type_new<value_type_internal, size>& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			using elem_type = remove_cvref_t<value_type_internal>;
			static constexpr auto newSize{ size };
			if constexpr (newSize > 0) {
				if constexpr (options.prettify) {
					indent += options.indentSize;
					requiredSize += 2 + indent;
					requiredSize += (newSize - 1) * (2 + indent);
				} else {
					requiredSize += newSize;
				}
				if constexpr (static_sized_types<get_size_impl<elem_type, options>>) {
					requiredSize += newSize * get_size_impl<elem_type, options>::staticSize;
				} else {
					auto iter{ getBeginIterVec(value) };
					for (uint64_t index{}; index != newSize; ++index) {
						requiredSize += get_size<options>::impl(iter[static_cast<uint64_t>(index)], indent);
					}
				}
				if constexpr (options.prettify) {
					indent -= options.indentSize;
					requiredSize += 1 + indent;
				}
				++requiredSize;
			} else {
				requiredSize += 2;
			}
			return requiredSize;
		}

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(const value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			using elem_type = remove_cvref_t<decltype(value[0])>;
			static constexpr auto newSize{ std::size(value) };
			if constexpr (newSize > 0) {
				if constexpr (options.prettify) {
					indent += options.indentSize;
					requiredSize += 2 + indent;
					requiredSize += (newSize - 1) * (2 + indent);
				} else {
					requiredSize += newSize;
				}
				if constexpr (static_sized_types<get_size_impl<elem_type, options>>) {
					requiredSize += newSize * get_size_impl<elem_type, options>::staticSize;
				} else {
					auto iter{ +value };
					for (uint64_t index{}; index != newSize; ++index) {
						requiredSize += get_size<options>::impl(iter[static_cast<uint64_t>(index)], indent);
					}
				}
				if constexpr (options.prettify) {
					indent -= options.indentSize;
					requiredSize += 1 + indent;
				}
				++requiredSize;
			} else {
				requiredSize += 2;
			}
			return requiredSize;
		}
	};

	template<tuple_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		static constexpr auto memberCount{ tupleSizeOf<value_type> };

		template<auto... values> struct tuple_member_sizer {
			template<uint64_t index, typename value_type_new>
			JSONIFIER_INLINE static void impl(value_type_new& __restrict value, uint64_t& requiredSize, uint64_t& __restrict indent) noexcept {
				if constexpr (options.prettify) {
					requiredSize += 2 + indent;
				} else {
					++requiredSize;
				}
				requiredSize += get_size<options>::impl(get<index>(value), indent);
			}
		};

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			if constexpr (memberCount > 0) {
				if constexpr (options.prettify) {
					indent += options.indentSize;
					requiredSize += 2 + indent;
				} else {
					++requiredSize;
				}
				requiredSize += get_size<options>::impl(get<0>(value), indent);
				if constexpr (memberCount > 1) {
					functor_runner<tuple_member_sizer, offset_sequence<make_integer_sequence<memberCount - 1>, 1>>::impl(value, requiredSize, indent);
				}
				if constexpr (options.prettify) {
					indent -= options.indentSize;
					requiredSize += 1 + indent;
				}
				++requiredSize;
			} else {
				requiredSize += 2;
			}
			return requiredSize;
		}
	};

	template<number_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		static constexpr uint64_t staticSize{ digit_size_v<value_type> };

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new&, uint64_t&) noexcept {
			return staticSize;
		}
	};

	template<any_enum_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		using underlying_type = std::underlying_type_t<remove_cvref_t<value_type>>;
		static constexpr uint64_t staticSize{ digit_size_v<underlying_type> };

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new&, uint64_t&) noexcept {
			return staticSize;
		}
	};

	template<string_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t&) noexcept {
			const auto newSize{ value.size() };
			if constexpr (options.prescanStrings) {
				return string_serializer<options>::escapedSize(value.data(), newSize) + 2;
			} else {
				return newSize * 6 + 2;
			}
		}
	};

	template<char_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		static constexpr uint64_t staticSize{ char_size_v<value_type> };

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new&, uint64_t&) noexcept {
			return staticSize;
		}
	};

	template<bool_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		static constexpr uint64_t staticSize{ 8 };

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new&, uint64_t&) noexcept {
			return staticSize;
		}
	};

	template<skip_or_always_null_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		static constexpr uint64_t staticSize{ 4 };

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new&, uint64_t&) noexcept {
			return staticSize;
		}
	};

	template<any_pointer_or_optional_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			if (value) {
				using v_type = remove_cv_t<decltype(*value)>;
				if constexpr (static_sized_types<get_size_impl<v_type, options>>) {
					requiredSize += get_size_impl<v_type, options>::staticSize;
				} else {
					requiredSize += get_size<options>::impl(*value, indent);
				}
			} else {
				static constexpr char_blitter<"null"> nullV{};
				requiredSize += nullV.lengthToAdvance;
			}
			return requiredSize;
		}
	};

	template<raw_json_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename container_type> JSONIFIER_NOINLINE static uint64_t containerSize(container_type& container, uint64_t& indent) noexcept {
			return get_size<options>::impl(container, indent);
		}

		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& indent) noexcept {
			switch (static_cast<uint64_t>(value.getType())) {
				case static_cast<uint64_t>(json_types::object): {
					return containerSize(value.getObject(), indent);
				}
				case static_cast<uint64_t>(json_types::array): {
					return containerSize(value.getArray(), indent);
				}
				case static_cast<uint64_t>(json_types::string): {
					return get_size<options>::impl(value.getString(), indent);
				}
				case static_cast<uint64_t>(json_types::number): {
					return get_size_impl<double, options>::staticSize;
				}
				case static_cast<uint64_t>(json_types::boolean): {
					return get_size_impl<bool, options>::staticSize;
				}
				default: {
					static constexpr char_blitter<"null"> nullV{};
					return nullV.lengthToAdvance;
				}
			}
		}
	};

	template<serialize_options options> struct get_size_visit_functor {
		template<typename value_type> JSONIFIER_INLINE static void impl(value_type&& valueNewer, uint64_t& requiredSize, uint64_t& __restrict indent) noexcept {
			requiredSize += get_size<options>::impl(valueNewer, indent);
		}
	};

	template<variant_types value_type, serialize_options options> struct get_size_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			uint64_t requiredSize{};
			internal::visit<get_size_visit_functor<options>>(value, requiredSize, indent);
			return requiredSize;
		}
	};

	template<auto data> struct indent_blitter {
		template<uint64_t index> JSONIFIER_INLINE static bool impl([[maybe_unused]] write_buffer_ptr& bufferPtr, uint64_t& remainingLength) noexcept {
			static constexpr const uint64_t* ptr{ data.data() + index };
			static constexpr uint64_t sizeToCopy{ sizeof(uint64_t) };
			static constexpr uint64_t offset{ index * sizeof(uint64_t) };
			if (static_cast<int64_t>(remainingLength) > 0) {
				pow2_memcpy::impl<sizeToCopy>(bufferPtr + offset, ptr);
				remainingLength -= sizeToCopy;
				return true;
			} else {
				return false;
			}
		}
	};

	template<string_literal prefix, char indentChar, uint64_t indentSize> struct indent_table {
		static constexpr uint64_t maxDepth{ 8 };
		static constexpr uint64_t maxIndentBytes{ maxDepth * indentSize };
		static constexpr uint64_t totalLen{ prefix.size() + maxIndentBytes };
		static constexpr uint64_t paddedLen{ (totalLen + 7) & ~uint64_t{ 7 } };

		static constexpr array<uint64_t, (paddedLen / sizeof(uint64_t))> data{ []() -> array<uint64_t, (paddedLen / sizeof(uint64_t))> {
			array<uint64_t, (paddedLen / sizeof(uint64_t))> arr{};
			for (uint64_t i{ 0 }; i < prefix.size(); ++i) {
				arr[i / sizeof(uint64_t)] |= static_cast<uint64_t>(static_cast<uint8_t>(prefix.values[i])) << ((i % sizeof(uint64_t)) * 8);
			}
			for (uint64_t i{ 0 }; i < maxIndentBytes; ++i) {
				const uint64_t idx{ prefix.size() + i };
				arr[idx / sizeof(uint64_t)] |= static_cast<uint64_t>(static_cast<uint8_t>(indentChar)) << ((idx % sizeof(uint64_t)) * 8);
			}
			return arr;
		}() };

		JSONIFIER_INLINE static void blitWithOverflow(write_buffer_ptr& bufferPtr, uint64_t totalIndent) noexcept {
			const uint64_t capped{ totalIndent < maxIndentBytes ? totalIndent : maxIndentBytes };
			const uint64_t advance{ prefix.size() + capped };
			uint64_t copyLen{ (advance + 7) & ~uint64_t{ 7 } };
			functor_runner<indent_blitter, make_integer_sequence<paddedLen / sizeof(uint64_t)>, data>::implAnd(bufferPtr, copyLen);
			bufferPtr += advance;
			const uint64_t remaining{ totalIndent - capped };
			if (remaining) [[unlikely]] {
				jsonifierMemset<static_cast<std::byte>(indentChar)>(bufferPtr, remaining);
				bufferPtr += remaining;
			}
		}
	};

	template<uint64_t size> consteval uint64_t roundToChunk() noexcept {
		if constexpr (size <= 2) {
			return 2;
		} else if constexpr (size <= 4) {
			return 4;
		} else if constexpr (size <= 8) {
			return 8;
		} else if constexpr (size <= 16) {
			return 16;
		} else {
			return (size + 31) & ~uint64_t{ 31 };
		}
	}

	template<string_literal literal> struct packed_blitter {
		static constexpr uint64_t lengthToAdvance{ literal.size() };
		static constexpr uint64_t lengthToCopy{ roundToChunk<literal.size()>() };
		static constexpr bool isScalar{ lengthToCopy <= 8 };
		using int_type = conditional_t<isScalar, convert_length_to_int_t<lengthToCopy>, uint64_t>;
		static constexpr uint64_t wordCount{ isScalar ? 1 : lengthToCopy / 8 };
		using return_type = conditional_t<isScalar, int_type, array<uint64_t, wordCount>>;

		static constexpr return_type value{ []() -> return_type {
			if constexpr (isScalar) {
				int_type val{};
				for (uint64_t x{ 0 }; x < literal.size(); ++x) {
					if constexpr (std::endian::native == std::endian::little) {
						val |= static_cast<int_type>(static_cast<uint8_t>(literal.values[x])) << (x * 8);
					} else {
						val |= static_cast<int_type>(static_cast<uint8_t>(literal.values[x])) << ((sizeof(int_type) - 1 - x) * 8);
					}
				}
				return val;
			} else {
				array<uint64_t, wordCount> arr{};
				for (uint64_t x{ 0 }; x < literal.size(); ++x) {
					if constexpr (std::endian::native == std::endian::little) {
						arr[x / 8] |= static_cast<uint64_t>(static_cast<uint8_t>(literal.values[x])) << ((x % 8) * 8);
					} else {
						arr[x / 8] |= static_cast<uint64_t>(static_cast<uint8_t>(literal.values[x])) << ((7 - (x % 8)) * 8);
					}
				}
				return arr;
			}
		}() };

		JSONIFIER_INLINE static void blit(write_buffer_ptr& bufferPtr) noexcept {
			if constexpr (isScalar) {
				pow2_memcpy::impl<lengthToCopy>(bufferPtr, &value);
			} else {
				jsonifierMemcpy(bufferPtr, value.data(), lengthToCopy);
			}
			bufferPtr += lengthToAdvance;
		}
	};

	template<serialize_options options, string_literal key> JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> writeObjectEntry(write_buffer_ptr bufferPtr) noexcept {
		static constexpr auto unQuotedKey{ string_literal{ "\"" } + key };
		if constexpr (options.prettify) {
			packed_blitter<unQuotedKey + string_literal{ "\": " }>::blit(bufferPtr);
		} else {
			packed_blitter<unQuotedKey + string_literal{ "\":" }>::blit(bufferPtr);
		}
		return bufferPtr;
	}

	template<serialize_options options, bool isItLast>
	JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> writeObjectExit(write_buffer_ptr bufferPtr, [[maybe_unused]] uint64_t indent) noexcept {
		if constexpr (!isItLast) {
			if constexpr (options.prettify) {
				using comma_indent = indent_table<",\n", options.indentChar, options.indentSize>;
				comma_indent::blitWithOverflow(bufferPtr, indent);
			} else {
				*bufferPtr = ',';
				++bufferPtr;
			}
		}
		return bufferPtr;
	}

	template<serialize_options options, typename json_entity_type> struct json_entity_serialize : public json_entity_type {
		template<typename value_type>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> processIndex(value_type& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			if constexpr (excluded_keys_types<value_type>) {
				auto& keys{ value.jsonifierExcludedKeys };
				if (keys.find(static_cast<typename remove_reference_t<decltype(keys)>::key_type>(json_entity_type::name)) != keys.end()) [[unlikely]] {
					return bufferPtr;
				}
			}
			if constexpr (!options.prettify && !excluded_keys_types<value_type>) {
				if constexpr (json_entity_type::index == 0) {
					packed_blitter<string_literal{ "\"" } + escapedKeyLiteral<json_entity_type::name> + string_literal{ "\":" }>::blit(bufferPtr);
				} else {
					packed_blitter<string_literal{ ",\"" } + escapedKeyLiteral<json_entity_type::name> + string_literal{ "\":" }>::blit(bufferPtr);
				}
				return serialize<options>::impl(getMember<json_entity_type::memberPtr>(value), bufferPtr, indent);
			} else {
				bufferPtr = writeObjectEntry<options, escapedKeyLiteral<json_entity_type::name>>(bufferPtr);
				bufferPtr = serialize<options>::impl(getMember<json_entity_type::memberPtr>(value), bufferPtr, indent);
				return writeObjectExit<options, json_entity_type::isItLast>(bufferPtr, indent);
			}
		}
	};

	template<typename... bases> struct serialize_map : public bases... {
#if JSONIFIER_PLATFORM_MAC && JSONIFIER_COMPILER_GCC
		template<typename value_type> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> iterateValues([[maybe_unused]] value_type& __restrict value,
#else
		template<typename value_type> JSONIFIER_INLINE_LINUX_GCC static unrestrict_t<write_buffer_ptr> iterateValues([[maybe_unused]] value_type& __restrict value,
#endif
			write_buffer_ptr bufferPtr, [[maybe_unused]] uint64_t indent) noexcept {
			((bufferPtr = bases::processIndex(value, bufferPtr, indent)), ...);
			return bufferPtr;
		}
	};

	template<serialize_options options, typename value_type, typename integer_sequence> struct get_serialize_base;

	template<serialize_options options, typename value_type, uint64_t... index> struct get_serialize_base<options, value_type, integer_sequence<index...>> {
		using type = serialize_map<json_entity_serialize<options, remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<index>(core<value_type>::parseValue))>>...>;
	};

	template<serialize_options options, typename value_type> using serialize_base_t =
		typename get_serialize_base<options, value_type, make_integer_sequence<coreTupleSize<value_type>>>::type;

	template<jsonifier_object_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		using open_indent  = indent_table<"{\n", options.indentChar, options.indentSize>;
		using close_indent = indent_table<"\n", options.indentChar, options.indentSize>;

		static constexpr char_blitter<"{}"> emptyObject{};
		static constexpr auto memberCount{ coreTupleSize<value_type> };

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			if constexpr (memberCount > 0) {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '{';
					++bufferPtr;
				}

				bufferPtr = serialize_base_t<options, value_type>::iterateValues(value, bufferPtr, innerIndent);

				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = '}';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyObject.lengthToCopy>(bufferPtr, &emptyObject.value);
				bufferPtr += emptyObject.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<map_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		using open_indent  = indent_table<"{\n", options.indentChar, options.indentSize>;
		using comma_indent = indent_table<",\n", options.indentChar, options.indentSize>;
		using close_indent = indent_table<"\n", options.indentChar, options.indentSize>;

		static constexpr char_blitter<": "> colonSpace{};
		static constexpr char_blitter<"{}"> emptyObject{};

		template<typename key_type_new, typename mapped_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writePair(key_type_new& key, mapped_type_new& mapped, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			using key_type = base_t<key_type_new>;
			if constexpr (!string_types<key_type>) {
				*bufferPtr = '"';
				++bufferPtr;
			}
			bufferPtr = serialize<options>::impl(key, bufferPtr, indent);
			if constexpr (!string_types<key_type>) {
				*bufferPtr = '"';
				++bufferPtr;
			}
			if constexpr (options.prettify) {
				pow2_memcpy::impl<colonSpace.lengthToCopy>(bufferPtr, &colonSpace.value);
				bufferPtr += colonSpace.lengthToAdvance;
			} else {
				*bufferPtr = ':';
				++bufferPtr;
			}
			return serialize<options>::impl(mapped, bufferPtr, indent);
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			const auto newSize{ value.size() };

			if (newSize > 0) [[likely]] {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '{';
					++bufferPtr;
				}
				auto iter{ value.begin() };
				bufferPtr = writePair(iter->first, iter->second, bufferPtr, innerIndent);
				++iter;
				const auto end{ value.end() };
				for (; iter != end; ++iter) {
					if constexpr (options.prettify) {
						comma_indent::blitWithOverflow(bufferPtr, innerIndent);
					} else {
						*bufferPtr = ',';
						++bufferPtr;
					}
					bufferPtr = writePair(iter->first, iter->second, bufferPtr, innerIndent);
				}
				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = '}';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyObject.lengthToCopy>(bufferPtr, &emptyObject.value);
				bufferPtr += emptyObject.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<typename value_type, serialize_options options> struct array_value_writer {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr bufferPtr, value_type_new&& value, uint64_t indent) noexcept {
			return serialize<options>::impl(std::forward<value_type_new>(value), bufferPtr, indent);
		}
	};

#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic push
	#pragma clang diagnostic ignored "-Wfloat-equal"
#elif JSONIFIER_COMPILER_GCC
	#pragma GCC diagnostic push
	#pragma GCC diagnostic ignored "-Wfloat-equal"
#endif
	template<float_types value_type, serialize_options options> struct array_value_writer<value_type, options> {
		static constexpr uint64_t maxDecimals{ 9 };
		static constexpr double minFixedValue{ 1e-4 };
		static constexpr double maxWholeValue{ 1e15 };
		static constexpr double maxScaledValue{ 1125899906842624.0 };
		static constexpr double disabledLimit{ -1.0 };
		static constexpr double scales[maxDecimals + 1]{ 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9 };
		static constexpr uint64_t powers[maxDecimals + 1]{ 1ull, 10ull, 100ull, 1000ull, 10000ull, 100000ull, 1000000ull, 10000000ull, 100000000ull, 1000000000ull };

		double limit{ maxWholeValue };
		double scale{ 1.0 };
		uint64_t power{ 1 };
		bool profiled{};

		JSONIFIER_NOINLINE static unrestrict_t<write_buffer_ptr> writeGeneral(write_buffer_ptr bufferPtr, const value_type original) noexcept {
			return to_chars<value_type>::impl(bufferPtr, original);
		}

		JSONIFIER_INLINE static bool inFixedRange(const double magnitude, const double limitNew) noexcept {
			return magnitude < limitNew && (magnitude >= minFixedValue || magnitude == 0.0);
		}

		JSONIFIER_INLINE static bool exactWhole(const double magnitude, const double limitNew, uint64_t& scaled) noexcept {
			if (!inFixedRange(magnitude, limitNew)) {
				return false;
			}
			scaled = static_cast<uint64_t>(magnitude);
			return static_cast<double>(scaled) == magnitude;
		}

		JSONIFIER_INLINE static bool exactAt(const double magnitude, const double scaleNew, const double limitNew, uint64_t& scaled) noexcept {
			if (!inFixedRange(magnitude, limitNew)) {
				return false;
			}
			scaled = static_cast<uint64_t>(magnitude * scaleNew + 0.5);
			return static_cast<double>(scaled) / scaleNew == magnitude;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeExact(write_buffer_ptr bufferPtr, const double value, const double magnitude, const uint64_t scaled,
			const uint64_t powerNew) noexcept {
			const uint64_t whole{ static_cast<uint64_t>(magnitude) };
			const uint64_t fraction{ scaled - whole * powerNew };
			*bufferPtr = '-';
			bufferPtr += std::bit_cast<uint64_t>(value) >> 63;
			bufferPtr = to_chars<uint64_t>::impl(bufferPtr, whole);
			if (fraction == 0) {
				bufferPtr[0] = '.';
				bufferPtr[1] = '0';
				return bufferPtr + 2;
			}
			write_buffer_ptr point{ bufferPtr };
			bufferPtr = to_chars<uint64_t>::impl(bufferPtr, fraction + powerNew);
			*point	  = '.';
			return bufferPtr;
		}

		JSONIFIER_INLINE static bool writable(const double magnitude, const uint64_t scaled, const uint64_t powerNew) noexcept {
			const uint64_t fraction{ scaled - static_cast<uint64_t>(magnitude) * powerNew };
			return fraction == 0 || fraction % 10 != 0;
		}

		JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> profile(write_buffer_ptr bufferPtr, const value_type original, const double value, const double magnitude) noexcept {
			profiled = true;
			uint64_t scaled{};
			if (!exactAt(magnitude, scales[maxDecimals], maxScaledValue / scales[maxDecimals], scaled)) {
				limit = disabledLimit;
				return writeGeneral(bufferPtr, original);
			}
			uint64_t fraction{ scaled - static_cast<uint64_t>(magnitude) * powers[maxDecimals] };
			uint64_t decimals{ maxDecimals };
			while (fraction != 0 && fraction % 10 == 0) {
				fraction /= 10;
				scaled /= 10;
				--decimals;
			}
			scale = scales[decimals];
			limit = maxScaledValue / scale;
			power = powers[decimals];
			return writeExact(bufferPtr, value, magnitude, scaled, power);
		}

		JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr bufferPtr, const value_type original, uint64_t) noexcept {
			const double value{ static_cast<double>(original) };
			if constexpr (sizeof(value_type) > sizeof(double)) {
				if (static_cast<value_type>(value) != original) {
					return writeGeneral(bufferPtr, original);
				}
			}
			const double magnitude{ value < 0.0 ? -value : value };
			uint64_t scaled{};
			if (power == 1) {
				if (exactWhole(magnitude, limit, scaled)) [[likely]] {
					return writeExact(bufferPtr, value, magnitude, scaled, 1);
				}
			} else if (exactAt(magnitude, scale, limit, scaled) && writable(magnitude, scaled, power)) [[likely]] {
				return writeExact(bufferPtr, value, magnitude, scaled, power);
			}
			if (!profiled) {
				return profile(bufferPtr, original, value, magnitude);
			}
			return writeGeneral(bufferPtr, original);
		}
	};
#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic pop
#elif JSONIFIER_COMPILER_GCC
	#pragma GCC diagnostic pop
#endif

	template<integer_types value_type, serialize_options options> struct array_value_writer<value_type, options> {
		using unsigned_type = std::make_unsigned_t<value_type>;

		static constexpr uint64_t widthLimits[4]{ 100ull, 10000ull, 100000000ull, ~0ull };

		uint64_t limit{ widthLimits[0] };
		uint32_t widthClass{ 0 };
		bool profiled{ false };

		JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> writeClass(write_buffer_ptr bufferPtr, const bool negative, const uint64_t magnitude) const noexcept {
			*bufferPtr = '-';
			bufferPtr += static_cast<uint64_t>(negative);
			switch (widthClass) {
				case 0: {
					return digit_writer::writeOneOrTwo(bufferPtr, static_cast<uint32_t>(magnitude));
				}
				case 1: {
					return digit_writer::writeOneToFour(bufferPtr, static_cast<uint32_t>(magnitude));
				}
				case 2: {
					return digit_writer::writeBelow1e8(bufferPtr, static_cast<uint32_t>(magnitude));
				}
				default: {
					return to_chars<uint64_t>::impl(bufferPtr, magnitude);
				}
			}
		}

		JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> profile(write_buffer_ptr bufferPtr, const bool negative, const uint64_t magnitude) noexcept {
			profiled   = true;
			widthClass = magnitude < widthLimits[1] ? 1U : magnitude < widthLimits[2] ? 2U : 3U;
			limit	   = widthLimits[widthClass];
			return writeClass(bufferPtr, negative, magnitude);
		}

		JSONIFIER_INLINE unrestrict_t<write_buffer_ptr> impl(write_buffer_ptr bufferPtr, const value_type value, uint64_t) noexcept {
			bool negative{ false };
			uint64_t magnitude{ static_cast<unsigned_type>(value) };
			if constexpr (std::is_signed_v<value_type>) {
				negative  = value < 0;
				magnitude = negative ? static_cast<uint64_t>(unsigned_type{ 0 } - static_cast<unsigned_type>(value)) : magnitude;
			}
			if (magnitude < limit) [[likely]] {
				return writeClass(bufferPtr, negative, magnitude);
			}
			if (!profiled) {
				return profile(bufferPtr, negative, magnitude);
			}
			return serialize<options>::impl(value, bufferPtr, 0);
		}
	};

	template<vector_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		using open_indent  = indent_table<"[\n", options.indentChar, options.indentSize>;
		using comma_indent = indent_table<",\n", options.indentChar, options.indentSize>;
		using close_indent = indent_table<"\n", options.indentChar, options.indentSize>;

		static constexpr char_blitter<"[]"> emptyArray{};
		static constexpr uint64_t predictorMinSize{ 8 };

		template<typename writer_type, typename iterator_type> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeElements(writer_type& writer, iterator_type iter,
			write_buffer_ptr bufferPtr, const uint64_t newSize, const uint64_t innerIndent) noexcept {
			bufferPtr = writer.impl(bufferPtr, iter[0], innerIndent);
			for (uint64_t index{ 1 }; index != newSize; ++index) {
				if constexpr (options.prettify) {
					comma_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = ',';
					++bufferPtr;
				}
				bufferPtr = writer.impl(bufferPtr, iter[static_cast<int64_t>(index)], innerIndent);
			}
			return bufferPtr;
		}

		template<typename iterator_type> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeBoundedElement(iterator_type iter, write_buffer_ptr bufferPtr,
			const uint64_t index, const uint64_t innerIndent) noexcept {
			uint64_t sizeIndent{};
			const uint64_t required{ get_size<options>::impl(iter[static_cast<int64_t>(index)], sizeIndent) };
			if (serialize_bound::fits(bufferPtr, required, innerIndent)) [[likely]] {
				return serialize<options>::impl(iter[static_cast<int64_t>(index)], bufferPtr, innerIndent - required);
			}
			serialize_bound::overflowed = true;
			return bufferPtr;
		}

		template<typename iterator_type> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> writeBoundedElements(iterator_type iter, write_buffer_ptr bufferPtr,
			const uint64_t newSize, const uint64_t innerIndent) noexcept {
			bufferPtr = writeBoundedElement(iter, bufferPtr, 0, innerIndent);
			for (uint64_t index{ 1 }; index != newSize; ++index) {
				*bufferPtr = ',';
				++bufferPtr;
				bufferPtr = writeBoundedElement(iter, bufferPtr, index, innerIndent);
			}
			return bufferPtr;
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			const auto newSize{ value.size() };
			if (newSize > 0) {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '[';
					++bufferPtr;
				}

				auto iter{ getBeginIterVec(value) };
				using element_type = remove_cvref_t<decltype(iter[0])>;
				if constexpr (options.deferVectorSizing && !options.prettify && !static_sized_types<get_size_impl<element_type, options>>) {
					bufferPtr = writeBoundedElements(iter, bufferPtr, newSize, innerIndent);
				} else if constexpr (number_types<element_type>) {
					if (newSize >= predictorMinSize) {
						array_value_writer<element_type, options> writer{};
						bufferPtr = writeElements(writer, iter, bufferPtr, newSize, innerIndent);
					} else {
						array_value_writer<void, options> writer{};
						bufferPtr = writeElements(writer, iter, bufferPtr, newSize, innerIndent);
					}
				} else {
					array_value_writer<void, options> writer{};
					bufferPtr = writeElements(writer, iter, bufferPtr, newSize, innerIndent);
				}
				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = ']';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyArray.lengthToCopy>(bufferPtr, &emptyArray.value);
				bufferPtr += emptyArray.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<raw_array_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		using open_indent  = indent_table<"[\n", options.indentChar, options.indentSize>;
		using comma_indent = indent_table<",\n", options.indentChar, options.indentSize>;
		using close_indent = indent_table<"\n", options.indentChar, options.indentSize>;

		static constexpr char_blitter<"[]"> emptyArray{};

		template<template<typename, auto> typename value_type_new, typename value_type_internal, auto size> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(
			const value_type_new<value_type_internal, size>& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			static constexpr auto newSize{ size };
			if constexpr (newSize > 0) {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '[';
					++bufferPtr;
				}

				auto iter{ getBeginIterVec(value) };
				bufferPtr = serialize<options>::impl(iter[0], bufferPtr, innerIndent);
				if constexpr (newSize > 1) {
					for (uint64_t index{ 1 }; index != newSize; ++index) {
						if constexpr (options.prettify) {
							comma_indent::blitWithOverflow(bufferPtr, innerIndent);
						} else {
							*bufferPtr = ',';
							++bufferPtr;
						}
						bufferPtr = serialize<options>::impl(iter[index], bufferPtr, innerIndent);
					}
				}

				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = ']';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyArray.lengthToCopy>(bufferPtr, &emptyArray.value);
				bufferPtr += emptyArray.lengthToAdvance;
			}
			return bufferPtr;
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(const value_type_new& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			static constexpr auto newSize{ std::size(value) };
			if constexpr (newSize > 0) {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '[';
					++bufferPtr;
				}

				auto iter{ +value };
				bufferPtr = serialize<options>::impl(iter[0], bufferPtr, innerIndent);
				if constexpr (newSize > 1) {
					for (uint64_t index{ 1 }; index != newSize; ++index) {
						if constexpr (options.prettify) {
							comma_indent::blitWithOverflow(bufferPtr, innerIndent);
						} else {
							*bufferPtr = ',';
							++bufferPtr;
						}
						bufferPtr = serialize<options>::impl(iter[index], bufferPtr, innerIndent);
					}
				}

				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = ']';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyArray.lengthToCopy>(bufferPtr, &emptyArray.value);
				bufferPtr += emptyArray.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<tuple_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		using open_indent  = indent_table<"[\n", options.indentChar, options.indentSize>;
		using comma_indent = indent_table<",\n", options.indentChar, options.indentSize>;
		using close_indent = indent_table<"\n", options.indentChar, options.indentSize>;
		static constexpr char_blitter<"[]"> emptyArray{};
		static constexpr auto memberCount{ tupleSizeOf<value_type> };

		template<uint64_t index, typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> serializeMember(value_type_new& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			if constexpr (options.prettify) {
				comma_indent::blitWithOverflow(bufferPtr, indent);
			} else {
				*bufferPtr = ',';
				++bufferPtr;
			}
			return serialize<options>::impl(get<index>(value), bufferPtr, indent);
		}

		template<typename value_type_new, uint64_t... indices> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> serializeRest(value_type_new& __restrict value,
			write_buffer_ptr bufferPtr, uint64_t indent, integer_sequence<indices...>) noexcept {
			((bufferPtr = serializeMember<indices + 1>(value, bufferPtr, indent)), ...);
			return bufferPtr;
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			if constexpr (memberCount > 0) {
				const uint64_t innerIndent{ indent + options.indentSize };
				if constexpr (options.prettify) {
					open_indent::blitWithOverflow(bufferPtr, innerIndent);
				} else {
					*bufferPtr = '[';
					++bufferPtr;
				}
				bufferPtr = serialize<options>::impl(get<0>(value), bufferPtr, innerIndent);
				if constexpr (memberCount > 1) {
					bufferPtr = serializeRest(value, bufferPtr, innerIndent, make_integer_sequence<memberCount - 1>{});
				}
				if constexpr (options.prettify) {
					close_indent::blitWithOverflow(bufferPtr, indent);
				}
				*bufferPtr = ']';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyArray.lengthToCopy>(bufferPtr, &emptyArray.value);
				bufferPtr += emptyArray.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<string_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		static constexpr char_blitter<"\"\""> emptyString{};

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t) noexcept {
			const auto newSize{ value.size() };
			if (newSize > 0) {
				*bufferPtr = '"';
				++bufferPtr;
				bufferPtr  = string_serializer<options>::impl(value.data(), bufferPtr, newSize);
				*bufferPtr = '"';
				++bufferPtr;
			} else {
				pow2_memcpy::impl<emptyString.lengthToCopy>(bufferPtr, &emptyString.value);
				bufferPtr += emptyString.lengthToAdvance;
			}
			return bufferPtr;
		}
	};

	template<char_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t) noexcept {
			using char_type = base_t<value_type>;
			*bufferPtr		= '"';
			++bufferPtr;
			if constexpr (sizeof(char_type) == 1) {
				const char_escape_entry& entry{ charEscapeEntries[static_cast<uint8_t>(value)] };
				pow2_memcpy::impl<8>(bufferPtr, entry.values);
				bufferPtr += entry.size;
			} else {
				const uint32_t codePoint{ static_cast<uint32_t>(static_cast<std::make_unsigned_t<char_type>>(value)) };
				if (codePoint < 0x80) {
					const char_escape_entry& entry{ charEscapeEntries[codePoint] };
					pow2_memcpy::impl<8>(bufferPtr, entry.values);
					bufferPtr += entry.size;
				} else if (codePoint < 0x800) {
					bufferPtr[0] = static_cast<uint8_t>(0xC0 | (codePoint >> 6));
					bufferPtr[1] = static_cast<uint8_t>(0x80 | (codePoint & 0x3F));
					bufferPtr += 2;
				} else if ((codePoint >= 0xD800 && codePoint <= 0xDFFF) || codePoint > 0x10FFFF) {
					bufferPtr[0] = static_cast<uint8_t>(0xEF);
					bufferPtr[1] = static_cast<uint8_t>(0xBF);
					bufferPtr[2] = static_cast<uint8_t>(0xBD);
					bufferPtr += 3;
				} else if (codePoint < 0x10000) {
					bufferPtr[0] = static_cast<uint8_t>(0xE0 | (codePoint >> 12));
					bufferPtr[1] = static_cast<uint8_t>(0x80 | ((codePoint >> 6) & 0x3F));
					bufferPtr[2] = static_cast<uint8_t>(0x80 | (codePoint & 0x3F));
					bufferPtr += 3;
				} else {
					bufferPtr[0] = static_cast<uint8_t>(0xF0 | (codePoint >> 18));
					bufferPtr[1] = static_cast<uint8_t>(0x80 | ((codePoint >> 12) & 0x3F));
					bufferPtr[2] = static_cast<uint8_t>(0x80 | ((codePoint >> 6) & 0x3F));
					bufferPtr[3] = static_cast<uint8_t>(0x80 | (codePoint & 0x3F));
					bufferPtr += 4;
				}
			}
			*bufferPtr = '"';
			return bufferPtr + 1;
		}
	};

	template<any_enum_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			int64_t valueNew{ static_cast<int64_t>(value) };
			return serialize<options>::impl(valueNew, bufferPtr, indent);
		}
	};

	template<number_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t) noexcept {
			if constexpr (sizeof(value_type) == 8 || (sizeof(value_type) == 4 && ( int_types<value_type> || uint_types<value_type> ))) {
				return to_chars<remove_cvref_t<value_type_new>>::impl(bufferPtr, value);
			} else {
				if constexpr (uint_types<remove_cvref_t<value_type_new>>) {
					return to_chars<uint64_t>::impl(bufferPtr, static_cast<uint64_t>(value));
				} else if constexpr (int_types<value_type>) {
					return to_chars<int64_t>::impl(bufferPtr, static_cast<int64_t>(value));
				} else {
					return to_chars<remove_cvref_t<value_type_new>>::impl(bufferPtr, value);
				}
			}
		}
	};

	template<bool_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t) noexcept {
			static constexpr uint64_t falseVInt{ [] {
				if constexpr (std::endian::native == std::endian::little) {
					return 435728179558ULL;
				} else {
					return 7377296907481120768ULL;
				}
			}() };
			static constexpr uint64_t trueVInt{ [] {
				if constexpr (std::endian::native == std::endian::little) {
					return 434025983730ULL;
				} else {
					return 17433142848793870336ULL;
				}
			}() };
#if JSONIFIER_COMPILER_GCC
			static constexpr uint64_t trueState{ falseVInt - trueVInt };
			if (static_cast<bool>(value)) {
				pow2_memcpy::impl<8>(bufferPtr, &trueState);
				return bufferPtr + 4;
			}
			pow2_memcpy::impl<8>(bufferPtr, &falseVInt);
			return bufferPtr + 5;
#else
			const uint64_t state{ falseVInt - (value * trueVInt) };
			pow2_memcpy::impl<8>(bufferPtr, &state);
			return bufferPtr + (5 - value);
#endif
		}
	};

	template<any_pointer_or_optional_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			if (value) {
				return serialize<options>::impl(*value, bufferPtr, indent);
			} else {
				static constexpr char_blitter<"null"> nullV{};
				pow2_memcpy::impl<nullV.lengthToCopy>(bufferPtr, &nullV.value);
				return bufferPtr + nullV.lengthToAdvance;
			}
		}
	};

	template<raw_json_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename container_type>
		JSONIFIER_NOINLINE static unrestrict_t<write_buffer_ptr> serializeContainer(container_type& container, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			return serialize<options>::impl(container, bufferPtr, indent);
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			switch (static_cast<uint64_t>(value.getType())) {
				case static_cast<uint64_t>(json_types::object): {
					return serializeContainer(value.getObject(), bufferPtr, indent);
				}
				case static_cast<uint64_t>(json_types::array): {
					return serializeContainer(value.getArray(), bufferPtr, indent);
				}
				case static_cast<uint64_t>(json_types::string): {
					return serialize<options>::impl(value.getString(), bufferPtr, indent);
				}
				case static_cast<uint64_t>(json_types::number): {
					const auto& number{ value.getNumber() };
					switch (static_cast<uint64_t>(number.getType())) {
						case static_cast<uint64_t>(remove_cvref_t<decltype(number)>::number_types::int64): {
							return serialize<options>::impl(number.getInt(), bufferPtr, indent);
						}
						case static_cast<uint64_t>(remove_cvref_t<decltype(number)>::number_types::double64): {
							return serialize<options>::impl(number.getDouble(), bufferPtr, indent);
						}
						default: {
							return serialize<options>::impl(number.getUint(), bufferPtr, indent);
						}
					}
				}
				case static_cast<uint64_t>(json_types::boolean): {
					return serialize<options>::impl(value.getBool(), bufferPtr, indent);
				}
				default: {
					static constexpr char_blitter<"null"> nullV{};
					pow2_memcpy::impl<nullV.lengthToCopy>(bufferPtr, &nullV.value);
					return bufferPtr + nullV.lengthToAdvance;
				}
			}
		}
	};

	template<skip_or_always_null_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&&, write_buffer_ptr bufferPtr, uint64_t) noexcept {
			static constexpr char_blitter<"null"> nullV{};
			pow2_memcpy::impl<nullV.lengthToCopy>(bufferPtr, &nullV.value);
			return bufferPtr + nullV.lengthToAdvance;
		}
	};

	template<serialize_options options> struct serialize_visit_functor {
		template<typename value_type> JSONIFIER_INLINE static void impl(value_type&& valueNewer, write_buffer_ptr& bufferPtr, uint64_t indent) noexcept {
			bufferPtr = serialize<options>::impl(valueNewer, bufferPtr, indent);
		}
	};

	template<variant_types value_type, serialize_options options> struct serialize_impl<value_type, options> {
		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			internal::visit<serialize_visit_functor<options>>(value, bufferPtr, indent);
			return bufferPtr;
		}
	};
	template<typename value_type, serialize_options options, uint64_t depth, typename index_sequence> struct object_defers_vector_sizing;

	template<typename value_type, serialize_options options, uint64_t depth, uint64_t... indices>
	struct object_defers_vector_sizing<value_type, options, depth, integer_sequence<indices...>> {
		static constexpr bool value{ (false || ... ||
			defers_vector_sizing<base_t<typename remove_cvref_t<decltype(getBecauseOtherLibAuthorsResolve<indices>(core<value_type>::parseValue))>::member_type>, options,
				depth - 1>::value) };
	};

	template<typename value_type, serialize_options options, uint64_t depth, typename index_sequence> struct tuple_defers_vector_sizing;

	template<typename value_type, serialize_options options, uint64_t depth, uint64_t... indices>
	struct tuple_defers_vector_sizing<value_type, options, depth, integer_sequence<indices...>> {
		static constexpr bool value{ (false || ... || defers_vector_sizing<base_t<decltype(get<indices>(std::declval<value_type&>()))>, options, depth - 1>::value) };
	};

	template<typename value_type, serialize_options options, uint64_t depth, typename index_sequence> struct variant_defers_vector_sizing;

	template<typename value_type, serialize_options options, uint64_t depth, uint64_t... indices>
	struct variant_defers_vector_sizing<value_type, options, depth, integer_sequence<indices...>> {
		static constexpr bool value{ (false || ... || defers_vector_sizing<base_t<decltype(std::get<indices>(std::declval<value_type&>()))>, options, depth - 1>::value) };
	};

	template<typename value_type, serialize_options options, uint64_t depth> struct defers_vector_sizing {
		static consteval bool impl() noexcept {
			if constexpr (string_types<value_type> || string_view_types<value_type> || bool_types<value_type> || number_types<value_type> || any_enum_types<value_type> ||
				always_null_types<value_type>) {
				return false;
			} else if constexpr (depth == 0) {
				return true;
			} else if constexpr (jsonifier_object_types<value_type>) {
				return object_defers_vector_sizing<value_type, options, depth, make_integer_sequence<coreTupleSize<value_type>>>::value;
			} else if constexpr (map_types<value_type>) {
				return defers_vector_sizing<base_t<typename value_type::mapped_type>, options, depth - 1>::value;
			} else if constexpr (vector_types<value_type>) {
				using element_type = base_t<typename value_type::value_type>;
				return !static_sized_types<get_size_impl<element_type, options>> || defers_vector_sizing<element_type, options, depth - 1>::value;
			} else if constexpr (raw_array_types<value_type>) {
				return defers_vector_sizing<base_t<decltype(std::declval<value_type&>()[0])>, options, depth - 1>::value;
			} else if constexpr (tuple_types<value_type>) {
				return tuple_defers_vector_sizing<value_type, options, depth, make_integer_sequence<tupleSizeOf<value_type>>>::value;
			} else if constexpr (variant_types<value_type>) {
				return variant_defers_vector_sizing<value_type, options, depth, make_integer_sequence<std::variant_size_v<value_type>>>::value;
			} else if constexpr (optional_types<value_type> || unique_ptr_types<value_type> || shared_ptr_types<value_type> || pointer_types<value_type>) {
				return defers_vector_sizing<base_t<decltype(*std::declval<value_type&>())>, options, depth - 1>::value;
			} else {
				return true;
			}
		}

		static constexpr bool value{ impl() };
	};
}
