<p align="center"><img src="./Logo.png?raw=true" width="450"/></p>

![Lines of Code](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/nihilai-collective/jsonifier/badges/loc.json&style=plastic)
[![License](https://img.shields.io/badge/license-MIT-blue.svg?style=plastic)](License.md)
[![C++](https://img.shields.io/badge/C%2B%2B-23-blue.svg?style=plastic)](https://isocpp.org/)
[![Header-only](https://img.shields.io/badge/header--only-yes-brightgreen.svg?style=plastic)](include/)

---
## Compiler Support
![MSVC](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=microsoft&logoColor=green&label=MSVC&labelColor=pewter&color=blue&branch=main)
![GCC](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=linux&logoColor=green&label=GCC&labelColor=pewter&color=blue&branch=main)
![CLANG](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=apple&logoColor=green&label=CLANG&labelColor=pewter&color=blue&branch=main)

## Operating System Support
![Windows](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=microsoft&logoColor=green&label=Windows&labelColor=pewter&color=blue&branch=main)
![Linux](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=linux&logoColor=green&label=Linux&labelColor=pewter&color=blue&branch=main)
![Mac](https://img.shields.io/github/actions/workflow/status/nihilai-collective/jsonifier/unit-tests.yml?style=plastic&logo=apple&logoColor=green&label=MacOS&labelColor=pewter&color=blue&branch=main)

---

# At least slightly\* faster than most JSON libraries, most of the time.  
##### *Often more than slightly.

----
Jsonifier uses SIMD structural indexing and compile-time perfect hash maps to read and write JSON **1.7x to 2.0x faster than Glaze** and **1.4x to 2.3x faster than simdjson**, across every major compiler and both x86-64 and ARM64. ([Dec 27, 2026 results](https://github.com/nihilai-collective/Json-Performance))

* **Schema-aware (reflected structs):** 3273 wins, 65 ties, and 61 losses in 3399 head-to-head tests against Glaze and simdjson on Linux, macOS, and Windows.
* **Faster reads:** geometric-mean parse throughput is 1.47x to 1.70x that of Glaze, 1.38x to 1.78x that of simdjson On Demand, and 1.35x to 1.58x that of simdjson's C++26 reflection reader on every GCC build.
* **Faster writes:** geometric-mean serialization throughput is 2.32x to 3.22x that of Glaze and 4.35x to 5.08x that of simdjson's C++26 reflection writer.
* **Generic (schemaless) parsing:** 4527 wins, 58 ties, and 79 losses in 4664 head-to-head tests against simdjson On Demand, running 1.28x to 1.55x faster across all 11 builds.
* **Portable:** CI-verified on GCC, Clang, and MSVC, on both the detected SIMD backend (whatever the runner's CPU supports, such as AVX-512 on x86-64 or NEON on arm64 macOS) and the pure-scalar fallback.
* **Strict:** fully [RFC8259](https://datatracker.ietf.org/doc/html/rfc8259) compliant.

<!-- dashboard:start -->
### Scoreboard

| Suite | ISA | Builds | Wins | Ties | Losses | Win rate | Geomean vs fastest rival |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| Schema-aware | AVX2 / NEON | 5 | **1476** | 37 | 32 | **95.5%** | **1.61x** |
| Schema-aware | AVX-512 (AMD) | 3 | **907** | 9 | 11 | **97.8%** | **1.64x** |
| Schema-aware | AVX-512 (Intel) | 3 | **890** | 19 | 18 | **96.0%** | **1.56x** |
| Generic (schemaless) | AVX2 / NEON | 5 | **2055** | 35 | 30 | **96.9%** | **1.36x** |
| Generic (schemaless) | AVX-512 (AMD) | 3 | **1229** | 13 | 30 | **96.6%** | **1.40x** |
| Generic (schemaless) | AVX-512 (Intel) | 3 | **1243** | 10 | 19 | **97.7%** | **1.31x** |
| Stage-1 (structural indexing) | AVX2 / NEON | 5 | **126** | 9 | 10 | **86.9%** | **1.25x** |
| Stage-1 (structural indexing) | AVX-512 (AMD) | 3 | **87** | 0 | 0 | **100.0%** | **1.36x** |
| Stage-1 (structural indexing) | AVX-512 (Intel) | 3 | **83** | 0 | 4 | **95.4%** | **1.32x** |
| **Total** | | | **8096** | **132** | **154** | **96.6%** | |

### Schema-aware

| Build | vs Glaze | vs simdjson | W-T-L | Win rate |
| :--- | :---: | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.84x | 2.27x | 309-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.89x | 1.52x | 309-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.97x | 2.23x | 261-30-18 | 84.5% |
| macOS Clang 23.1.8 | 1.83x | 1.53x | 290-7-12 | 93.9% |
| Windows MSVC 19.52.37032.0 | 1.80x | 1.77x | 307-0-2 | 99.4% |
| Linux GCC 16.2.0 (AMD AVX-512) | 2.00x | 2.17x | 299-4-6 | 96.8% |
| Linux Clang 24.0.0 (AMD AVX-512) | 2.02x | 1.50x | 307-1-1 | 99.4% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.84x | 1.64x | 301-4-4 | 97.4% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.75x | 2.00x | 287-13-9 | 92.9% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.87x | 1.38x | 298-6-5 | 96.4% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.81x | 1.66x | 305-0-4 | 98.7% |

### Generic (schemaless)

| Build | vs simdjson On Demand | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.29x | 419-1-4 | 98.8% |
| Linux Clang 24.0.0 | 1.31x | 424-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.40x | 389-24-11 | 91.7% |
| macOS Clang 23.1.8 | 1.44x | 401-10-13 | 94.6% |
| Windows MSVC 19.52.37032.0 | 1.37x | 422-0-2 | 99.5% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.28x | 393-7-24 | 92.7% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.40x | 420-2-2 | 99.1% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.55x | 416-4-4 | 98.1% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.28x | 412-7-5 | 97.2% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.30x | 415-1-8 | 97.9% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.37x | 416-2-6 | 98.1% |

### Stage-1 (structural indexing)

| Build | vs simdjson stage 1 | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.27x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.19x | 29-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.32x | 22-4-3 | 75.9% |
| macOS Clang 23.1.8 | 1.21x | 17-5-7 | 58.6% |
| Windows MSVC 19.52.37032.0 | 1.27x | 29-0-0 | 100.0% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.42x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.30x | 29-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.35x | 29-0-0 | 100.0% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.40x | 27-0-2 | 93.1% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.26x | 28-0-1 | 96.6% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.29x | 28-0-1 | 96.6% |

<sub>Geometric mean of per-test throughput ratios: Jsonifier's best variant against each competitor's best variant ("fastest rival" takes the fastest non-Jsonifier library per test). W-T-L is Jsonifier's head-to-head record, decided by Welch's t-test. Glaze has no schemaless or stage-1 entry.</sub>
<!-- dashboard:end -->

**Jsonifier is fully [RFC8259](https://datatracker.ietf.org/doc/html/rfc8259) compliant.**

A high-performance C++ library for validating, serializing, parsing, prettifying, and minifying JSON data, **very rapidly**.

It achieves this through the usage of [SIMD instructions](./include/jsonifier-incl/simd) as well as compile-time [hash maps](./include/jsonifier-incl/utilities/hash_map.hpp) for efficient key lookups during parsing.

- [Stage-1 Document](./Batched-Drain.md)
- [Full Arch Document](./Two-Stages.md)
- [Generic Parsing Document](./Generic-Parsing.md)
- [Serialization Document](./Serialization.md)
- [Benchmarks](https://github.com/nihilai-collective/Json-Performance)
- [More Benchmarks](https://github.com/Loki-Astari/JsonBenchmark)

---

> **Android:** `JSONIFIER_PLATFORM_ANDROID` is detected and handled distinctly from `JSONIFIER_PLATFORM_LINUX` (separate `mmap`/`unistd.h` wiring, its own entry in the supported-platform check), for NDK cross-compilation. It is not part of the CI matrix above, so treat it as best-effort rather than continuously verified.

## CPU Architecture Support

Jsonifier automatically detects and optimizes for your CPU architecture:

- **x64 / AMD64**: 64-bit extension of x86 with enhanced memory addressing
- **AVX**: 128-bit vector registers for SIMD operations
- **AVX2**: 256-bit vector registers with additional integer operations
- **AVX-512**: 512-bit vector registers for maximum parallelism (requires F + BW + VBMI2 support detected together)
- **PCLMULQDQ**: carry-less multiplication support, detected and used where available
- **ARM-NEON**: SIMD instructions for ARM processors
- **ARM-SVE2**: scalable vector extensions for ARM processors ⚠️ **experimental**: the SVE2 backend is new and still under active development; a handful of parsing cases are not yet handled correctly. NEON remains the recommended path for production ARM builds until SVE2 correctness is fully verified. Feedback and bug reports on SVE2-specific behavior are very welcome.

Exactly one SIMD backend is compiled into each build, chosen at configure time; nothing is selected at run time. A binary configured for AVX-512 requires AVX-512 on every machine that runs it, so configure for the lowest tier you need to support when distributing to mixed hardware. Pass `-DJSONIFIER_SIMD_TIER=AVX2` (or `AVX`, `NEON`, `NONE`, ...) at configure time to build a lower tier than the one detected. See [One tier per build](documentation/cpu_architecture_selection.md#one-tier-per-build).

Manual configuration and cross-compilation are supported by defining `JSONIFIER_CPU_INSTRUCTIONS` (plus `JSONIFIER_SVE2_VECTOR_BITS` for SVE2 targets) at CMake configure time, which replaces the detected feature bits with the target's. See [Overriding the Detected Features](documentation/cpu_architecture_selection.md#overriding-the-detected-features).

---

## Features

### Compile-Time Reflection
Structures are registered via template specialization using member pointers as non-type template parameters. No macros, no code generation, no runtime type registry; the entire schema is known to the compiler, which means key lookups collapse into compile-time hash-map dispatch and dead branches get eliminated before they exist. Custom JSON key names (kebab-case, digit-prefixed, reserved words) are handled at compile time via `makeJsonEntity<&member, "custom-name">()` with zero runtime overhead.

### SIMD-Accelerated Stage-1
Structural indexing runs through a batched-drain, fused-scan architecture: character classification, quote-scope tracking, and UTF-8 validation happen in the same pass over the input, with cross-SIMD-width validation state carried between blocks via a dedicated register-scoped validator. The structural index itself is stored as a compact array of offsets into the source buffer rather than raw pointers, keeping the index footprint small and cache-friendly. Everything the compiler can know statically about the target architecture (cache-line size, vector width, alignment) is baked into the binary as constexpr.

### UTF-8 Validation, By Default
Full UTF-8 validation runs as part of every parse, always, built on a Lemire/simdjson-derived table-lookup validator with both a bulk-buffer path and a streaming, register-scoped path that carries state across chunk boundaries. Validation is fused directly into string scanning rather than requiring a separate pass. Correctness is backed by the full Markus Kuhn UTF-8 stress-test corpus, alignment-sweep fuzzing, and page-boundary overrun checks.

### Purpose-Built Hash Maps
Key lookups during parsing use compile-time-generated hash maps. Structs with 0, 1, 2, or 3 fields get dedicated maps; larger ones fall through a compile-time cascade (single distinguishing byte, first byte plus unique column, unique byte plus length, unique column per length, and finally a seeded SIMD full-key hash) until one produces a collision-free table. No bucket walks; the lookup is generated for the specific set of keys your struct declares.

### Complete JSON Support
Full RFC8259 compliance. All types (objects, arrays, strings, numbers, booleans, null), full Unicode with proper surrogate-pair handling, all escape sequences, and `jsonifier::raw_json_data` for preserving arbitrary sub-trees verbatim.

### Flexible Parsing Modes
- **Default parsing**: single pass over the raw buffer, compile-time hash-map key dispatch, keys accepted in any order
- **Known-order parsing**: tries the declaration-order key first, then a self-tuning per-position memo, then the hash map; adds a fused literal-match fast path for minified input
- **Partial reading**: parse unordered or partial JSON structures
- **Arbitrary data**: work with unknown JSON via `raw_json_data`
- **Generic (schema-free) parsing**: lazy, On Demand-style `jsonifier_core::iterate` with re-readable values, out-of-order field access, JSON Pointers and `iterateMany` for NDJSON and comma-delimited streams

Every parsing-family test in the suite is run across all eight combinations of `partialRead`, `knownOrder`, and `nullTerminated`.

### Choosing a Parsing Mode
Full-document parses can take either the default fused single-pass path or the two-stage (stage-1 tape + stage-2) path, selected with `partialRead = true`. Which one is faster depends on whether your input is indented and which SIMD backend you are on. The [Two Stages, On Demand](Two-Stages.md) whitepaper measures both paths in one binary across 245 tests on five builds; its results suggest:

| Input | x86 (AVX2 / AVX-512) | ARM (NEON) |
|---|---|---|
| POD-type values | Fused (default): won all 15 | Fused (default): won all 10 |
| Minified documents | Fused (default) + `minified = true`: won 61 of 66 | Fused (default) + `minified = true`: won all 44 |
| Prettified documents | Two-stage (`partialRead = true`): won 63 of 66 | Fused (default): won 34 of 44 |

```cpp
// Minified input, any architecture
parser.parseJson<jsonifier::parse_options{ .minified = true }>(data, json);

// Prettified input on x86
parser.parseJson<jsonifier::parse_options{ .partialRead = true }>(data, json);

// Prettified input on NEON
parser.parseJson(data, json);
```

Notes from the data:
- The five minified documents the tape won on x86 were all under MSVC (Marine IK and Marine IK Reverse among them), so MSVC users parsing number-heavy minified input may want to benchmark both paths.
- On x86 the two-stage path wins prettified documents by up to roughly 45%; on NEON the fused path wins most of them, with GCC leaning a little more toward the tape than Clang.
- If you control the producer, `minifyJson` once and parse with `minified = true`: minified input on the fused path is the fastest combination on every platform measured.
- Add `knownOrder = true` when keys arrive in declaration order (see [Known Order Parsing](documentation/known_order.md)).
- Jsonifier does not yet pick the path automatically from architecture, compiler or indentation, so this choice is yours to make.

### Safety & Reliability
Comprehensive error reporting with source location tracking, backed by a compact, purpose-built status-code model: parsing, validation, minification, and prettification each propagate failure immediately on the first error rather than continuing to walk a broken buffer. Configurable maximum nesting depth (`parse_options::maxDepth`, default 1024) guards against malicious or runaway input.

Continuous integration runs AddressSanitizer and UndefinedBehaviorSanitizer on every push across every supported platform and compiler. The conformance test suite covers the full RFC8259 pass/fail battery (both the classic `jsonchecker` corpus and the full JSONTestSuite Y/N corpus) through both the typed and generic parsers, plus dedicated UTF-8 correctness tests including the full Markus Kuhn stress-test set, chunk/block-boundary crossings, unaligned-pointer sweeps, and an mmap page-boundary fault check.

---

## Testing

Every push runs the full unit-test suite on Ubuntu (Clang/GCC), macOS (Clang/GCC), and Windows (MSVC), with ASan and UBSan enabled where supported, once with the detected SIMD backend and once more as a pure-scalar build (`JSONIFIER_CPU_INSTRUCTIONS=0`). See [Unit Tests](documentation/unit_tests.md) for the CI setup, how to run the tests locally, and a breakdown of every test suite.

---

## Quick Example

```cpp
#include <jsonifier>

struct event {
    int64_t id{};
    std::string name{};
    std::optional<std::string> logo{};
    std::vector<int64_t> topicIds{};
};

struct catalog {
    std::unordered_map<std::string, event> events{};
    std::string schema_version{};
};

template<> struct jsonifier::core<event> {
    using value_type = event;
    static constexpr auto parseValue = createValue<
        &value_type::id,
        &value_type::name,
        &value_type::logo,
        &value_type::topicIds>();
};

template<> struct jsonifier::core<catalog> {
    using value_type = catalog;
    static constexpr auto parseValue = createValue<
        &value_type::events,
        makeJsonEntity<&value_type::schema_version, "schema-version">()>();
};

int32_t main() {
    jsonifier::jsonifier_core<> parser;

    catalog data;
    std::string json = R"({"events":{"42":{"id":42,"name":"Concert","logo":null,"topicIds":[1,2,3]}},"schema-version":"1.0"})";
    parser.parseJson(data, json);

    std::string output;
    parser.serializeJson(data, output);

    return 0;
}
```

Note the `makeJsonEntity<&value_type::schema_version, "schema-version">()`: Jsonifier maps the C++-legal `schema_version` member to the kebab-case `"schema-version"` key in JSON entirely at compile time, with zero runtime cost.

Warning: Include only <jsonifier>. Direct inclusion of internal headers may cause unrelated code in the including translation unit to become uncompilable.

The `jsonifier_core<>` type is templated on an initial scratch-buffer size in bytes (default 1MB), e.g. `jsonifier::jsonifier_core<4 * 1024 * 1024> parser;` for workloads that consistently deal with larger documents. It is compiled for the single SIMD tier configured at build time, so a binary configured for AVX-512 requires AVX-512 on every machine that runs it. See [Backends and the Core](documentation/cpu_architecture_selection.md#backends-and-the-core).

---

## Godbolt

Some users may want to browse code along with the compiled assembly. The following examples use the Jsonifier trunk available on Compiler Explorer:

- Schema-aware parsing: [Ice Lake (AVX-512)](https://godbolt.org/z/nzMP4qsMq), [Haswell (AVX2)](https://godbolt.org/z/69T5dqf55), [NEON](https://godbolt.org/z/r6a7qc8zM)
- Schema-aware serializing: [Ice Lake (AVX-512)](https://godbolt.org/z/ce1jdvfzs), [Haswell (AVX2)](https://godbolt.org/z/YoEoq6YW8), [NEON](https://godbolt.org/z/Te4vjP44f)

---

## Documentation

### Getting Started
- [Installation](documentation/installation.md): Install via vcpkg, CMake FetchContent, or source
- [Quick Start](documentation/quickstart.md): Five-minute onramp with a working example

### Core Usage
- [Reflection](documentation/reflection.md): Registering structures with compile-time reflection
- [Serializing & Parsing](documentation/usage_serializing_parsing.md): Complete serialization/parsing guide
- [Validating](documentation/validating.md): JSON validation against RFC standards

### Optimization
- [Known Order Parsing](documentation/known_order.md): Guaranteed-order optimization for hot paths
- [Optimizing For Minified JSON](documentation/optimizing_for_minified_json.md): Boost performance for minified input
- [Partial Reading](documentation/partial_reading.md): Parse unordered or partial JSON structures
- [CPU Architecture Selection](documentation/cpu_architecture_selection.md): Configure-time backend selection, stage-1 step tuning, and manual CPU instruction set configuration, including SVE2 and cross-compilation overrides

### Output Formatting
- [Prettifying](documentation/prettifying.md): Pretty-print JSON with customizable indentation
- [Minifying](documentation/minifying.md): Minify JSON for compact output

### Advanced Topics
- [UTF-8 Validation](documentation/utf8_validation.md): Cross-SIMD-width validation architecture
- [Error Handling](documentation/errors.md): Detailed error reporting and handling
- [Excluding Keys at Runtime](documentation/excluding_keys.md): Dynamic key exclusion during serialization
- [Parsing Arbitrary Data](documentation/parsing_arbitrary_data.md): Working with unknown JSON structures
- [Generic Parsing](documentation/generic_parsing.md): Schema-free, On Demand-style parsing and NDJSON or comma-delimited streams
- [Unit Tests](documentation/unit_tests.md): CI matrix, running tests locally, and everything the suite covers

---

## Requirements

- CMake 3.28 or later
- C++23 compliant compiler (MSVC 2022 v19.40+, GCC 14+, Clang 18+)
- Supported CPU (x64, ARM64 with NEON or SVE2*)

<sub>* SVE2 support is experimental; see the CPU Architecture Support section above.</sub>

---

## License

This library is licensed under the MIT License. See the [LICENSE](License.md) file for details.

---

## Acknowledgments

- SIMD parsing techniques inspired by [simdjson](https://github.com/simdjson/simdjson)
- Reflection interface inspired by [Glaze](https://github.com/stephenberry/glaze)
- [zmij](https://github.com/vitaut/zmij) for shortest round-trip float serialization
- FastFloat for number parsing
- Unit test harness: [rt-ut](https://github.com/nihilai-collective/rt-ut)
- Raymond, because, Thanks.
- Paul M. "Back yourself up, back your words up." 

---

## Contributing

Contributions are welcome! Please feel free to submit pull requests or open issues on GitHub.

---

*The contents of the documentation in this project were mostly generated with Claude Opus 5.5, then reviewed by an engineer. The code in this project was "AI Assisted" according to [this definition](https://nihilai-collective.net/how-we-work#ai-assisted-vs-ai-generated)*
