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
Jsonifier uses SIMD structural indexing and compile-time perfect hash maps to read and write JSON **1.7x to 2.0x faster than Glaze** and **1.4x to 2.2x faster than simdjson**, across every major compiler and both x86-64 and ARM64. ([Dec 30, 2026 results](https://github.com/nihilai-collective/Json-Performance))

* **Schema-aware (reflected structs):** 3265 wins, 73 ties, and 61 losses in 3399 head-to-head tests against Glaze and simdjson on Linux, macOS, and Windows.
* **Faster reads:** geometric-mean parse throughput is 1.44x to 1.70x that of Glaze, 1.36x to 1.74x that of simdjson On Demand, and 1.31x to 1.53x that of simdjson's C++26 reflection reader on every GCC build.
* **Faster writes:** geometric-mean serialization throughput is 2.27x to 3.39x that of Glaze and 4.30x to 4.86x that of simdjson's C++26 reflection writer.
* **Generic (schemaless) parsing:** 4539 wins, 47 ties, and 78 losses in 4664 head-to-head tests against simdjson On Demand, running 1.27x to 1.54x faster across all 11 builds.
* **Strict:** fully [RFC8259](https://datatracker.ietf.org/doc/html/rfc8259) compliant.

<!-- dashboard:start -->
### Scoreboard

| Suite | ISA | Builds | Wins | Ties | Losses | Win rate | Geomean vs fastest rival |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| Schema-aware | AVX2 / NEON | 5 | **1473** | 48 | 24 | **95.3%** | **1.60x** |
| Schema-aware | AVX-512 (AMD) | 3 | **905** | 5 | 17 | **97.6%** | **1.63x** |
| Schema-aware | AVX-512 (Intel) | 3 | **887** | 20 | 20 | **95.7%** | **1.54x** |
| Generic (schemaless) | AVX2 / NEON | 5 | **2069** | 22 | 29 | **97.6%** | **1.35x** |
| Generic (schemaless) | AVX-512 (AMD) | 3 | **1235** | 16 | 21 | **97.1%** | **1.39x** |
| Generic (schemaless) | AVX-512 (Intel) | 3 | **1235** | 9 | 28 | **97.1%** | **1.30x** |
| Stage-1 (structural indexing) | AVX2 / NEON | 5 | **135** | 3 | 7 | **93.1%** | **1.21x** |
| Stage-1 (structural indexing) | AVX-512 (AMD) | 3 | **87** | 0 | 0 | **100.0%** | **1.37x** |
| Stage-1 (structural indexing) | AVX-512 (Intel) | 3 | **86** | 0 | 1 | **98.9%** | **1.29x** |
| **Total** | | | **8112** | **123** | **147** | **96.8%** | |

### Schema-aware

| Build | vs Glaze | vs simdjson | W-T-L | Win rate |
| :--- | :---: | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.82x | 2.21x | 309-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.89x | 1.50x | 309-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.96x | 2.18x | 261-32-16 | 84.5% |
| macOS Clang 23.1.8 | 1.86x | 1.52x | 288-15-6 | 93.2% |
| Windows MSVC 19.52.37032.0 | 1.77x | 1.74x | 306-1-2 | 99.0% |
| Linux GCC 16.2.0 (AMD AVX-512) | 2.01x | 2.14x | 301-0-8 | 97.4% |
| Linux Clang 24.0.0 (AMD AVX-512) | 2.04x | 1.48x | 307-2-0 | 99.4% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.82x | 1.61x | 297-3-9 | 96.1% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.75x | 1.96x | 281-14-14 | 90.9% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.87x | 1.37x | 304-2-3 | 98.4% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.79x | 1.63x | 302-4-3 | 97.7% |

### Generic (schemaless)

| Build | vs simdjson On Demand | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.28x | 421-1-2 | 99.3% |
| Linux Clang 24.0.0 | 1.30x | 423-0-1 | 99.8% |
| macOS GCC 16.2.0 | 1.40x | 410-9-5 | 96.7% |
| macOS Clang 23.1.8 | 1.44x | 391-12-21 | 92.2% |
| Windows MSVC 19.52.37032.0 | 1.35x | 424-0-0 | 100.0% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.27x | 397-12-15 | 93.6% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.38x | 419-2-3 | 98.8% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.54x | 419-2-3 | 98.8% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.27x | 412-4-8 | 97.2% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.29x | 413-2-9 | 97.4% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.35x | 410-3-11 | 96.7% |

### Stage-1 (structural indexing)

| Build | vs simdjson stage 1 | W-T-L | Win rate |
| :--- | :---: | :---: | :---: |
| Linux GCC 16.2.1 | 1.24x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 | 1.15x | 29-0-0 | 100.0% |
| macOS GCC 16.2.0 | 1.22x | 26-1-2 | 89.7% |
| macOS Clang 23.1.8 | 1.20x | 22-2-5 | 75.9% |
| Windows MSVC 19.52.37032.0 | 1.24x | 29-0-0 | 100.0% |
| Linux GCC 16.2.0 (AMD AVX-512) | 1.42x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 (AMD AVX-512) | 1.30x | 29-0-0 | 100.0% |
| Windows MSVC 19.52.37032.0 (AMD AVX-512) | 1.41x | 29-0-0 | 100.0% |
| Linux GCC 16.2.0 (Intel AVX-512) | 1.35x | 29-0-0 | 100.0% |
| Linux Clang 24.0.0 (Intel AVX-512) | 1.27x | 28-0-1 | 96.6% |
| Windows MSVC 19.52.37032.0 (Intel AVX-512) | 1.25x | 29-0-0 | 100.0% |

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

## CPU Architecture Support

Supported backends: AVX-512 (F + BW + VBMI2), AVX2, AVX, NEON, SVE2 (experimental) and a scalar fallback.

We chose to pick the CPU at configure time instead of at runtime, to allow for easier force-inlining of the various functions without having to rely on virtual tables or runtime branches.

If you are shipping to other people's machines, you need to make sure to only compile for the highest backend that all of them support, or check out our [jsonifier/clickhouse](https://github.com/nihilai-collective/Jsonifier/tree/clickhouse) branch for compiling "multiple backends" into a single binary, to be chosen from at runtime.

```bash
cmake -B build -DJSONIFIER_SIMD_TIER=AVX2
```

SVE2 seems to parse incorrectly for a handful of the documents in our benchmark corpus, so use it with this in mind.

If you want to run this on Android, build it with a proper cross-compiler, and make sure to build with the NEON backend if you want to ensure proper unit-tested kernels. Android itself is not part of our CI.

See [One tier per build](documentation/cpu_architecture_selection.md#one-tier-per-build) and [Overriding the Detected Features](documentation/cpu_architecture_selection.md#overriding-the-detected-features).

---

## Features

### Compile-Time Reflection
Structs are registered via template specialization using member pointers as NTTPs (non-type template parameters). This allows us to know the entire schema at compile time, which means that key lookups are either resolved through our `knownOrder` optimization, or via compile-time hashmap lookups. You can also choose custom JSON key names using our `makeJsonEntity<&class::member, "custom-name">()` function.

### Structural Indexing
Structural indexing is run through what we call a [batched-drain, fused-scan](Batched-Drain.md) architecture, which is when you scan the input document to detect the indexes of structural characters. This collection of indices is stored as an array of offsets into the source buffer, as `uint32_t` values.

### UTF-8 Validation
The bytes only need to be validated as valid UTF-8 inside of the strings because, by definition, every other value that gets parsed gets validated as valid UTF-8, whether you are validating that it is a valid number, null, bool, or structural. So Jsonifier's stage 1 does no UTF-8 validation. A string is validated when it is read, and there is no option to turn it off.

Jsonifier only checks the strings that you read. Run `validateUtf8` over the document if you need all of its bytes checked, or `validateJson` if you need the whole document validated. See [Batched Drain, Fused Scan](Batched-Drain.md) for more.

### Compile-Time Hash Maps
When parsing in a way that uses our compile-time hashmaps, structs each get a dedicated style of hashmap depending on the "profile" of keys, where small structs (0, 1, 2, or 3 members) get simple lookups, and larger ones fall through a cascade of increasingly "elaborate" maps that allow for more complex member structures to be mapped.

### Complete JSON Support
This parser is 100% RFC8259 compliant. All types, including objects, arrays, strings, numbers, booleans, and nulls are supported, as is full Unicode with proper surrogate-pair handling, as well as all escape sequences.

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
