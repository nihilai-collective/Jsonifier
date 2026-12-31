/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_common_pre.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/parser.hpp>
#include <jsonifier-incl/utilities/json_iterator.hpp>
#include <jsonifier-incl/utilities/string_utils.hpp>
#include <jsonifier-incl/utilities/simd.hpp>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::generic {

	using parse_statuses = internal::parse_statuses;

	template<bool minified> class generic_object;
	template<bool minified> class generic_array;
	template<bool minified> class generic_field;

}

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	template<typename value_type> class alloc_buffer : aligned_allocator<value_type> {
	  public:
		using allocator = aligned_allocator<value_type>;

		JSONIFIER_INLINE alloc_buffer() noexcept = default;

		JSONIFIER_INLINE explicit alloc_buffer(uint64_t capacityNew) noexcept {
			reserve(capacityNew);
		}

		JSONIFIER_INLINE alloc_buffer& operator=(alloc_buffer&& other) noexcept {
			if (this != &other) [[likely]] {
				release();
				ptr		 = std::exchange(other.ptr, nullptr);
				capacity = std::exchange(other.capacity, uint64_t{});
			}
			return *this;
		}

		JSONIFIER_INLINE alloc_buffer(alloc_buffer&& other) noexcept : capacity{ std::exchange(other.capacity, uint64_t{}) }, ptr{ std::exchange(other.ptr, nullptr) } {
		}

		alloc_buffer& operator=(const alloc_buffer&) = delete;
		alloc_buffer(const alloc_buffer&)			 = delete;

		JSONIFIER_INLINE value_type* data() const noexcept {
			return ptr;
		}

		inline void reserve(uint64_t capacityNew) noexcept {
			if (capacityNew > capacity) {
				release();
				ptr		 = allocator::allocate(capacityNew);
				capacity = capacityNew;
			}
		}

		JSONIFIER_INLINE uint64_t size() const noexcept {
			return capacity;
		}

		JSONIFIER_INLINE ~alloc_buffer() noexcept {
			release();
		}

	  protected:
		JSONIFIER_INLINE void release() noexcept {
			if (ptr) {
				allocator::deallocate(ptr, capacity);
				ptr		 = nullptr;
				capacity = 0;
			}
		}

		uint64_t capacity{};
		value_type* ptr{};
	};

	struct string_arena {
		inline string_arena() noexcept = default;

		JSONIFIER_INLINE string_arena& operator=(string_arena&& other) noexcept {
			if (this != &other) [[likely]] {
				buffer	   = internal::move(other.buffer);
				scratchPtr = std::exchange(other.scratchPtr, nullptr);
				slots	   = std::exchange(other.slots, nullptr);
				slotsEnd   = std::exchange(other.slotsEnd, uint64_t{});
			}
			return *this;
		}

		JSONIFIER_INLINE string_arena(string_arena&& other) noexcept
			: buffer{ internal::move(other.buffer) }, scratchPtr{ std::exchange(other.scratchPtr, nullptr) }, slots{ std::exchange(other.slots, nullptr) },
			  slotsEnd{ std::exchange(other.slotsEnd, uint64_t{}) } {
		}

		string_arena& operator=(const string_arena&) = delete;
		string_arena(const string_arena&)			 = delete;

		JSONIFIER_INLINE void reset(uint64_t documentLength) noexcept {
			buffer.reserve(documentLength * 2 + 128);
			slots	   = buffer.data();
			scratchPtr = buffer.data() + documentLength + 64;
			slotsEnd   = 0;
		}

		JSONIFIER_INLINE char* slot(uint64_t offset) const noexcept {
			return slots + offset;
		}

		JSONIFIER_INLINE bool canWriteSlot(uint64_t offset) const noexcept {
			return offset >= slotsEnd;
		}

		JSONIFIER_INLINE void noteSlot(uint64_t offset, uint64_t length) noexcept {
			slotsEnd = std::max(slotsEnd, offset + length);
		}

		JSONIFIER_INLINE char* scratch() const noexcept {
			return scratchPtr;
		}

	  protected:
		alloc_buffer<char> buffer{};
		char* scratchPtr{};
		char* slots{};
		uint64_t slotsEnd{};
	};

	struct utf8_span_step {
		template<uint64_t index>
		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(unrestrict_t<read_buffer_ptr>& current, read_buffer_ptr end, utf8_validation_state& state) noexcept {
			using simd_list_local = type_list_element_t<index, simd::avx_integer_list>;
			static constexpr auto avx_type{ simd_list_local::type::avx_type };
			using simd_type_local = typename simd_type_wrapper<avx_type>::type;
			static constexpr uint64_t bytesProcessed{ simd_list_local::bytesProcessed };
			utf8_register_validator<simd_type_wrapper<avx_type>> validator{ state };
			while (static_cast<uint64_t>(end - current) >= bytesProcessed) {
				validator.checkRegister(simd::gatherValuesU<simd_type_local>(current));
				current += bytesProcessed;
			}
			if constexpr (index == listSize - 1) {
				validator.checkPartial(current, static_cast<uint64_t>(end - current));
				current = end;
				return validator.errors() ? nullptr : current;
			} else {
				validator.flush();
				return current;
			}
		}
	};

	struct key_matcher {
		template<bool minified, typename state_type, typename key_type> JSONIFIER_INLINE static bool impl(state_type&& state, key_type&& key, uint32_t keyIndex) noexcept {
			return state->template keyMatches<minified>(state->tape + keyIndex, key);
		}
	};

	struct document_state;
	class field_index_map;

	struct plain_string_copy_context {
		plain_string_copy_context() = delete;

		JSONIFIER_INLINE plain_string_copy_context(read_buffer_ptr sourceNew) noexcept : source{ sourceNew } {
		}

		plain_string_copy_context& operator=(plain_string_copy_context&&)	   = delete;
		plain_string_copy_context(plain_string_copy_context&&)				   = delete;
		plain_string_copy_context& operator=(const plain_string_copy_context&) = delete;
		plain_string_copy_context(const plain_string_copy_context&)			   = delete;

		JSONIFIER_INLINE uint64_t operator()(char* __restrict ptrNew, uint64_t length) const noexcept {
			jsonifierMemcpy(ptrNew, source, length);
			return length;
		}

		read_buffer_ptr source{};
	};

	template<uint64_t width> struct register_string_copy_context {
		register_string_copy_context() = delete;

		JSONIFIER_INLINE register_string_copy_context(read_buffer_ptr sourceNew, uint64_t lengthNew) noexcept : source{ sourceNew }, length{ lengthNew } {
		}

		register_string_copy_context& operator=(register_string_copy_context&&)		 = delete;
		register_string_copy_context(register_string_copy_context&&)				 = delete;
		register_string_copy_context& operator=(const register_string_copy_context&) = delete;
		register_string_copy_context(const register_string_copy_context&)			 = delete;

		JSONIFIER_INLINE uint64_t operator()(char* __restrict ptrNew, uint64_t) const noexcept {
			pow2_memcpy::template impl<width>(ptrNew, source);
			return length;
		}

		read_buffer_ptr source{};
		uint64_t length{};
	};

	template<typename value_type>
	concept register_copyable_types = buffer_like_types<value_type> && requires(value_type& value) {
		{ value.capacity() } -> std::convertible_to<uint64_t>;
		{ value.data() } -> std::same_as<char*>;
	};

}
