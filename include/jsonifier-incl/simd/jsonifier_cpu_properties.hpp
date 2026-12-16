/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/simd/jsonifier_cpu_properties.hpp
 */
#pragma once

#include <jsonifier-incl/core/defines.hpp>
#include <cstdint>

namespace jsonifier::inline JSONIFIER_TIER_NAMESPACE::internal {

	enum class cpu_property_types : uint64_t {
		simd_alignment,
		arg_alignment,
	};

	struct cpu_properties {
	  public:
#if defined(JSONIFIER_USE_COMPILER_TARGET)
		static constexpr uint64_t values[]{ JSONIFIER_AVX512 ? 64ULL : (JSONIFIER_AVX2 ? 32ULL : 16ULL), 64ULL };
#else
		static constexpr uint64_t values[]{ 32ULL, 64ULL };
#endif

		static consteval uint64_t getValue(cpu_property_types index) {
			return values[static_cast<uint64_t>(index)];
		}
	};

}
