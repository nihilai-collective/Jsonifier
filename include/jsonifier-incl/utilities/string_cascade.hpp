/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/string_cascade.hpp
 */
#pragma once

#include <jsonifier-incl/utilities/string_utils.hpp>

namespace jsonifier::internal {

	template<uint64_t index> inline constexpr uint64_t cascade_width_v{ type_list_element_t<index, simd::avx_integer_list>::bytesProcessed };

	using cascade_range = make_ascending_range<startIndex, listSize>;

	inline constexpr bool cascadeOpenDescending{ JSONIFIER_CASCADE_OPEN_DESCENDING };

	template<uint64_t width> struct cascade_register_type {
		using type = simd_register_t<width>;
	};

	template<uint64_t width> using cascade_validator = utf8_register_validator<cascade_register_type<width>>;

	inline constexpr uint64_t cascadeWidestBytes{ simdBytesPerRegister };
	inline constexpr uint64_t cascadeMidBytes{ simdBytesPerRegister < 32 ? simdBytesPerRegister : 32 };
	inline constexpr uint64_t cascadeSwarHighs{ 0x8080808080808080ull };
	inline constexpr uint64_t cascadeSwarLows{ 0x0101010101010101ull };
	inline constexpr uint64_t cascadeNoStop{ std::numeric_limits<uint64_t>::max() };
	inline constexpr uint64_t cascadeSwarBytes{ 8 };

	enum class cascade_status : uint8_t {
		proceed,
		done,
		failed,
	};

	struct cascade_scan_result {
		uint64_t outLength{ std::numeric_limits<uint64_t>::max() };
		uint64_t rawLength{};
	};

	template<uint64_t width> struct cascade_lanes {
		using simd_type = simd_register_t<width>;

		JSONIFIER_INLINE static simd_type load(read_buffer_ptr src) noexcept {
			return simd::gatherValuesU<simd_type>(src);
		}

		template<uint8_t value> JSONIFIER_INLINE static simd_type splat() noexcept {
			return simd::setValues<simd_type, value>();
		}

		JSONIFIER_INLINE static simd_type splat(const uint8_t value) noexcept {
			return simd::setValues<simd_type>(value);
		}

		JSONIFIER_INLINE static uint64_t bits(const simd_type values) noexcept {
			if constexpr (width == 64) {
				return static_cast<uint64_t>(simd::opBitMask(values));
			} else {
				return static_cast<uint64_t>(static_cast<uint32_t>(simd::opBitMask(values)));
			}
		}

		JSONIFIER_INLINE static simd_type indices() noexcept {
			return simd::gatherValues<simd_type>(std::bit_cast<const simd_type*>(+laneIndices));
		}

		JSONIFIER_INLINE static uint64_t escapes(const simd_type values, const simd_type slashes, const simd_type spaces) noexcept {
			return bits(simd::opOr(simd::opCmpEqRaw(values, slashes), simd::opCmpLtRaw(values, spaces)));
		}

		JSONIFIER_INLINE static uint64_t stops(const simd_type values, const simd_type quotes, const simd_type slashes, const simd_type spaces) noexcept {
			return escapes(values, slashes, spaces) | bits(simd::opCmpEqRaw(values, quotes));
		}

		JSONIFIER_INLINE static constexpr uint64_t below(const uint64_t limit) noexcept {
			return limit < width ? (uint64_t{ 1 } << limit) - 1 : std::numeric_limits<uint64_t>::max();
		}

		JSONIFIER_INLINE static simd_type keepThrough(const simd_type values, const uint64_t lastLane, const simd_type laneIndicesLocal, const simd_type spaces) noexcept {
			const simd_type keep{ simd::opCmpLtRaw(laneIndicesLocal, splat(static_cast<uint8_t>(lastLane + 1))) };
			return simd::opXor(spaces, simd::opAnd(simd::opXor(values, spaces), keep));
		}
	};

	template<uint64_t width> struct cascade_guarded_load {
		JSONIFIER_NOINLINE static simd_register_t<width> copyLoad(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			alignas(width) uint8_t buffer[width]{};
			const uint64_t available{ docEnd > src ? static_cast<uint64_t>(docEnd - src) : 0 };
			memcpy_wrapper::impl(buffer, available < width ? available : width, src);
			return simd::gatherValues<simd_register_t<width>>(std::bit_cast<const simd_register_t<width>*>(+buffer));
		}

		JSONIFIER_INLINE static simd_register_t<width> impl(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if (static_cast<uint64_t>(docEnd - src) >= width) [[likely]] {
				return cascade_lanes<width>::load(src);
			}
			return copyLoad(src, docEnd);
		}
	};

	struct cascade_swar {
		JSONIFIER_NOINLINE static uint64_t copyLoad(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			uint8_t buffer[sizeof(uint64_t)]{};
			const uint64_t available{ docEnd > src ? static_cast<uint64_t>(docEnd - src) : 0 };
			memcpy_wrapper::impl(buffer, available < sizeof(buffer) ? available : sizeof(buffer), src);
			return val_loader<uint64_t>::impl(+buffer);
		}

		JSONIFIER_INLINE static uint64_t load(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if (static_cast<uint64_t>(docEnd - src) >= sizeof(uint64_t)) [[likely]] {
				uint64_t value{ val_loader<uint64_t>::impl(src) };
				return value;
			}
			return copyLoad(src, docEnd);
		}

		JSONIFIER_INLINE static void store(uint64_t value, write_buffer_ptr dst) noexcept {
			if constexpr (std::endian::native == std::endian::big) {
				value = std::byteswap(value);
			}
			pow2_memcpy::template impl<sizeof(value)>(dst, &value);
		}

		template<uint8_t target> JSONIFIER_INLINE static constexpr uint64_t hasByte(const uint64_t value) noexcept {
			const uint64_t matched{ value ^ (cascadeSwarLows * target) };
			return (matched - cascadeSwarLows) & ~matched & cascadeSwarHighs;
		}

		template<uint8_t target> JSONIFIER_INLINE static constexpr uint64_t matchesExact(const uint64_t value) noexcept {
			constexpr uint64_t lowSevens{ cascadeSwarLows * 0x7F };
			const uint64_t matched{ value ^ (cascadeSwarLows * target) };
			return ~(((matched & lowSevens) + lowSevens) | matched | lowSevens);
		}

		template<uint8_t bound> JSONIFIER_INLINE static constexpr uint64_t hasLess(const uint64_t value) noexcept {
			return (value - cascadeSwarLows * bound) & ~value & cascadeSwarHighs;
		}

		JSONIFIER_INLINE static constexpr uint64_t escapes(const uint64_t value) noexcept {
			return hasByte<uint_c_v<'\\'>>(value) | hasLess<0x20>(value);
		}

		JSONIFIER_INLINE static constexpr uint64_t stops(const uint64_t value) noexcept {
			return escapes(value) | hasByte<uint_c_v<'"'>>(value);
		}

		JSONIFIER_INLINE static constexpr uint64_t below(const uint64_t limit) noexcept {
			return (uint64_t{ 1 } << (limit * 8)) - 1;
		}

		JSONIFIER_INLINE static constexpr uint64_t through(const uint64_t limit) noexcept {
			return (uint64_t{ 2 } << (limit * 8 + 7)) - 1;
		}

		JSONIFIER_INLINE static constexpr uint64_t first(const uint64_t mask) noexcept {
			return mask != 0 ? static_cast<uint64_t>(std::countr_zero(mask)) >> 3 : cascadeNoStop;
		}
	};

	struct cascade_unescaper {
		JSONIFIER_INLINE static bool impl(read_buffer_ptr& src, read_buffer_ptr srcEnd, write_buffer_ptr& dst) noexcept {
			if (*src != uint_c_v<'\\'> || srcEnd - src < 2) [[unlikely]] {
				return false;
			}
			do {
				if (src[1] == uint_c_v<'u'>) {
					if (!handleUnicodeCodePoint<read_buffer_ptr>(src, dst, srcEnd)) [[unlikely]] {
						return false;
					}
					continue;
				}
				const uint8_t decoded{ static_cast<uint8_t>(escapeMap[src[1]]) };
				if (decoded == 0) [[unlikely]] {
					return false;
				}
				*dst = decoded;
				++dst;
				src += 2;
			} while (srcEnd - src >= 2 && *src == uint_c_v<'\\'>);
			return true;
		}
	};

	struct cascade_tail_copy {
		template<uint64_t bytes> JSONIFIER_INLINE static void move(read_buffer_ptr src, write_buffer_ptr dst) noexcept {
			pow2_memcpy::template impl<bytes>(dst, src);
		}

		JSONIFIER_INLINE static void impl(read_buffer_ptr src, write_buffer_ptr dst, const uint64_t count) noexcept {
			switch (std::bit_width(count)) {
				case 4:
					move<8>(src, dst);
					move<8>(src + count - 8, dst + count - 8);
					return;
				case 3:
					move<4>(src, dst);
					move<4>(src + count - 4, dst + count - 4);
					return;
				case 2:
					move<2>(src, dst);
					move<2>(src + count - 2, dst + count - 2);
					return;
				case 1:
					*dst = *src;
					return;
				default:
					return;
			}
		}
	};

	struct cascade_bounded_loader {
		template<uint64_t width> JSONIFIER_INLINE static simd_register_t<width> vector(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			return cascade_guarded_load<width>::impl(src, docEnd);
		}

		JSONIFIER_INLINE static uint64_t swar(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			return cascade_swar::load(src, docEnd);
		}
	};

	struct cascade_page_safe_loader {
		template<uint64_t width> JSONIFIER_INLINE static bool direct(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			const uint64_t available{ static_cast<uint64_t>(docEnd - src) };
			return available >= width || tail_block_builder::readStaysInPage<width>(src, available);
		}

		template<uint64_t width> JSONIFIER_INLINE static simd_register_t<width> vector(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if (direct<width>(src, docEnd)) [[likely]] {
				return cascade_lanes<width>::load(src);
			}
			return cascade_guarded_load<width>::copyLoad(src, docEnd);
		}

		JSONIFIER_INLINE static uint64_t swar(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if (direct<cascadeSwarBytes>(src, docEnd)) [[likely]] {
				uint64_t value{ val_loader<uint64_t>::impl(src) };
				return value;
			}
			return cascade_swar::copyLoad(src, docEnd);
		}
	};

	template<bool repeat> struct cascade_repeat {
		JSONIFIER_INLINE static constexpr bool impl(read_buffer_ptr src, read_buffer_ptr srcEnd) noexcept {
			return src < srcEnd;
		}
	};

	template<> struct cascade_repeat<false> {
		JSONIFIER_INLINE static constexpr bool impl(read_buffer_ptr, read_buffer_ptr) noexcept {
			return false;
		}
	};

	struct cascade_swar_window {
		template<typename loader> JSONIFIER_INLINE static cascade_swar_window impl(read_buffer_ptr src, read_buffer_ptr docEnd, const uint64_t remaining) noexcept {
			if (remaining < cascadeSwarBytes) {
				const uint64_t word{ loader::swar(src, docEnd) };
				return { word & cascadeSwarHighs & cascade_swar::below(remaining), cascade_swar::first(cascade_swar::stops(word) & cascade_swar::below(remaining)) };
			}
			const uint64_t head{ val_loader<uint64_t>::impl(src) };
			const uint64_t tail{ val_loader<uint64_t>::impl(src + remaining - cascadeSwarBytes) };
			const uint64_t highs{ (head | tail) & cascadeSwarHighs };
			const uint64_t headStops{ cascade_swar::stops(head) };
			if (headStops != 0) {
				return { highs, cascade_swar::first(headStops) };
			}
			const uint64_t tailStops{ cascade_swar::stops(tail) };
			return { highs, tailStops != 0 ? remaining - cascadeSwarBytes + cascade_swar::first(tailStops) : cascadeNoStop };
		}

		uint64_t highs{};
		uint64_t stop{};
	};

	struct cascade_exact_step {
		template<uint64_t index>
		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr& src, read_buffer_ptr contentEnd, write_buffer_ptr& dst, utf8_validation_state& state) noexcept {
			static constexpr uint64_t width{ cascade_width_v<index> };
			using lane = cascade_lanes<width>;
			const simd_register_t<width> slashes{ lane::template splat<uint_c_v<'\\'>>() };
			const simd_register_t<width> quotes{ lane::template splat<uint_c_v<'"'>>() };
			const simd_register_t<width> spaces{ lane::template splat<0x20>() };
			cascade_validator<width> validator{ state };
			while (static_cast<uint64_t>(contentEnd - src) >= width) {
				const simd_register_t<width> values{ lane::load(src) };
				validator.checkRegister(values);
				simd::storeU(values, dst);
				const uint64_t stopMask{ lane::stops(values, quotes, slashes, spaces) };
				if (stopMask != 0) {
					const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
					src += offset;
					dst += offset;
					if (validator.hardErrors() || !cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
						return nullptr;
					}
					validator.reset();
					continue;
				}
				src += width;
				dst += width;
			}
			validator.flush();
			return state.error ? nullptr : src;
		}
	};

	struct cascade_exact_copy_step {
		template<uint64_t index> JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr& src, read_buffer_ptr contentEnd, write_buffer_ptr& dst) noexcept {
			static constexpr uint64_t width{ cascade_width_v<index> };
			using lane = cascade_lanes<width>;
			const simd_register_t<width> slashes{ lane::template splat<uint_c_v<'\\'>>() };
			const simd_register_t<width> spaces{ lane::template splat<0x20>() };
			while (static_cast<uint64_t>(contentEnd - src) >= width) {
				const simd_register_t<width> values{ lane::load(src) };
				simd::storeU(values, dst);
				const uint64_t stopMask{ lane::escapes(values, slashes, spaces) };
				if (stopMask != 0) {
					const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
					src += offset;
					dst += offset;
					if (!cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
						return nullptr;
					}
					continue;
				}
				src += width;
				dst += width;
			}
			return src;
		}
	};

	template<typename loader> struct cascade_exact_validation {
		JSONIFIER_INLINE static bool impl(read_buffer_ptr src, read_buffer_ptr contentEnd, read_buffer_ptr docEnd) noexcept {
			using lane = cascade_lanes<cascadeMidBytes>;
			utf8_validation_state state{};
			cascade_validator<cascadeMidBytes> validator{ state };
			while (static_cast<uint64_t>(contentEnd - src) >= cascadeMidBytes) {
				validator.checkRegister(lane::load(src));
				src += cascadeMidBytes;
			}
			const uint64_t remaining{ static_cast<uint64_t>(contentEnd - src) };
			if (remaining != 0) {
				validator.checkRegister(lane::keepThrough(loader::template vector<cascadeMidBytes>(src, docEnd), remaining - 1, lane::indices(), lane::template splat<0x20>()));
			}
			validator.flush();
			return !state.error && !state.prevIncomplete;
		}
	};

	template<typename loader> struct cascade_exact_copy_tail {
		JSONIFIER_INLINE static uint64_t offset(read_buffer_ptr src, read_buffer_ptr docEnd, const uint64_t remaining) noexcept {
			const cascade_swar_window window{ cascade_swar_window::template impl<loader>(src, docEnd, remaining) };
			if (window.highs == 0) {
				return window.stop;
			}
			using lane = cascade_lanes<16>;
			const uint64_t stopMask{ lane::escapes(loader::template vector<16>(src, docEnd), lane::template splat<uint_c_v<'\\'>>(), lane::template splat<0x20>()) &
				lane::below(remaining) };
			return stopMask != 0 ? static_cast<uint64_t>(std::countr_zero(stopMask)) : cascadeNoStop;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(read_buffer_ptr src, read_buffer_ptr contentEnd, read_buffer_ptr docEnd, write_buffer_ptr dst) noexcept {
			while (true) {
				const uint64_t remaining{ static_cast<uint64_t>(contentEnd - src) };
				const uint64_t stop{ offset(src, docEnd, remaining) };
				cascade_tail_copy::impl(src, dst, stop != cascadeNoStop ? stop : remaining);
				if (stop == cascadeNoStop) {
					return dst + remaining;
				}
				src += stop;
				dst += stop;
				if (!cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
					return nullptr;
				}
			}
		}
	};

	template<typename loader> struct cascade_exact_tail {
		JSONIFIER_INLINE static uint64_t vectorOffset(read_buffer_ptr src, read_buffer_ptr docEnd, utf8_validation_state& state, const uint64_t remaining, bool& valid) noexcept {
			using lane = cascade_lanes<16>;
			cascade_validator<16> validator{ state };
			const simd_register_t<16> values{ loader::template vector<16>(src, docEnd) };
			const simd_register_t<16> spaces{ lane::template splat<0x20>() };
			validator.checkRegister(lane::keepThrough(values, remaining, lane::indices(), spaces));
			valid = !validator.hardErrors();
			const uint64_t stopMask{ lane::stops(values, lane::template splat<uint_c_v<'"'>>(), lane::template splat<uint_c_v<'\\'>>(), spaces) & lane::below(remaining) };
			return stopMask != 0 ? static_cast<uint64_t>(std::countr_zero(stopMask)) : cascadeNoStop;
		}

		JSONIFIER_INLINE static uint64_t offset(read_buffer_ptr src, read_buffer_ptr docEnd, utf8_validation_state& state, const uint64_t remaining, bool& valid) noexcept {
			const cascade_swar_window window{ cascade_swar_window::template impl<loader>(src, docEnd, remaining) };
			if (window.highs == 0) {
				valid = !state.prevIncomplete && !state.error;
				return window.stop;
			}
			return vectorOffset(src, docEnd, state, remaining, valid);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> impl(read_buffer_ptr src, read_buffer_ptr contentEnd, read_buffer_ptr docEnd, write_buffer_ptr dst,
			utf8_validation_state& state) noexcept {
			while (true) {
				const uint64_t remaining{ static_cast<uint64_t>(contentEnd - src) };
				bool valid{};
				const uint64_t stop{ offset(src, docEnd, state, remaining, valid) };
				if (!valid) [[unlikely]] {
					return nullptr;
				}
				cascade_tail_copy::impl(src, dst, stop != cascadeNoStop ? stop : remaining);
				if (stop == cascadeNoStop) {
					return dst + remaining;
				}
				src += stop;
				dst += stop;
				if (!cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
					return nullptr;
				}
				state.reset();
			}
		}
	};

	template<uint64_t width> struct cascade_open_lanes {
		using lane		= cascade_lanes<width>;
		using simd_type = simd_register_t<width>;

		JSONIFIER_INLINE cascade_open_lanes() noexcept
			: laneIndicesLocal{ lane::indices() }, slashes{ lane::template splat<uint_c_v<'\\'>>() }, quotes{ lane::template splat<uint_c_v<'"'>>() },
			  spaces{ lane::template splat<0x20>() } {
		}

		JSONIFIER_INLINE cascade_status block(const simd_type values, read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr& dst,
			cascade_validator<width>& validator) const noexcept {
			simd::storeU(values, dst);
			const uint64_t stopMask{ lane::stops(values, quotes, slashes, spaces) };
			if (stopMask != 0) {
				const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
				validator.checkRegister(lane::keepThrough(values, offset, laneIndicesLocal, spaces));
				src += offset;
				dst += offset;
				if (validator.hardErrors() || src >= docEnd) [[unlikely]] {
					return cascade_status::failed;
				}
				if (*src == uint_c_v<'"'>) {
					return cascade_status::done;
				}
				if (!cascade_unescaper::impl(src, docEnd, dst)) [[unlikely]] {
					return cascade_status::failed;
				}
				validator.reset();
				return cascade_status::proceed;
			}
			validator.checkRegister(values);
			src += width;
			dst += width;
			return cascade_status::proceed;
		}

		simd_type laneIndicesLocal;
		simd_type slashes;
		simd_type quotes;
		simd_type spaces;
	};

	template<uint64_t width, bool repeat> struct cascade_open_scan {
		JSONIFIER_INLINE static cascade_status impl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr& dst, utf8_validation_state& state) noexcept {
			const cascade_open_lanes<width> lanes{};
			cascade_validator<width> validator{ state };
			do {
				const cascade_status status{ lanes.block(cascade_guarded_load<width>::impl(src, docEnd), src, docEnd, dst, validator) };
				if (status != cascade_status::proceed) {
					return status;
				}
			} while (cascade_repeat<repeat>::impl(src, docEnd));
			validator.flush();
			return state.error ? cascade_status::failed : cascade_status::proceed;
		}
	};

	struct cascade_open_step {
		template<uint64_t index> JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr& dst,
			utf8_validation_state& state, cascade_status& status) noexcept {
			static constexpr uint64_t width{ cascade_width_v<index> };
			const cascade_open_lanes<width> lanes{};
			cascade_validator<width> validator{ state };
			while (static_cast<uint64_t>(docEnd - src) >= width) {
				status = lanes.block(cascade_lanes<width>::load(src), src, docEnd, dst, validator);
				if (status != cascade_status::proceed) {
					return nullptr;
				}
			}
			validator.flush();
			status = state.error ? cascade_status::failed : cascade_status::proceed;
			return status == cascade_status::proceed ? src : nullptr;
		}
	};

	struct cascade_open_swar {
		JSONIFIER_INLINE static cascade_status impl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr& dst) noexcept {
			const uint64_t word{ cascade_swar::load(src, docEnd) };
			const uint64_t stopMask{ cascade_swar::stops(word) };
			const uint64_t lanesUsed{ stopMask != 0 ? cascade_swar::through(static_cast<uint64_t>(std::countr_zero(stopMask)) >> 3) : std::numeric_limits<uint64_t>::max() };
			if ((word & cascadeSwarHighs & lanesUsed) != 0) {
				return cascade_status::proceed;
			}
			cascade_swar::store(word, dst);
			if (stopMask == 0) {
				src += cascadeSwarBytes;
				dst += cascadeSwarBytes;
				return cascade_status::proceed;
			}
			const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) >> 3 };
			src += offset;
			dst += offset;
			if (src >= docEnd) [[unlikely]] {
				return cascade_status::failed;
			}
			if (*src == uint_c_v<'"'>) {
				return cascade_status::done;
			}
			return cascade_unescaper::impl(src, docEnd, dst) ? cascade_status::proceed : cascade_status::failed;
		}
	};

	struct cascade_closing_quote_step {
		template<uint64_t index> JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr openQuote, read_buffer_ptr& bound, read_buffer_ptr& close) noexcept {
			static constexpr uint64_t width{ cascade_width_v<index> };
			using lane = cascade_lanes<width>;
			const simd_register_t<width> quoteLanes{ lane::template splat<uint_c_v<'"'>>() };
			while (static_cast<uint64_t>(bound - openQuote) > width) {
				const uint64_t quotes{ lane::bits(simd::opCmpEqRaw(lane::load(bound - width), quoteLanes)) };
				if (quotes != 0) {
					close = bound - width + (std::bit_width(quotes) - 1);
					return nullptr;
				}
				bound -= width;
			}
			return bound;
		}
	};

	struct cascade_closing_quote_swar {
		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr openQuote, read_buffer_ptr bound) noexcept {
			while (static_cast<uint64_t>(bound - openQuote) > cascadeSwarBytes) {
				uint64_t word{ val_loader<uint64_t>::impl(bound - cascadeSwarBytes) };
				const uint64_t quotes{ cascade_swar::matchesExact<uint_c_v<'"'>>(word) };
				if (quotes != 0) {
					return bound - cascadeSwarBytes + ((std::bit_width(quotes) - 1) >> 3);
				}
				bound -= cascadeSwarBytes;
			}
			while (*--bound != uint_c_v<'"'>) {
			}
			return bound;
		}
	};

#if JSONIFIER_AVX512
	using cascade_widest_range = make_ascending_range<startIndex, startIndex + 1>;

	struct cascade_masked_tail {
		using lane = cascade_lanes<64>;

		JSONIFIER_INLINE static uint64_t keep(const uint64_t count) noexcept {
			return _bzhi_u64(std::numeric_limits<uint64_t>::max(), static_cast<uint32_t>(count));
		}

		JSONIFIER_INLINE static simd_register_t<64> load(read_buffer_ptr src, const uint64_t keepMask) noexcept {
			return _mm512_maskz_loadu_epi8(keepMask, src);
		}

		JSONIFIER_INLINE static void store(write_buffer_ptr dst, read_buffer_ptr src, const uint64_t count) noexcept {
			memcpy_wrapper::impl(dst, count, src);
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> exact(read_buffer_ptr src, read_buffer_ptr contentEnd, write_buffer_ptr dst, utf8_validation_state& state) noexcept {
			const simd_register_t<64> slashes{ lane::template splat<uint_c_v<'\\'>>() };
			const simd_register_t<64> quotes{ lane::template splat<uint_c_v<'"'>>() };
			const simd_register_t<64> spaces{ lane::template splat<0x20>() };
			cascade_validator<64> validator{ state };
			while (src < contentEnd) {
				const uint64_t remaining{ static_cast<uint64_t>(contentEnd - src) };
				const uint64_t keepMask{ keep(remaining) };
				const simd_register_t<64> values{ load(src, keepMask) };
				validator.checkRegister(values);
				const uint64_t stopMask{ lane::stops(values, quotes, slashes, spaces) & keepMask };
				if (stopMask == 0) {
					store(dst, src, remaining);
					validator.flush();
					return state.error ? nullptr : dst + remaining;
				}
				const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
				store(dst, src, offset);
				src += offset;
				dst += offset;
				if (validator.hardErrors() || !cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
					return nullptr;
				}
				validator.reset();
			}
			validator.flush();
			return state.error ? nullptr : dst;
		}

		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> closingQuote(read_buffer_ptr openQuote, read_buffer_ptr bound) noexcept {
			const uint64_t keepMask{ keep(static_cast<uint64_t>(bound - openQuote)) };
			const uint64_t quoteMask{ lane::bits(simd::opCmpEqRaw(load(openQuote, keepMask), lane::template splat<uint_c_v<'"'>>())) & keepMask };
			return openQuote + (std::bit_width(quoteMask) - 1);
		}

		JSONIFIER_INLINE static bool span(read_buffer_ptr src, const uint64_t remaining, utf8_validation_state& state) noexcept {
			const simd_register_t<64> values{ load(src, keep(remaining)) };
			if (!state.prevIncomplete && _mm512_movepi8_mask(values) == 0) {
				return true;
			}
			cascade_validator<64> validator{ state };
			validator.checkRegister(values);
			validator.flush();
			return !state.error && !state.prevIncomplete;
		}
	};
#endif

	struct string_cascade {
		template<typename loader = cascade_bounded_loader> JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> exactImpl(read_buffer_ptr src, read_buffer_ptr contentEnd,
			[[maybe_unused]] read_buffer_ptr docEnd, write_buffer_ptr dst) noexcept {
#if JSONIFIER_AVX512
			utf8_validation_state state{};
			if (!string_parse_executor<cascade_exact_step, cascade_widest_range>::impl(src, contentEnd, dst, state)) [[unlikely]] {
				return nullptr;
			}
			return cascade_masked_tail::exact(src, contentEnd, dst, state);
#else
			if (!cascade_exact_validation<loader>::impl(src, contentEnd, docEnd)) [[unlikely]] {
				return nullptr;
			}
			if (!string_parse_executor<cascade_exact_copy_step, cascade_range>::impl(src, contentEnd, dst)) [[unlikely]] {
				return nullptr;
			}
			return cascade_exact_copy_tail<loader>::impl(src, contentEnd, docEnd, dst);
#endif
		}

		JSONIFIER_INLINE static cascade_status openTail(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr& dst, utf8_validation_state& state) noexcept {
			while (src < docEnd) {
				cascade_status status{ state.prevIncomplete ? cascade_status::proceed : cascade_open_swar::impl(src, docEnd, dst) };
				if (status == cascade_status::proceed) {
					status = cascade_open_scan<16, false>::impl(src, docEnd, dst, state);
				}
				if (status != cascade_status::proceed) {
					return status;
				}
				state.reset();
			}
			return cascade_status::failed;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> openDescendingImpl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr dst) noexcept {
			utf8_validation_state state{};
			cascade_status status{ cascade_status::proceed };
			if (string_parse_executor<cascade_open_step, cascade_range>::impl(src, docEnd, dst, state, status)) {
				status = openTail(src, docEnd, dst, state);
			}
			return status == cascade_status::done ? dst : nullptr;
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> openImpl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr dst) noexcept {
			if constexpr (cascadeOpenDescending) {
				return openDescendingImpl(src, docEnd, dst);
			} else {
				return openAscendingImpl(src, docEnd, dst);
			}
		}

		JSONIFIER_INLINE static unrestrict_t<write_buffer_ptr> openAscendingImpl(read_buffer_ptr& src, read_buffer_ptr docEnd, write_buffer_ptr dst) noexcept {
			utf8_validation_state state{};
			while (src < docEnd) {
				cascade_status status{ cascade_open_swar::impl(src, docEnd, dst) };
				if (status == cascade_status::proceed) {
					status = cascade_open_scan<16, false>::impl(src, docEnd, dst, state);
				}
				if constexpr (16 < cascadeMidBytes) {
					if (status == cascade_status::proceed) {
						status = cascade_open_scan<cascadeMidBytes, false>::impl(src, docEnd, dst, state);
					}
				}
				if (status == cascade_status::proceed) {
					status = cascade_open_scan<cascadeWidestBytes, true>::impl(src, docEnd, dst, state);
				}
				if (status == cascade_status::done) {
					return dst;
				}
				if (status == cascade_status::failed) [[unlikely]] {
					return nullptr;
				}
				state.reset();
			}
			return nullptr;
		}

		template<typename loader = cascade_bounded_loader, typename char_type>
		JSONIFIER_INLINE static char_type* exact(read_buffer_ptr src, read_buffer_ptr contentEnd, read_buffer_ptr docEnd, char_type* dst) noexcept {
			write_buffer_ptr const begin{ std::bit_cast<write_buffer_ptr>(dst) };
			write_buffer_ptr const finish{ exactImpl<loader>(src, contentEnd, docEnd, begin) };
			return finish != nullptr ? dst + (finish - begin) : nullptr;
		}

		template<typename char_type> JSONIFIER_INLINE static cascade_scan_result open(read_buffer_ptr src, read_buffer_ptr docEnd, char_type* dst) noexcept {
			read_buffer_ptr close{ src };
			write_buffer_ptr const begin{ std::bit_cast<write_buffer_ptr>(dst) };
			write_buffer_ptr const finish{ openImpl(close, docEnd, begin) };
			if (finish == nullptr) [[unlikely]] {
				return {};
			}
			return { static_cast<uint64_t>(finish - begin), static_cast<uint64_t>(close - src) };
		}

		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> findClosingQuote(read_buffer_ptr openQuote, read_buffer_ptr bound) noexcept {
			read_buffer_ptr close{};
#if JSONIFIER_AVX512
			if (!string_parse_executor<cascade_closing_quote_step, cascade_widest_range>::impl(openQuote, bound, close)) {
				return close;
			}
			return cascade_masked_tail::closingQuote(openQuote, bound);
#else
			if (!string_parse_executor<cascade_closing_quote_step, cascade_range>::impl(openQuote, bound, close)) {
				return close;
			}
			return cascade_closing_quote_swar::impl(openQuote, bound);
#endif
		}
	};

	template<typename string_type, typename loader> struct cascade_exact_context {
		cascade_exact_context() = delete;

		JSONIFIER_INLINE cascade_exact_context(read_buffer_ptr srcNew, read_buffer_ptr contentEndNew, read_buffer_ptr docEndNew, bool& successNew) noexcept
			: contentEnd{ contentEndNew }, docEnd{ docEndNew }, src{ srcNew }, success{ successNew } {
		}

		cascade_exact_context& operator=(cascade_exact_context&&)	   = delete;
		cascade_exact_context(cascade_exact_context&&)				   = delete;
		cascade_exact_context& operator=(const cascade_exact_context&) = delete;
		cascade_exact_context(const cascade_exact_context&)			   = delete;

		JSONIFIER_INLINE_EXCEPT_GCC uint64_t operator()(remove_pointer_t<typename string_type::pointer>* __restrict ptrNew, uint64_t) const noexcept {
			const auto finish{ string_cascade::exact<loader>(src, contentEnd, docEnd, ptrNew) };
			success = finish != nullptr;
			return success ? static_cast<uint64_t>(finish - ptrNew) : uint64_t{};
		}

		read_buffer_ptr contentEnd{};
		read_buffer_ptr docEnd{};
		read_buffer_ptr src{};
		bool& success;
	};

	template<typename loader = cascade_bounded_loader, typename string_type>
	JSONIFIER_INLINE bool assignExactString(string_type& value, read_buffer_ptr src, read_buffer_ptr contentEnd, read_buffer_ptr docEnd) {
		const uint64_t rawLength{ static_cast<uint64_t>(contentEnd - src) };
		if constexpr (resize_and_overwriteable_types<string_type>) {
			bool success{};
			value.resize_and_overwrite(rawLength, cascade_exact_context<string_type, loader>{ src, contentEnd, docEnd, success });
			return success;
		} else {
			if constexpr (resizeable_types<string_type>) {
				value.resize(rawLength);
			}
			const auto finish{ string_cascade::exact<loader>(src, contentEnd, docEnd, value.data()) };
			if (finish == nullptr) [[unlikely]] {
				return false;
			}
			if constexpr (resizeable_types<string_type>) {
				value.resize(static_cast<uint64_t>(finish - value.data()));
			}
			return true;
		}
	}

	template<bool minified, typename string_type>
	JSONIFIER_INLINE bool assignBoundedString(string_type& value, read_buffer_ptr src, read_buffer_ptr bound, read_buffer_ptr docEnd, uint64_t& rawLength) {
		read_buffer_ptr close;
		if constexpr (minified) {
			close = bound - 1;
		} else {
			close = string_cascade::findClosingQuote(src - 1, bound);
		}
		if (close < src || *close != uint_c_v<'"'>) [[unlikely]] {
			return false;
		}
		rawLength = static_cast<uint64_t>(close - src);
		return assignExactString(value, src, close, docEnd);
	}

	struct cascade_quote_result {
		uint64_t rawLength{};
		uint64_t carry{};
		cascade_status status{};
		bool hasEscapes{};
		bool nonAscii{};
	};

	template<uint64_t width, bool bounded> struct cascade_quote_scan {
		using lane = cascade_lanes<width>;

		JSONIFIER_INLINE static bool more(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if constexpr (bounded) {
				return static_cast<uint64_t>(docEnd - src) >= width;
			} else {
				return src < docEnd;
			}
		}

		JSONIFIER_INLINE static simd_register_t<width> load(read_buffer_ptr src, read_buffer_ptr docEnd) noexcept {
			if constexpr (bounded) {
				return lane::load(src);
			} else {
				return cascade_guarded_load<width>::impl(src, docEnd);
			}
		}

		JSONIFIER_INLINE static cascade_status impl(read_buffer_ptr& src, read_buffer_ptr start, read_buffer_ptr docEnd, cascade_quote_result& result) noexcept {
			const simd_register_t<width> laneIndicesLocal{ lane::indices() };
			const simd_register_t<width> slashLanes{ lane::template splat<uint_c_v<'\\'>>() };
			const simd_register_t<width> quoteLanes{ lane::template splat<uint_c_v<'"'>>() };
			const simd_register_t<width> spaces{ lane::template splat<0x20>() };
			simd_register_t<width> highs{};
			while (more(src, docEnd)) {
				const simd_register_t<width> values{ load(src, docEnd) };
				const uint64_t quotes{ lane::bits(simd::opCmpEqRaw(values, quoteLanes)) };
				const uint64_t slashes{ lane::bits(simd::opCmpEqRaw(values, slashLanes)) };
				uint64_t stopMask{ (quotes | slashes | lane::bits(simd::opCmpLtRaw(values, spaces))) & ~result.carry };
				result.carry = 0;
				while (stopMask != 0) {
					const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
					const uint64_t bit{ uint64_t{ 1 } << offset };
					if ((quotes & bit) != 0) {
						result.nonAscii	 = result.nonAscii || lane::bits(simd::opOr(highs, lane::keepThrough(values, offset, laneIndicesLocal, spaces))) != 0;
						result.rawLength = static_cast<uint64_t>(src - start) + offset;
						return src + offset < docEnd ? cascade_status::done : cascade_status::failed;
					}
					if ((slashes & bit) == 0) [[unlikely]] {
						return cascade_status::failed;
					}
					result.hasEscapes = true;
					result.carry	  = static_cast<uint64_t>(offset + 1 == width);
					stopMask &= ~(bit | (bit << 1));
				}
				highs = simd::opOr(highs, values);
				src += width;
			}
			result.nonAscii = result.nonAscii || lane::bits(highs) != 0;
			return bounded ? cascade_status::proceed : cascade_status::failed;
		}
	};

	struct cascade_quote_step {
		template<uint64_t index>
		JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr& src, read_buffer_ptr start, read_buffer_ptr docEnd, cascade_quote_result& result) noexcept {
			result.status = cascade_quote_scan<cascade_width_v<index>, true>::impl(src, start, docEnd, result);
			return result.status == cascade_status::proceed ? src : nullptr;
		}
	};

	struct cascade_quote_finder {
		JSONIFIER_INLINE static bool impl(read_buffer_ptr src, read_buffer_ptr docEnd, cascade_quote_result& result) noexcept {
			read_buffer_ptr current{ src };
			if constexpr (cascadeOpenDescending) {
				if (string_parse_executor<cascade_quote_step, cascade_range>::impl(current, src, docEnd, result)) {
					result.status = cascade_quote_scan<16, false>::impl(current, src, docEnd, result);
				}
			} else {
				result.status = cascade_quote_scan<cascadeWidestBytes, false>::impl(current, src, docEnd, result);
			}
			return result.status == cascade_status::done;
		}
	};

	struct cascade_span_step {
		template<uint64_t index> JSONIFIER_INLINE static unrestrict_t<read_buffer_ptr> impl(read_buffer_ptr& src, read_buffer_ptr srcEnd, utf8_validation_state& state) noexcept {
			static constexpr uint64_t width{ cascade_width_v<index> };
			cascade_validator<width> validator{ state };
			while (static_cast<uint64_t>(srcEnd - src) >= width) {
				validator.checkRegister(cascade_lanes<width>::load(src));
				src += width;
			}
			validator.flush();
			return state.error ? nullptr : src;
		}
	};

	struct cascade_span_validator {
		JSONIFIER_INLINE static bool impl(read_buffer_ptr src, read_buffer_ptr srcEnd, [[maybe_unused]] read_buffer_ptr docEnd) noexcept {
			utf8_validation_state state{};
#if JSONIFIER_AVX512
			if (!string_parse_executor<cascade_span_step, cascade_widest_range>::impl(src, srcEnd, state)) [[unlikely]] {
				return false;
			}
#else
			if (!string_parse_executor<cascade_span_step, cascade_range>::impl(src, srcEnd, state)) [[unlikely]] {
				return false;
			}
#endif
			const uint64_t remaining{ static_cast<uint64_t>(srcEnd - src) };
			if (remaining == 0) {
				return !state.prevIncomplete;
			}
#if JSONIFIER_AVX512
			return cascade_masked_tail::span(src, remaining, state);
#else
			using lane = cascade_lanes<16>;
			if (!state.prevIncomplete && cascade_swar_window::template impl<cascade_bounded_loader>(src, docEnd, remaining).highs == 0) {
				return true;
			}
			cascade_validator<16> validator{ state };
			validator.checkRegister(lane::keepThrough(cascade_guarded_load<16>::impl(src, docEnd), remaining - 1, lane::indices(), lane::template splat<0x20>()));
			validator.flush();
			return !state.error && !state.prevIncomplete;
#endif
		}
	};

	template<typename string_type> struct cascade_copy_context {
		JSONIFIER_INLINE_EXCEPT_GCC uint64_t operator()(remove_pointer_t<typename string_type::pointer>* __restrict ptrNew, uint64_t) const noexcept {
			jsonifierMemcpy(ptrNew, src, length);
			return length;
		}

		read_buffer_ptr src{};
		uint64_t length{};
	};

	inline constexpr uint64_t inlineCopyCapacity{ 15ull };

	template<typename string_type> struct cascade_inline_copy_context {
		JSONIFIER_INLINE uint64_t operator()(remove_pointer_t<typename string_type::pointer>* __restrict ptrNew, uint64_t) const noexcept {
			pow2_memcpy::template impl<inlineCopyCapacity + 1>(ptrNew, src);
			return length;
		}

		read_buffer_ptr src{};
		uint64_t length{};
	};

	template<typename string_type> JSONIFIER_INLINE bool assignOpenString(string_type& value, read_buffer_ptr src, read_buffer_ptr docEnd, uint64_t& rawLength) {
		cascade_quote_result result{};
		if (!cascade_quote_finder::impl(src, docEnd, result)) [[unlikely]] {
			return false;
		}
		rawLength = result.rawLength;
		if (result.hasEscapes) [[unlikely]] {
			return assignExactString(value, src, src + rawLength, docEnd);
		}
		if (result.nonAscii && !cascade_span_validator::impl(src, src + rawLength, docEnd)) [[unlikely]] {
			return false;
		}
		if constexpr (resize_and_overwriteable_types<string_type>) {
			if (rawLength <= inlineCopyCapacity && static_cast<uint64_t>(docEnd - src) > inlineCopyCapacity && value.capacity() >= inlineCopyCapacity) {
				value.resize_and_overwrite(inlineCopyCapacity, cascade_inline_copy_context<string_type>{ src, rawLength });
				return true;
			}
			value.resize_and_overwrite(rawLength, cascade_copy_context<string_type>{ src, rawLength });
		} else {
			if constexpr (resizeable_types<string_type>) {
				value.resize(rawLength);
			}
			jsonifierMemcpy(value.data(), src, rawLength);
		}
		return true;
	}

}
