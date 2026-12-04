/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/parsing/generic_array.hpp
 */
#pragma once

#include <jsonifier-incl/parsing/generic_value.hpp>

namespace jsonifier::internal {

	template<internal::number_shapes shape, typename number_type> struct profiled_array_reader {
#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic push
	#pragma clang diagnostic ignored "-Wexit-time-destructors"
	#pragma clang diagnostic ignored "-Wglobal-constructors"
#endif
		static thread_local inline std::vector<number_type> numberScratch{};
#if JSONIFIER_COMPILER_CLANG
	#pragma clang diagnostic pop
#endif

		JSONIFIER_INLINE static unrestrict_t<internal::read_buffer_ptr> parseNumber(number_type& value, internal::read_buffer_ptr valueStart, internal::read_buffer_ptr valueEnd,
			internal::read_buffer_ptr docEnd) noexcept {
			if constexpr (internal::float_types<number_type>) {
				return internal::float_parser<number_type>::template parseFloat<shape>(value, valueStart, valueEnd);
			} else if constexpr (shape == internal::number_shapes::short_integer) {
				return internal::short_integer_parser<number_type>::parseInt(value, valueStart, docEnd);
			} else {
				return internal::integer_parser<number_type>::parseInt(value, valueStart, valueEnd);
			}
		}

		JSONIFIER_INLINE static generic::parse_statuses impl(internal::document_state* doc, internal::read_structural_index_ptr position, uint64_t depth,
			std::vector<number_type>& out) noexcept {
			internal::read_buffer_ptr root{ doc->root };
			internal::read_buffer_ptr docEnd{ doc->end };
			internal::read_structural_index_ptr tapeEnd{ doc->tapeEnd };
			std::vector<number_type>& scratch{ numberScratch };
			scratch.clear();
			while (position + 1 < tapeEnd) {
				internal::read_buffer_ptr valueStart{ root + *position };
				internal::read_buffer_ptr valueEnd{ root + *(position + 1) };
				if (internal::typeTable[*valueStart] != json_types::number) [[unlikely]] {
					doc->cursor = position;
					return generic::parse_statuses::incorrect_type;
				}
				internal::read_buffer_ptr parsedEnd{ parseNumber(scratch.emplace_back(), valueStart, valueEnd, docEnd) };
				if (!parsedEnd || (parsedEnd != valueEnd && !internal::validPostPrimitiveTable[static_cast<uint64_t>(*parsedEnd)])) [[unlikely]] {
					doc->cursor = position;
					return generic::parse_statuses::invalid_number_value;
				}
				const uint8_t separator{ *valueEnd };
				if (separator == internal::uint_c_v<','>) [[likely]] {
					position += 2;
					continue;
				}
				if (separator == internal::uint_c_v<']'>) [[likely]] {
					out.assign(scratch.begin(), scratch.end());
					doc->cursor = position + 2;
					doc->depth	= depth - 1;
					return generic::parse_statuses::success;
				}
				doc->cursor = position + 1;
				return generic::parse_statuses::missing_comma;
			}
			doc->cursor = tapeEnd;
			return generic::parse_statuses::missing_array_end;
		}
	};

}

namespace jsonifier::generic {

	template<bool minified> class generic_array {
	  public:
		using document_state = internal::document_state;
		using value			 = generic_value<minified>;

		class iterator {
		  public:
			using iterator_category = std::forward_iterator_tag;
			using value_type		= value;
			using difference_type	= ptrdiff_t;

			JSONIFIER_INLINE iterator() noexcept = default;

			JSONIFIER_INLINE iterator(document_state* docNew, internal::read_structural_index_ptr iterNew, uint64_t depthNew) noexcept
				: iter{ iterNew }, doc{ docNew }, depth{ depthNew } {
				validateElementStart();
			}

			JSONIFIER_INLINE value operator*() const noexcept {
				return error_code == parse_statuses::success ? value{ doc, iter, depth } : value{ error_code };
			}

			JSONIFIER_INLINE bool operator==(const iterator& other) const noexcept {
				return iter == other.iter;
			}

			JSONIFIER_INLINE iterator& operator++() noexcept {
				if (error_code != parse_statuses::success) [[unlikely]] {
					iter = nullptr;
					return *this;
				}
				error_code = doc->advanceChild(iter, depth, internal::uint_c_v<']'>, iter);
				validateElementStart();
				return *this;
			}

		  protected:
			JSONIFIER_INLINE void validateElementStart() noexcept {
				if (error_code == parse_statuses::success && iter && document_state::isCloser(doc->charAt(iter))) [[unlikely]] {
					error_code = parse_statuses::unexpected_token;
				}
			}

			internal::read_structural_index_ptr iter{};
			document_state* doc{};
			uint64_t depth{};
			parse_statuses error_code{ parse_statuses::success };
		};

		JSONIFIER_INLINE generic_array() noexcept = default;

		JSONIFIER_INLINE generic_array(document_state* docNew, internal::read_structural_index_ptr openNew, uint64_t depthNew) noexcept
			: open{ openNew }, doc{ docNew }, depth{ depthNew } {
		}

		JSONIFIER_INLINE generic_array(parse_statuses errorCodeNew) noexcept : error_code{ errorCodeNew } {
		}

		JSONIFIER_INLINE generic_array& operator=(const generic_array& other) noexcept {
			open	   = other.open;
			doc		   = other.doc;
			depth	   = other.depth;
			error_code = other.error_code;
			return *this;
		}

		JSONIFIER_INLINE generic_array(const generic_array& other) noexcept : open{ other.open }, doc{ other.doc }, depth{ other.depth }, error_code{ other.error_code } {
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses countElements(uint64_t& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			out = 0;
			for (auto iter{ begin() }; iter != end(); ++iter) {
				if (const parse_statuses element_error_code = (*iter).error(); element_error_code != parse_statuses::success) [[unlikely]] {
					return element_error_code;
				}
				++out;
			}
			return parse_statuses::success;
		}

		JSONIFIER_INLINE iterator begin() const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return iterator{};
			}
			document_state* const state = doc;
			internal::read_structural_index_ptr position{ open + 1 };
			if (position < state->tapeEnd && state->template charAt<internal::uint_c_v<']'>>(position)) {
				state->cursor = position + 1;
				state->depth  = depth - 1;
				return iterator{};
			}
			state->cursor = position;
			state->depth  = depth;
			if (position >= state->tapeEnd) [[unlikely]] {
				return iterator{};
			}
			return iterator{ state, position, depth };
		}

		template<internal::float_types float_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses getFloats(std::vector<float_type>& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			out.clear();
			document_state* const state = doc;
			internal::read_structural_index_ptr position{ open + 1 };
			if (position >= state->tapeEnd) [[unlikely]] {
				state->cursor = state->tapeEnd;
				return parse_statuses::missing_array_end;
			}
			state->depth = depth;
			if (state->template charAt<internal::uint_c_v<']'>>(position)) {
				state->cursor = position + 1;
				state->depth  = depth - 1;
				return parse_statuses::success;
			}
			static constexpr uint64_t shortFractionSliceLimit{ 10 };
			const uint64_t firstSliceLength{ position + 1 < state->tapeEnd ? static_cast<uint64_t>(*(position + 1) - *position) : shortFractionSliceLimit + 1 };
			if (firstSliceLength <= shortFractionSliceLimit) {
				return internal::profiled_array_reader<internal::number_shapes::short_fraction, float_type>::impl(state, position, depth, out);
			}
			return internal::profiled_array_reader<internal::number_shapes::general, float_type>::impl(state, position, depth, out);
		}

		template<internal::integer_types integer_type> [[nodiscard]] JSONIFIER_INLINE parse_statuses getIntegers(std::vector<integer_type>& out) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return error_code;
			}
			out.clear();
			document_state* const state = doc;
			internal::read_structural_index_ptr position{ open + 1 };
			if (position >= state->tapeEnd) [[unlikely]] {
				state->cursor = state->tapeEnd;
				return parse_statuses::missing_array_end;
			}
			state->depth = depth;
			if (state->template charAt<internal::uint_c_v<']'>>(position)) {
				state->cursor = position + 1;
				state->depth  = depth - 1;
				return parse_statuses::success;
			}
			internal::read_buffer_ptr const firstValueEnd{ position + 1 < state->tapeEnd ? state->root + *(position + 1) : state->end };
			if (internal::integer_shape_profiler::impl(state->root + *position, firstValueEnd) == internal::number_shapes::short_integer) {
				return internal::profiled_array_reader<internal::number_shapes::short_integer, integer_type>::impl(state, position, depth, out);
			}
			return internal::profiled_array_reader<internal::number_shapes::general, integer_type>::impl(state, position, depth, out);
		}

		[[nodiscard]] JSONIFIER_INLINE parse_statuses rawJson(string_view& out) const noexcept {
			return value{ doc, open, depth - 1 }.rawJson(out);
		}

		JSONIFIER_INLINE value atPointer(string_view pointer) const noexcept {
			return value{ doc, open, depth - 1 }.atPointer(pointer);
		}

		JSONIFIER_INLINE value operator[](uint64_t index) const noexcept {
			return at(index);
		}

		JSONIFIER_INLINE value at(uint64_t index) const noexcept {
			if (error_code != parse_statuses::success) [[unlikely]] {
				return value{ error_code };
			}
			for (auto iter{ begin() }; iter != end(); ++iter) {
				if (index-- == 0) {
					return *iter;
				}
			}
			return value{ parse_statuses::index_out_of_bounds };
		}

		JSONIFIER_INLINE parse_statuses error() const noexcept {
			return error_code;
		}

		JSONIFIER_INLINE iterator end() const noexcept {
			return iterator{};
		}

	  protected:
		internal::read_structural_index_ptr open{};
		document_state* doc{};
		uint64_t depth{};
		parse_statuses error_code{ parse_statuses::success };
	};

}
