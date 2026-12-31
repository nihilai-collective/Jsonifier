/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/serializing/serializer.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/number_utils.hpp>
#include <jsonifier-incl/utilities/string_utils.hpp>
#include <jsonifier-incl/utilities/error.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<typename value_type, serialize_options optionsNew> struct serialize_impl;

	template<typename value_type, serialize_options optionsNew> struct get_size_impl;

	template<typename value_type, serialize_options options, uint64_t depth> struct defers_vector_sizing;

	inline constexpr uint64_t deferredSizingDepth{ 8 };

	template<serialize_options options> struct get_size {
		template<typename value_type_new> JSONIFIER_INLINE static uint64_t impl(value_type_new& __restrict value, uint64_t& __restrict indent) noexcept {
			using value_type = remove_cvref_t<value_type_new>;
			return get_size_impl<value_type, options>::impl(value, indent);
		}
	};

	struct serialize_bound {
		static inline thread_local constinit bool overflowed{};

		JSONIFIER_INLINE static bool fits(const uint8_t* bufferPtr, const uint64_t required, const uint64_t end) noexcept {
			return static_cast<int64_t>(end - std::bit_cast<uint64_t>(bufferPtr)) >= static_cast<int64_t>(required);
		}
	};

	template<typename value_type> struct serialize_hint {
		static inline thread_local constinit uint64_t length{};
	};

	template<typename value_type> struct serialize_size_memo {
		static inline thread_local constinit uint64_t length{};
	};

	inline constexpr uint64_t sizeOnceLimit{ 32768ull };

	template<serialize_options options> struct serialize {
		template<typename value_type_new>
		JSONIFIER_NOINLINE static unrestrict_t<write_buffer_ptr> implOutline(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			using value_type = remove_cvref_t<value_type_new>;
			return serialize_impl<value_type, options>::impl(internal::forward<value_type_new>(value), bufferPtr, indent);
		}

		template<typename value_type_new>
		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(value_type_new&& __restrict value, write_buffer_ptr bufferPtr, uint64_t indent) noexcept {
			using value_type = remove_cvref_t<value_type_new>;
			if constexpr (inlineCodegen<value_type, codegen_directions::serialize, maxSerializeInlineCost>) {
				return serialize_impl<value_type, options>::impl(internal::forward<value_type_new>(value), bufferPtr, indent);
			} else {
				return implOutline(internal::forward<value_type_new>(value), bufferPtr, indent);
			}
		}
	};

	template<serialize_options options, typename value_type> struct serialize_writer_ro {
		JSONIFIER_INLINE serialize_writer_ro(value_type& __restrict objectNew) noexcept : object{ objectNew } {
		}

		serialize_writer_ro& operator=(serialize_writer_ro&&)	   = delete;
		serialize_writer_ro(serialize_writer_ro&&)				   = delete;
		serialize_writer_ro& operator=(const serialize_writer_ro&) = delete;
		serialize_writer_ro(const serialize_writer_ro&)			   = delete;

#if JSONIFIER_PLATFORM_MAC && JSONIFIER_COMPILER_GCC
		inline uint64_t operator()(char* ptrNew, uint64_t) noexcept {
#else
		JSONIFIER_INLINE uint64_t operator()(char* ptrNew, uint64_t) noexcept {
#endif
			write_buffer_ptr start{ std::bit_cast<write_buffer_ptr>(ptrNew) };
			return static_cast<uint64_t>(serialize<options>::impl(object, start, 0) - start);
		}

		value_type& __restrict object;
	};

	template<serialize_options options, typename value_type> struct serialize_string_writer_ro {
		JSONIFIER_INLINE serialize_string_writer_ro(value_type& __restrict objectNew) noexcept : object{ objectNew } {
		}

		serialize_string_writer_ro& operator=(serialize_string_writer_ro&&)		 = delete;
		serialize_string_writer_ro(serialize_string_writer_ro&&)				 = delete;
		serialize_string_writer_ro& operator=(const serialize_string_writer_ro&) = delete;
		serialize_string_writer_ro(const serialize_string_writer_ro&)			 = delete;

		JSONIFIER_INLINE_EXCEPT_GCC uint64_t operator()(char* ptrNew, uint64_t) noexcept {
			write_buffer_ptr start{ std::bit_cast<write_buffer_ptr>(ptrNew) };
			return static_cast<uint64_t>(serialize<options>::impl(object, start, 0) - start);
		}

		value_type& __restrict object;
	};

	inline constexpr uint64_t inlineStringCapacity{ 15ull };

	struct serialize_inline_string_writer_ro {
		JSONIFIER_INLINE uint64_t operator()(char* ptrNew, uint64_t) const noexcept {
			pow2_memcpy::template impl<8>(ptrNew, &low);
			pow2_memcpy::template impl<8>(ptrNew + 8, &high);
			ptrNew[length + 1] = '"';
			return length + 2;
		}

		uint64_t length{};
		uint64_t high{};
		uint64_t low{};
	};

	inline constexpr uint64_t boundSlack{ 64ull };

	inline constexpr uint64_t hintDecayShift{ 5ull };

	inline constexpr uint64_t prescanLimit{ 1ull << 20 };

	template<serialize_options options, typename value_type> struct serialize_bounded_writer_ro {
		JSONIFIER_INLINE serialize_bounded_writer_ro(value_type& __restrict objectNew, const uint64_t reservedNew) noexcept : object{ objectNew }, reserved{ reservedNew } {
		}

		serialize_bounded_writer_ro& operator=(serialize_bounded_writer_ro&&)	   = delete;
		serialize_bounded_writer_ro(serialize_bounded_writer_ro&&)				   = delete;
		serialize_bounded_writer_ro& operator=(const serialize_bounded_writer_ro&) = delete;
		serialize_bounded_writer_ro(const serialize_bounded_writer_ro&)			   = delete;

		JSONIFIER_INLINE uint64_t operator()(char* ptrNew, uint64_t lengthNew) noexcept {
			write_buffer_ptr start{ std::bit_cast<write_buffer_ptr>(ptrNew) };
			serialize_bound::overflowed = false;
			const uint64_t end{ std::bit_cast<uint64_t>(start) + (lengthNew - reserved) };
			const uint64_t written{ static_cast<uint64_t>(serialize<options>::impl(object, start, end) - start) };
			fitted = !serialize_bound::overflowed;
			return fitted ? written : 0;
		}

		value_type& __restrict object;
		uint64_t reserved{};
		bool fitted{};
	};

	template<serialize_options options> consteval serialize_options withPrescannedStrings() noexcept {
		serialize_options returnValue{ options };
		returnValue.prescanStrings = true;
		return returnValue;
	}

	template<serialize_options options, bool deferred> consteval serialize_options withDeferredSizing() noexcept {
		serialize_options returnValue{ options };
		returnValue.deferVectorSizing = deferred;
		if constexpr (deferred) {
			returnValue.indentSize = 0;
		}
		return returnValue;
	}

	template<typename value_type> using scalar_value_t = std::conditional_t<bool_types<value_type>, bool, remove_cvref_t<value_type>>;

	template<serialize_options options> struct serialize_pod {
		template<typename value_type_new> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(const value_type_new& value, write_buffer_ptr bufferPtr) noexcept {
			if constexpr (integer_types<value_type_new> && sizeof(value_type_new) != 4) {
				using wide_type = std::conditional_t<std::is_signed_v<value_type_new>, int64_t, uint64_t>;
				return pod_to_chars<wide_type>::impl(bufferPtr, static_cast<wide_type>(value));
			} else {
				return serialize<options>::impl(value, bufferPtr, 0);
			}
		}
	};

	template<serialize_options options, typename value_type> struct serialize_value_writer_ro {
		JSONIFIER_INLINE serialize_value_writer_ro(const value_type valueNew) noexcept : value{ valueNew } {
		}

		serialize_value_writer_ro& operator=(serialize_value_writer_ro&&)	   = delete;
		serialize_value_writer_ro(serialize_value_writer_ro&&)				   = delete;
		serialize_value_writer_ro& operator=(const serialize_value_writer_ro&) = delete;
		serialize_value_writer_ro(const serialize_value_writer_ro&)			   = delete;

		JSONIFIER_INLINE_EXCEPT_GCC_LINUX uint64_t operator()(char* ptrNew, uint64_t) noexcept {
			write_buffer_ptr start{ std::bit_cast<write_buffer_ptr>(ptrNew) };
			if constexpr (int_types<value_type>) {
				return static_cast<uint64_t>(pod_to_chars<value_type>::impl(start, value) - start);
			} else {
				return static_cast<uint64_t>(serialize_pod<options>::impl(value, start) - start);
			}
		}

		const value_type value;
	};

	template<serialize_options options, typename value_type> struct serialize_float_writer_ro {
		JSONIFIER_INLINE serialize_float_writer_ro(const value_type valueNew) noexcept : value{ valueNew } {
		}

		serialize_float_writer_ro& operator=(serialize_float_writer_ro&&)	   = delete;
		serialize_float_writer_ro(serialize_float_writer_ro&&)				   = delete;
		serialize_float_writer_ro& operator=(const serialize_float_writer_ro&) = delete;
		serialize_float_writer_ro(const serialize_float_writer_ro&)			   = delete;

		JSONIFIER_INLINE_EXCEPT_GCC uint64_t operator()(char* ptrNew, uint64_t) noexcept {
			write_buffer_ptr start{ std::bit_cast<write_buffer_ptr>(ptrNew) };
			return static_cast<uint64_t>(serialize<options>::impl(value, start, 0) - start);
		}

		const value_type value;
	};

	template<uint64_t maxBytes> struct serialize_copier_ro {
		JSONIFIER_INLINE serialize_copier_ro(read_buffer_ptr sourceNew, uint64_t lengthNew) noexcept : source{ sourceNew }, length{ lengthNew } {
		}

		serialize_copier_ro& operator=(serialize_copier_ro&&)	   = delete;
		serialize_copier_ro(serialize_copier_ro&&)				   = delete;
		serialize_copier_ro& operator=(const serialize_copier_ro&) = delete;
		serialize_copier_ro(const serialize_copier_ro&)			   = delete;

		JSONIFIER_INLINE uint64_t operator()(char* ptrNew, uint64_t) noexcept {
			jsonifierMemcpyUpTo<maxBytes>(ptrNew, source, length);
			return length;
		}

		read_buffer_ptr source;
		uint64_t length;
	};

	inline constexpr uint64_t smallIntegerBytes{ 15ull };

	template<typename value_type> JSONIFIER_INLINE constexpr bool fitsSmallIntegerBytes(const value_type value) noexcept {
		if constexpr (std::is_signed_v<value_type>) {
			return static_cast<uint64_t>(static_cast<int64_t>(value)) + 99999999999999ull < 1099999999999999ull;
		} else {
			return static_cast<uint64_t>(value) < 1000000000000000ull;
		}
	}

	template<typename derived_type_new> struct serializer {
		using derived_type = derived_type_new;

		template<serialize_options optionsNew = serialize_options{}, number_types value_type, buffer_like_types buffer_type>
		JSONIFIER_INLINE bool serializeJson(value_type&& object, buffer_type&& buffer) {
			static constexpr serialize_options options{ optionsNew };
			static constexpr uint64_t newSize{ digit_size_v<value_type> };
#if JSONIFIER_COMPILER_MSVC
			if (buffer.capacity() < newSize) {
				JSONIFIER_INDETERMINATE alignas(64) uint8_t scratch[newSize];
				const uint64_t length{ static_cast<uint64_t>(serialize_pod<options>::impl(object, scratch) - scratch) };
				if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>>) {
					const uint64_t requestSize{ length > buffer.capacity() ? newSize : length };
					buffer.resize_and_overwrite(requestSize, serialize_copier_ro<newSize>{ scratch, length });
				} else {
					buffer.resize(length);
					jsonifierMemcpyUpTo<newSize>(buffer.data(), scratch, length);
				}
				return true;
			}
#endif
			if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>> && (uint_types<value_type> || int_types<value_type>) && newSize > smallIntegerBytes) {
				buffer.resize_and_overwrite(fitsSmallIntegerBytes(object) ? smallIntegerBytes : newSize, serialize_value_writer_ro<options, scalar_value_t<value_type>>{ object });
			} else if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>> && float_types<value_type> && JSONIFIER_COMPILER_GCC) {
				buffer.resize_and_overwrite(newSize, serialize_float_writer_ro<options, scalar_value_t<value_type>>{ object });
			} else if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>>) {
				buffer.resize_and_overwrite(newSize, serialize_value_writer_ro<options, scalar_value_t<value_type>>{ object });
			} else {
				if (buffer.size() < newSize) {
					buffer.resize(newSize);
				}
				const auto bufferPtr{ serialize_pod<options>::impl(object, buffer.data()) };
				buffer.resize(static_cast<uint64_t>(bufferPtr - buffer.data()));
			}
			return true;
		}

		template<serialize_options optionsNew = serialize_options{}, string_types value_type, buffer_like_types buffer_type>
		JSONIFIER_INLINE bool serializeJson(value_type&& object, buffer_type&& buffer) {
			static constexpr serialize_options options{ optionsNew };
			const auto newSize{ object.size() * 6ull + 2ull + simdBytesPerRegister };
			if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>>) {
				if constexpr (std::endian::native == std::endian::little) {
					const uint64_t length{ object.size() };
					uint64_t words[2];
					if (length - 1 < inlineStringCapacity - 2 && buffer.capacity() >= inlineStringCapacity &&
						string_serializer<options>::loadInlineWords(object.data(), length, words)) {
						buffer.resize_and_overwrite(inlineStringCapacity,
							serialize_inline_string_writer_ro{ .length = length, .high = (words[1] << 8) | (words[0] >> 56), .low = (words[0] << 8) | static_cast<uint8_t>('"') });
						return true;
					}
				}
				buffer.resize_and_overwrite(newSize, serialize_string_writer_ro<options, remove_reference_t<value_type>>{ object });
			} else {
				if (buffer.size() < newSize) {
					buffer.resize(newSize);
				}
				const auto bufferPtr{ serialize<options>::impl(object, buffer.data(), 0) };
				buffer.resize(static_cast<uint64_t>(bufferPtr - buffer.data()));
			}
			return true;
		}

		template<serialize_options optionsNew = serialize_options{}, bool_types value_type, buffer_like_types buffer_type>
		JSONIFIER_INLINE bool serializeJson(value_type&& object, buffer_type&& buffer) {
			static constexpr serialize_options options{ optionsNew };
			if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>>) {
				buffer.resize_and_overwrite(8ull, serialize_value_writer_ro<options, scalar_value_t<value_type>>{ object });
			} else {
				if (buffer.size() < 8ull) {
					buffer.resize(8ull);
				}
				const uint64_t targetSize{ object ? 4ull : 5ull };
				serialize<options>::impl(object, buffer.data(), 0);
				buffer.resize(targetSize);
			}
			return true;
		}

		template<serialize_options optionsNew = serialize_options{}, typename value_type, buffer_like_types buffer_type>
		inline bool serializeJson(value_type&& object, buffer_type&& buffer) {
			static constexpr serialize_options options{ optionsNew };
			using hint_type = serialize_hint<remove_cvref_t<value_type>>;
			static constexpr serialize_options deferredOptions{ withDeferredSizing<options, true>() };
			static constexpr bool bounded{ resize_and_overwriteable_types<remove_cvref_t<buffer_type>> && !options.prettify &&
				defers_vector_sizing<remove_cvref_t<value_type>, deferredOptions, deferredSizingDepth>::value };
			using size_memo_type = serialize_size_memo<remove_cvref_t<value_type>>;
			[[maybe_unused]] const bool attemptBounded{ !bounded || size_memo_type::length > sizeOnceLimit };
			if constexpr (bounded) {
				if (attemptBounded) {
					uint64_t shallowIndent{};
					const uint64_t reservedSize{ get_size<deferredOptions>::impl(object, shallowIndent) + boundSlack };
					serialize_bounded_writer_ro<deferredOptions, remove_reference_t<value_type>> boundedWriter{ object, reservedSize };
					buffer.resize_and_overwrite(hint_type::length + reservedSize, std::ref(boundedWriter));
					if (boundedWriter.fitted) [[likely]] {
						hint_type::length >>= static_cast<uint64_t>(hint_type::length > (buffer.size() << hintDecayShift) + boundSlack);
						size_memo_type::length = buffer.size();
						return true;
					}
				}
			}
			uint64_t sizeIndent{};
			uint64_t newSize{ get_size<options>::impl(object, sizeIndent) + 64ull };
			if constexpr (resize_and_overwriteable_types<remove_cvref_t<buffer_type>>) {
				if constexpr (!options.prescanStrings) {
					if (newSize > prescanLimit && buffer.capacity() < prescanLimit) [[unlikely]] {
						uint64_t prescanIndent{};
						newSize = get_size<withPrescannedStrings<options>()>::impl(object, prescanIndent) + 64ull;
					}
				}
				buffer.resize_and_overwrite(newSize, serialize_writer_ro<options, remove_reference_t<value_type>>{ object });
				if constexpr (bounded) {
					size_memo_type::length = buffer.size();
				}
				if constexpr (bounded) {
					if (attemptBounded) {
						const uint64_t grownHint{ hint_type::length ? hint_type::length << 1 : buffer.size() + (buffer.size() >> 2) + boundSlack };
						const uint64_t guaranteedHint{ newSize << 1 };
						hint_type::length = grownHint < guaranteedHint ? grownHint : guaranteedHint;
					}
				}
			} else {
				if (buffer.size() < newSize) {
					buffer.resize(newSize);
				}
				const auto bufferPtr{ serialize<options>::impl(object, buffer.data(), 0) };
				buffer.resize(static_cast<uint64_t>(bufferPtr - buffer.data()));
			}
			return true;
		}

	  protected:
		inline serializer() noexcept			 = default;
		serializer& operator=(serializer&&)		 = delete;
		serializer(serializer&&)				 = delete;
		serializer& operator=(const serializer&) = delete;
		serializer(const serializer&)			 = delete;
		inline ~serializer() noexcept			 = default;
	};

}
