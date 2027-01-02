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
Jsonifier uses SIMD structural indexing and compile-time perfect hash maps to read and write JSON **1.7x to 2.0x faster than Glaze** and **1.4x to 2.2x faster than simdjson**, across every major compiler and both x86-64 and ARM64. ([Jan 1, 2027 results](https://github.com/nihilai-collective/Json-Performance))

* **Schema-aware (reflected structs):** 3808 wins, 68 ties, and 141 losses in 4017 head-to-head tests against Glaze and simdjson on Linux, macOS, Windows, and Android.
* **Faster reads:** geometric-mean parse throughput is 1.21x to 1.69x that of Glaze, 1.37x to 1.76x that of simdjson On Demand, and 1.31x to 1.53x that of simdjson's C++26 reflection reader on every GCC build.
* **Faster writes:** geometric-mean serialization throughput is 2.25x to 3.27x that of Glaze and 4.36x to 4.78x that of simdjson's C++26 reflection writer.
* **Generic (schemaless) parsing:** 5307 wins, 76 ties, and 129 losses in 5512 head-to-head tests against simdjson On Demand, running 1.26x to 1.54x faster across all 13 builds.
* **Strict:** fully [RFC8259](https://datatracker.ietf.org/doc/html/rfc8259) compliant.

<!-- dashboard:start -->
### Scoreboard

| Suite | ISA | Builds | Wins | Ties | Losses | Win rate | Geomean vs fastest rival |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| Schema-aware | AVX2 | 3 | **924** | 1 | 2 | **99.7%** | **1.62x** |
| Schema-aware | NEON | 2 | **548** | 51 | 19 | **88.7%** | **1.57x** |
| Schema-aware | AVX-512 (AMD) | 3 | **907** | 6 | 14 | **97.8%** | **1.64x** |
| Schema-aware | AVX-512 (Intel) | 3 | **893** | 9 | 25 | **96.3%** | **1.55x** |
| Schema-aware | SVE2 (Pixel 10) | 2 | **536** | 1 | 81 | **86.7%** | **1.44x** |
| Generic (schemaless) | AVX2 | 3 | **1272** | 0 | 0 | **100.0%** | **1.31x** |
| Generic (schemaless) | NEON | 2 | **794** | 35 | 19 | **93.6%** | **1.41x** |
| Generic (schemaless) | AVX-512 (AMD) | 3 | **1234** | 12 | 26 | **97.0%** | **1.40x** |
| Generic (schemaless) | AVX-512 (Intel) | 3 | **1233** | 18 | 21 | **96.9%** | **1.32x** |
| Generic (schemaless) | SVE2 (Pixel 10) | 2 | **774** | 11 | 63 | **91.3%** | **1.30x** |
| Stage-1 (structural indexing) | AVX2 | 3 | **87** | 0 | 0 | **100.0%** | **1.21x** |
| Stage-1 (structural indexing) | NEON | 2 | **47** | 5 | 6 | **81.0%** | **1.27x** |
| Stage-1 (structural indexing) | AVX-512 (AMD) | 3 | **87** | 0 | 0 | **100.0%** | **1.36x** |
| Stage-1 (structural indexing) | AVX-512 (Intel) | 3 | **86** | 0 | 1 | **98.9%** | **1.29x** |
| Stage-1 (structural indexing) | SVE2 (Pixel 10) | 2 | **56** | 0 | 2 | **96.6%** | **1.26x** |
| **Total** | | | **9478** | **149** | **279** | **95.7%** | |

### Schema-aware

| Build | vs Glaze | vs simdjson | W-T-L | Win rate |
| :--- | :---: | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.83x | 2.22x | 309-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.89x | 1.49x | 309-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 | 1.76x | 1.75x | 306-1-2 | 99.0% |
| macOS GCC 16.2.0 | 1.99x | 2.19x | 255-41-13 | 82.5% |
| macOS Clang 23.1.8 | 1.88x | 1.50x | 293-10-6 | 94.8% |
| Linux GCC 16.2.0 (AMD AVX-512) | 2.01x | 2.13x | 302-1-6 | 97.7% |
| Linux Clang 24.0.0 (AMD AVX-512) | 2.03x | 1.48x | 309-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.87x | 1.63x | 296-5-8 | 95.8% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.76x | 1.97x | 285-7-17 | 92.2% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.86x | 1.37x | 303-1-5 | 98.1% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.80x | 1.62x | 305-1-3 | 98.7% |
| Android GCC 16.2.0 (Pixel 10 SVE2) | 1.67x | 2.06x | 265-0-44 | 85.8% |
| Android Clang 23.1.6 (Pixel 10 SVE2) | 1.70x | 1.40x | 271-1-37 | 87.7% |

### Generic (schemaless)

| Build | vs simdjson On Demand | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.28x | 424-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.30x | 424-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 | 1.33x | 424-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.39x | 389-27-8 | 91.7% |
| macOS Clang 23.1.8 | 1.44x | 405-8-11 | 95.5% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.28x | 405-4-15 | 95.5% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.39x | 416-3-5 | 98.1% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.54x | 413-5-6 | 97.4% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.26x | 402-12-10 | 94.8% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.31x | 414-2-8 | 97.6% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.38x | 417-4-3 | 98.3% |
| Android GCC 16.2.0 (Pixel 10 SVE2) | 1.27x | 389-6-29 | 91.7% |
| Android Clang 23.1.6 (Pixel 10 SVE2) | 1.34x | 385-5-34 | 90.8% |

### Stage-1 (structural indexing)

| Build | vs simdjson stage 1 | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.23x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.16x | 29-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 | 1.24x | 29-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.25x | 24-2-3 | 82.8% |
| macOS Clang 23.1.8 | 1.29x | 23-3-3 | 79.3% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.43x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.28x | 29-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.39x | 29-0-0 | 100.0% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.35x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.26x | 28-0-1 | 96.6% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.27x | 29-0-0 | 100.0% |
| Android GCC 16.2.0 (Pixel 10 SVE2) | 1.20x | 27-0-2 | 93.1% |
| Android Clang 23.1.6 (Pixel 10 SVE2) | 1.31x | 29-0-0 | 100.0% |

<sub>Geometric mean of per-test throughput ratios: Jsonifier's best variant against each competitor's best variant ("fastest rival" takes the fastest non-Jsonifier library per test). W-T-L is Jsonifier's head-to-head record, decided by Welch's t-test. Glaze has no schemaless or stage-1 entry.</sub>
<!-- dashboard:end -->

A high-performance C++ library for validating, serializing, parsing, prettifying, and minifying JSON data, **very rapidly**.

- [Stage-1 Document](./Batched-Drain.md)
- [Full Arch Document](./Two-Stages.md)
- [Generic Parsing Document](./Generic-Parsing.md)
- [Serialization Document](./Serialization.md)
- [Benchmarks](https://github.com/nihilai-collective/Json-Performance)
- [More Benchmarks](https://github.com/Loki-Astari/JsonBenchmark)

---  

## CPU Architecture Support

Supported backends: AVX-512 (F + BW + VBMI2), AVX2, AVX, NEON, SVE2 (experimental) and a scalar fallback.

We chose to pick the CPU at configure time instead of at runtime, to allow for easier force-inlining of the various functions without having to rely on virtual tables or runtime branches.

If you are shipping to other people's machines, you need to make sure to only compile for the highest backend that all of them support, or check out our [jsonifier/clickhouse](https://github.com/nihilai-collective/Jsonifier/tree/clickhouse) branch for compiling "multiple backends" into a single binary, to be chosen from at runtime.

```bash
cmake -B build -DJSONIFIER_SIMD_TIER=AVX2
```

SVE2 passes our full unit tests and parses every document in our benchmark corpus correctly on a Pixel 10, but it only supports 128-bit vectors and is not part of our CI, so use it with this in mind.

If you want to run this on Android, build it with a proper cross-compiler, and make sure to build with the NEON backend if you want to ensure proper CI-tested kernels. Android itself is not part of our CI.

See [One tier per build](documentation/cpu_architecture_selection.md#one-tier-per-build) and [Overriding the Detected Features](documentation/cpu_architecture_selection.md#overriding-the-detected-features).

---  

## Features

### Compile-Time Reflection
Structs are registered via template specialization using member pointers as NTTPs (non-type template parameters). This allows us to know the entire schema at compile time, which means that key lookups are either resolved through our `knownOrder` optimization, or via compile-time hashmap lookups. You can also choose custom JSON key names using our `makeJsonEntity<&class::member, "custom-name">()` function.

### Structural Indexing
Structural indexing is run through what we call a [batched-drain, fused-scan](Batched-Drain.md) architecture, which is when you scan the input document to detect the indexes of structural characters. This collection of indices is stored as an array of offsets into the source buffer, as `uint32_t` values.

### UTF-8 Validation
The bytes only need to be validated as valid UTF-8 inside of the strings because, by definition, every other value that gets parsed gets validated as valid UTF-8, whether you are validating that it is a valid number, null, bool, or structural. So Jsonifier's stage 1 does no UTF-8 validation. A string is validated when it is read, and there is no option to turn it off.

Run `validateUtf8` over the document if you need all of its bytes checked, or `validateJson` if you need the whole document validated. See [Batched Drain, Fused Scan](Batched-Drain.md) for more.

### Compile-Time Hash Maps
When parsing in a way that uses our compile-time hashmaps, structs each get a dedicated style of hashmap depending on the "profile" of keys, where small structs (0, 1, 2, or 3 members) get simple lookups, and larger ones fall through a cascade of increasingly "elaborate" maps that allow for more complex member structures to be mapped.

### Complete JSON Support
All types, including objects, arrays, strings, numbers, booleans, and nulls are supported, as is full Unicode with proper surrogate-pair handling, as well as all escape sequences.

### Flexible Parsing Modes
- **Default parsing**: Uses our single-pass `scalar-structural iteration` mode.
- **Known-order parsing**: Attempts to parse the keys as though they are arriving in the `jsonifier::core` declared order, falling back to a hash lookup only if a key does not appear to match in this order.
- **Partial reading**: Parses unordered or partial JSON structures, using our [two-stage](Two-Stages.md) architecture.
- **Arbitrary data**: Work with unknown JSON via `raw_json_data`.
- **Generic (schema-free) parsing**: Lazy, simdjson (On Demand)-style parsing, with optimized out-of-order field access, JSON Pointers and `iterateMany` for NDJSON and comma-delimited streams.

Every parsing-family test in the suite is run across all eight combinations of `partialRead`, `knownOrder`, and `nullTerminated`.

### Choosing a Parsing Mode
Jsonifier typically defaults to the fused path, unless you specify `partialRead == true` in the `parse_options`, in which case it runs the two-stage path.

It seems to be that running the tape/two-stage method, when parsing in a schema-aware context, is more efficient for parsing some prettified, number-heavy documents, primarily on x86 architectures.

We would say to enable `partialRead` whenever you are parsing documents that appear to run more rapidly with it than with our fused path, in the benchmarks presented in [Two Stages, On Demand](Two-Stages.md), or when tested on your own hardware.

```cpp
parser.parseJson(data, json);
parser.parseJson<jsonifier::parse_options{ .minified = true }>(data, json);
parser.parseJson<jsonifier::parse_options{ .partialRead = true }>(data, json);
```

### Safety & Reliability
This library has comprehensive error reporting, where the source location, error-type (parsing, validation, minification, prettification), as well as the string-bytes from the error index are reported via our `error` class. The first error is reported and the process is aborted at that point.

---  

## Testing

We run CI across a multitude of test corpuses:
- JSONTestSuite: 95 must-accept and 188 must-reject documents
- jsonchecker: 27 pass and 77 fail documents
- Markus Kuhn's UTF-8 stress test
- fast_float number corpora: 295,293 values
- 13 real-world documents, each minified and prettified
- 27 round-trip documents

Across our full platform matrix:
- macOS + Clang
- macOS + GCC
- Ubuntu + Clang
- Ubuntu + GCC
- Windows + MSVC

For both our full SIMD-enabled backends and also our fallback backend.

See [Unit Tests](documentation/unit_tests.md).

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

You should only include the publicly exposed `<jsonifier>` header, given that including any of our internal headers would likely cause unrelated code to become uncompilable.

It would be best to leave the `jsonifier_core<>`'s template parameter as default unless you require larger or smaller default buffer sizes (such as when running in memory constrained environments or needing a headstart on massive allocations). See [Backends and the Core](documentation/cpu_architecture_selection.md#backends-and-the-core).

---  

## Godbolt

The following examples use the Jsonifier trunk available on Compiler Explorer:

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
- Supported CPU (x64, ARM64 with NEON or experimental SVE2)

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

[Contributions](.github/Contributing.md) are welcome!

---  

## License

This library is licensed under the [MIT License](License.md).

---  
