# Jsonifier Serialization: Design and Performance

*[Nihilai Collective](https://nihilai-collective.net)*  
*Jsonifier, January 2027*  

---

## Abstract

This serializer moves as much to compile-time as possible, while also ensuring that what happens at runtime happens as efficiently as possible, such as by only performing power-of-2-constexpr-known-sized memcpies, and serializing numbers using massive tables of values, as well as by iterating over members using the CABERIHT pattern.

## Architecture

The whole pipeline is resolved at compile time from `jsonifier::core<T>` and `serialize_options`.

```mermaid
flowchart LR
    A["serializeJson<br/>entry point"] --> B["Size pass<br/>staticSize shortcuts"]
    B --> C["Resize<br/>bound + 64 bytes slack"]
    C --> D["Write pass<br/>fixed-width overstores"]
    D --> E["Member headers<br/>one packed store each"]
    D --> F["Strings<br/>SIMD, SWAR, scalar"]
    D --> G["Integers<br/>4 digits per store"]
    D --> H["Floats<br/>zmij shortest round-trip"]
```

`serialize<options>` calls the `serialize_impl` specialization of each type directly. Types under a compile-time cost limit are force-inlined, and larger ones are called as functions.

During CMake config time, Jsonifier executes a single binary that detects the CPU architecture on the current system, or allows you to manually override this with CMake cache values, through our CMake library [voided-hw-detection](https://github.com/nihilai-collective/voided-hw-detection). We pick the instruction set at build time because it allows for easier force-inlining of the various functions.

## Key techniques

### Size first, then write

We count the most space that the output could need before writing it, which is `6n + 2` bytes for a string of `n` characters. Over 1 MiB, we may count the escapes exactly instead, or if you set `prescanStrings`. Large minified outputs may also start from a guess, based on earlier calls.

### Writing through `resize_and_overwrite`

We used `resize_and_overwrite` because it allows you to allocate space without writing into every single byte at the same time, essentially a reserve that also allows you to set the size after writing to that size.

### Member iteration: CABERIHT

CABERIHT stands for Constexpresh Aggregated Bases for Efficient Runtime Iteration of Heterogeneous Types. It is CAFBERIHT without the filter, which [its own paper](https://nihilai-collective.net/cafberiht) [1] describes. Each member of an object becomes a base class of `serialize_map`, and one fold expression calls them in order:

```cpp
((bufferPtr = bases::processIndex(value, bufferPtr, indent)), ...);
```

We used it because it allows you to generate a collection of serially executed code-calls instead of running a loop with a counter. It is also not unlike a tuple, besides the fact that if you used `std::tuple` you would be adding to your compile times with template recursion, which is how GCC's and MSVC's standard libraries build it.

### Copies have a compile-time power-of-2 size

`pow2_memcpy` won't compile with a size that isn't a power of 2. Longer copies go through `jsonifierMemcpy`, which only calls `std::memcpy` above 256 bytes. When serializing an object, only a key that long gets there. We compare copy routines in [memcpy-decomp](https://github.com/nihilai-collective/memcpy-decomp) [2].

### Booleans

We saw the boolean trick being used in Glaze and thought it was cool. It appeared in [Glaze v3.3.0](https://github.com/stephenberry/glaze/releases/tag/v3.3.0), and the Glaze version that we benchmark no longer uses it.

`falseVInt` is the word `false` as one integer, and `trueVInt` is the difference between `false` and `true`:

```cpp
const uint64_t state{ falseVInt - (value * trueVInt) };
pow2_memcpy::template impl<8>(bufferPtr, &state);
return bufferPtr + (5 - value);
```

On GCC, we branch on the value and store one of the two words instead.

On the Bool test, Jsonifier leads Glaze by 6.26–77.28× freshly allocated on the five AVX2 and NEON builds.

### Strings

Strings under 16 bytes are loaded 16 bytes at a time, which can read past the end of the string, but never into the next 4 KiB page. Part of our string copying is sampled from simdjson [7].

### Integers

Digits are copied from a table, up to 4 at a time. The idea for this version of our original 4-digit algorithm came from simdjson [7].

With the string reused, Jsonifier leads the fastest other library on all five AVX2 and NEON builds, by 1.19× to 3.92× on Int64 and by 1.37× to 4.42× on Uint64.

### Floats

Our float writer is modified from [zmij](https://github.com/vitaut/zmij) [9], by Victor Zverovich. Doubles that are whole numbers below 100,000,000 go to the integer writer instead.

### Arrays of numbers

The idea spawned from the ether one night, upon realizing that most arrays are homogeneous in "number-style".

When we write a substantial array of numbers (8 or more), we profile the first non-simple number to collect a "number-style" so we can then route all subsequent numbers that match it through a "fast-path" serializer for that particular number style.

## Minified and prettified output

`prettify`, `indentSize` (3 by default) and `indentChar` (a space by default) are template parameters.

| Piece | Minified | Prettified |
| --- | --- | --- |
| Member header | `"key":` packed store | `"key": ` packed store |
| Separator | one `,` byte, packed in with the next key | `indent_table<",\n">` blit |
| Open / close | one `{` / `}` byte | `"{\n"` + indent, `"\n"` + indent, then `}` |
| Size estimate per member | `key + 3` | `key + 4`, plus `2 + indent` per separator |

`indent_table` holds the newline and up to 8 levels of indentation, built at compile time and written 8 bytes at a time. Deeper levels use `jsonifierMemset`.

Prettifying existing JSON text is separate code, which uses the stage-1 index from [*Two Stages, On Demand*](https://github.com/nihilai-collective/jsonifier/blob/main/Two-Stages.md) [3].

## Performance results

Across eleven builds, Jsonifier was fastest in 578 of 605 write tests with freshly allocated strings, tied 14 and lost 13. With the output string reused, it was fastest in 585, tied 8 and lost 12. On the five AVX2 and NEON builds, that was 258 of 275 freshly allocated and 261 reused. Linux / Clang and Linux / GCC won all 55 tests in both runs.

Each build runs 55 write tests: five single-value tests, twelve corpus documents in minified and prettified form, "Small" copies of the same documents (at most 5 KiB minified) in both forms, and the Minify and Prettify tests, which reformat existing JSON text.

These results come from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [4] sweep of January 1, 2027, with Jsonifier [951e1d3](https://github.com/nihilai-collective/jsonifier/commit/951e1d3) [5], Glaze [5f35c55](https://github.com/stephenberry/glaze/commit/5f35c55c) [6], simdjson [e148475](https://github.com/simdjson/simdjson/commit/e14847559) [7] and BenchmarkSuite [55f39cf](https://github.com/nihilai-collective/benchmarksuite/commit/55f39cf) [8] on every build. `simdjson (reflection)` is simdjson 5's C++26 `to_json`, which only runs on GCC, because it needs P2996 reflection.

### Method

**Hardware and builds.**

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | Intel Core i9-14900KF | Linux 7.0.0-56 | AVX2 | AVX2 / SSE4.1 | haswell |
| Linux / GCC 16.2 | Intel Core i9-14900KF | Linux 7.0.0-56 | AVX2 | AVX2 / SSE4.1 | haswell |
| macOS / Clang 23.1 | Apple M1 (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| macOS / GCC 16.2 | Apple M1 (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| Windows / MSVC 19.52 | Intel Core i9-14900KF | Windows 10.0.26300 | AVX2 | AVX2 / SSE4.1 | haswell |

**What is timed.** We wanted to test for both new and reused strings, because we wanted to ensure that we were as performant as possible in as many reasonably realistic contexts as there are. The same goes for the small copies of each document. With new ("freshly allocated") strings, the time includes allocating and freeing the memory. Reused strings are cleared off the clock and keep their capacity, so that only the serializing is timed. The CPU caches are cleared once, before each library runs a test, and not between iterations.

**Throughput.** MiB/s counts the bytes that each library wrote. Libraries can format floats differently, so their output sizes can differ for the same data.

**Sampling.** A number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie.

**Limits.** Epochs start at 100 iterations, and stop at 5 seconds or 100,000 iterations. A result converges with an RSE below 5% and a mean shift below 2.5%. A tie is p ≥ 0.05, two-sided. Results that did not converge still count, and are marked n/c.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 39 | 11 | 5 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 55 | 0 | 0 |
| **Total** | **275** | **258** | **11** | **6** |

Every table is in MiB/s. Lead is Jsonifier's throughput divided by the fastest other library's, so a value under 1 is a loss.

### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 557 | 89 (n/c) | 6.26× |
| Double | 323 | 185 | 1.75× |
| Int64 | 336 | 90 | 3.73× |
| String | 863 (n/c) | 745 (n/c) | 1.16× |
| Uint64 | 349 | 82 | 4.26× |
| Apache Builds (minified) | 12,449 | 4,388 | 2.84× |
| Apache Builds (prettified) | 11,114 | 4,722 | 2.35× |
| Canada (minified) | 1,286 | 856 | 1.50× |
| Canada (prettified) | 2,707 | 1,464 | 1.85× |
| CitmCatalog (minified) | 9,458 | 4,233 | 2.23× |
| CitmCatalog (prettified) | 4,069 | 1,904 | 2.14× |
| Discord (minified) | 10,991 | 4,168 | 2.64× |
| Discord (prettified) | 10,909 | 4,150 | 2.63× |
| Github Events (minified) | 11,071 | 5,320 | 2.08× |
| Github Events (prettified) | 9,643 | 3,264 | 2.95× |
| Google Maps Response (minified) | 9,482 | 3,505 | 2.71× |
| Google Maps Response (prettified) | 12,458 | 5,020 | 2.48× |
| Instruments (minified) | 13,908 | 4,158 | 3.34× |
| Instruments (prettified) | 13,689 | 3,949 | 3.47× |
| Marine IK (minified) | 1,499 | 582 | 2.57× |
| Marine IK (prettified) | 3,355 | 1,255 | 2.67× |
| Mesh (minified) | 1,413 | 844 | 1.67× |
| Mesh (prettified) | 2,033 | 1,391 | 1.46× |
| Semantic Scholar (minified) | 3,901 | 1,529 | 2.55× |
| Semantic Scholar (prettified) | 2,512 | 1,595 | 1.57× |
| Twitter (minified) | 14,767 | 4,768 | 3.10× |
| Twitter (prettified) | 7,145 | 1,738 | 4.11× |
| Update Center (minified) | 3,582 | 1,674 | 2.14× |
| Update Center (prettified) | 3,637 | 2,004 | 1.82× |
| Apache Builds Small (minified) | 9,745 | 3,638 | 2.68× |
| Apache Builds Small (prettified) | 9,629 | 4,020 | 2.40× |
| Canada Small (minified) | 1,728 | 1,161 | 1.49× |
| Canada Small (prettified) | 4,103 | 3,011 | 1.36× |
| CitmCatalog Small (minified) | 7,923 | 3,410 | 2.32× |
| CitmCatalog Small (prettified) | 7,811 | 4,387 | 1.78× |
| Discord Small (minified) | 9,441 | 3,747 | 2.52× |
| Discord Small (prettified) | 7,459 | 3,719 | 2.01× |
| Github Events Small (minified) | 9,518 | 4,029 | 2.36× |
| Github Events Small (prettified) | 9,134 | 3,655 | 2.50× |
| Google Maps Response Small (minified) | 9,317 | 3,503 | 2.66× |
| Google Maps Response Small (prettified) | 11,972 | 4,641 | 2.58× |
| Instruments Small (minified) | 12,680 | 3,955 | 3.21× |
| Instruments Small (prettified) | 10,367 | 3,012 | 3.44× |
| Marine IK Small (minified) | 2,548 | 939 | 2.71× |
| Marine IK Small (prettified) | 7,156 | 2,984 | 2.40× |
| Mesh Small (minified) | 1,762 | 959 | 1.84× |
| Mesh Small (prettified) | 2,861 | 1,631 | 1.75× |
| Semantic Scholar Small (minified) | 12,916 | 5,023 | 2.57× |
| Semantic Scholar Small (prettified) | 8,860 | 4,952 | 1.79× |
| Twitter Small (minified) | 10,214 | 4,781 | 2.14× |
| Twitter Small (prettified) | 6,869 | 3,579 (n/c) | 1.92× |
| Update Center Small (minified) | 11,169 | 5,191 | 2.15× |
| Update Center Small (prettified) | 10,043 | 5,344 | 1.88× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,274 | 1,861 | 10,582 | 1.16× |
| Prettify | 2,410 | 2,726 | 1,517 (n/c) | 0.88× |

### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,625 | 34 | 77.28× |
| Double | 478 | 91 | 5.26× |
| Int64 | 895 | 44 | 20.39× |
| String | 2,043 | 1,646 | 1.24× |
| Uint64 | 942 | 231 | 4.08× |
| Apache Builds (minified) | 18,686 | 5,397 | 3.46× |
| Apache Builds (prettified) | 18,933 | 5,483 | 3.45× |
| Canada (minified) | 1,766 | 975 | 1.81× |
| Canada (prettified) | 4,524 | 3,299 | 1.37× |
| CitmCatalog (minified) | 10,742 | 4,980 | 2.16× |
| CitmCatalog (prettified) | 12,934 | 5,292 | 2.44× |
| Discord (minified) | 15,292 | 5,074 | 3.01× |
| Discord (prettified) | 16,153 | 4,203 | 3.84× |
| Github Events (minified) | 16,915 | 4,993 | 3.39× |
| Github Events (prettified) | 16,641 | 4,594 | 3.62× |
| Google Maps Response (minified) | 11,462 | 3,668 | 3.12× |
| Google Maps Response (prettified) | 16,155 | 5,185 | 3.12× |
| Instruments (minified) | 16,297 | 4,621 | 3.53× |
| Instruments (prettified) | 18,576 | 4,903 | 3.79× |
| Marine IK (minified) | 1,981 | 638 | 3.10× |
| Marine IK (prettified) | 7,236 | 3,050 | 2.37× |
| Mesh (minified) | 1,958 | 950 | 2.06× |
| Mesh (prettified) | 3,325 | 1,696 | 1.96× |
| Semantic Scholar (minified) | 11,502 | 3,760 | 3.06× |
| Semantic Scholar (prettified) | 4,840 | 3,798 | 1.27× |
| Twitter (minified) | 20,591 | 6,277 | 3.28× |
| Twitter (prettified) | 10,208 | 4,647 | 2.20× |
| Update Center (minified) | 15,133 | 3,187 | 4.75× |
| Update Center (prettified) | 4,199 | 3,489 | 1.20× |
| Apache Builds Small (minified) | 9,875 | 3,407 | 2.90× |
| Apache Builds Small (prettified) | 8,175 | 3,680 | 2.22× |
| Canada Small (minified) | 1,743 | 961 | 1.81× |
| Canada Small (prettified) | 4,750 | 2,876 | 1.65× |
| CitmCatalog Small (minified) | 7,622 | 2,685 | 2.84× |
| CitmCatalog Small (prettified) | 10,329 | 3,403 | 3.04× |
| Discord Small (minified) | 7,992 | 3,110 | 2.57× |
| Discord Small (prettified) | 11,550 | 2,478 | 4.66× |
| Github Events Small (minified) | 9,620 | 3,644 | 2.64× |
| Github Events Small (prettified) | 10,441 | 3,529 | 2.96× |
| Google Maps Response Small (minified) | 11,172 | 3,719 | 3.00× |
| Google Maps Response Small (prettified) | 14,566 | 4,552 | 3.20× |
| Instruments Small (minified) | 12,693 | 2,312 | 5.49× |
| Instruments Small (prettified) | 12,603 | 2,716 | 4.64× |
| Marine IK Small (minified) | 2,643 | 840 | 3.15× |
| Marine IK Small (prettified) | 8,128 | 3,232 | 2.52× |
| Mesh Small (minified) | 1,867 | 821 | 2.27× |
| Mesh Small (prettified) | 3,145 | 1,467 | 2.14× |
| Semantic Scholar Small (minified) | 8,723 | 4,349 | 2.01× |
| Semantic Scholar Small (prettified) | 11,985 | 3,537 | 3.39× |
| Twitter Small (minified) | 9,416 | 4,259 | 2.21× |
| Twitter Small (prettified) | 10,512 | 3,231 | 3.25× |
| Update Center Small (minified) | 14,272 | 4,980 | 2.87× |
| Update Center Small (prettified) | 13,039 | 3,886 | 3.36× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,172 | 2,715 | 11,228 | 1.17× |
| Prettify | 4,491 | 3,563 | 2,556 | 1.26× |

### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,657 | 35 | 267 | 6.20× |
| Double | 486 | 90 | 425 | 1.14× |
| Int64 | 1,140 | 42 | 281 | 4.06× |
| String | 1,998 | 1,784 | 1,669 | 1.12× |
| Uint64 | 1,064 | 239 | 260 | 4.10× |
| Apache Builds (minified) | 22,218 | 7,830 | 16,494 | 1.35× |
| Apache Builds (prettified) | 22,140 | 7,249 | 617 | 3.05× |
| Canada (minified) | 1,798 | 1,481 | 1,614 | 1.11× |
| Canada (prettified) | 4,625 | 3,379 | 333 | 1.37× |
| CitmCatalog (minified) | 13,606 | 6,065 | 12,979 | 1.05× |
| CitmCatalog (prettified) | 15,366 | 5,842 | 597 | 2.63× |
| Discord (minified) | 15,463 | 6,056 | 13,488 | 1.15× |
| Discord (prettified) | 17,527 | 5,829 | 531 | 3.01× |
| Github Events (minified) | 15,318 | 7,247 | 13,646 | 1.12× |
| Github Events (prettified) | 15,227 | 4,936 | 668 | 3.09× |
| Google Maps Response (minified) | 13,808 | 4,419 | 11,309 | 1.22× |
| Google Maps Response (prettified) | 19,918 | 6,932 | 526 | 2.87× |
| Instruments (minified) | 18,100 | 5,623 | 17,964 | 1.01× |
| Instruments (prettified) | 18,864 | 5,630 | 472 | 3.35× |
| Marine IK (minified) | 2,081 | 967 | 1,406 | 1.48× |
| Marine IK (prettified) | 7,831 | 3,070 | 310 | 2.55× |
| Mesh (minified) | 1,973 | 1,521 | 1,911 | 1.03× |
| Mesh (prettified) | 3,324 | 2,225 | 360 | 1.49× |
| Semantic Scholar (minified) | 11,414 | 4,227 | 3,144 | 2.70× |
| Semantic Scholar (prettified) | 5,290 | 4,016 | 310 | 1.32× |
| Twitter (minified) | 20,030 | 7,675 | 13,878 | 1.44× |
| Twitter (prettified) | 10,925 | 5,156 | 542 | 2.12× |
| Update Center (minified) | 15,974 | 3,447 | 10,148 | 1.57× |
| Update Center (prettified) | 4,572 | 3,683 | 487 | 1.24× |
| Apache Builds Small (minified) | 11,714 | 4,172 | 8,625 | 1.36× |
| Apache Builds Small (prettified) | 12,848 | 4,150 | 544 | 3.10× |
| Canada Small (minified) | 1,878 | 1,533 | 1,764 | 1.06× |
| Canada Small (prettified) | 4,425 | 3,528 | 465 | 1.25× |
| CitmCatalog Small (minified) | 8,646 | 3,294 | 7,865 | 1.10× |
| CitmCatalog Small (prettified) | 11,242 | 3,069 | 526 | 3.66× |
| Discord Small (minified) | 10,811 | 4,199 | 8,922 | 1.21× |
| Discord Small (prettified) | 11,815 | 3,480 | 520 | 3.39× |
| Github Events Small (minified) | 9,734 | 4,658 | 6,859 | 1.42× |
| Github Events Small (prettified) | 10,332 | 3,779 | 551 | 2.73× |
| Google Maps Response Small (minified) | 11,452 | 3,756 | 8,798 | 1.30× |
| Google Maps Response Small (prettified) | 17,065 | 5,564 | 516 | 3.07× |
| Instruments Small (minified) | 14,882 | 3,763 | 11,845 | 1.26× |
| Instruments Small (prettified) | 13,880 | 2,768 | 512 | 5.01× |
| Marine IK Small (minified) | 2,407 | 1,149 | 1,898 | 1.27× |
| Marine IK Small (prettified) | 8,171 | 3,240 | 539 | 2.52× |
| Mesh Small (minified) | 1,915 | 1,283 | 1,626 | 1.18× |
| Mesh Small (prettified) | 3,165 | 1,699 | 311 | 1.86× |
| Semantic Scholar Small (minified) | 13,545 | 5,131 | 10,901 | 1.24× |
| Semantic Scholar Small (prettified) | 11,654 | 4,283 | 568 | 2.72× |
| Twitter Small (minified) | 8,826 | 6,144 | 7,504 | 1.18× |
| Twitter Small (prettified) | 9,957 | 3,460 | 556 | 2.88× |
| Update Center Small (minified) | 16,649 | 6,160 | 14,141 | 1.18× |
| Update Center Small (prettified) | 15,190 | 4,177 | 717 | 3.64× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,002 | 2,616 | 11,155 | 1.17× |
| Prettify | 3,758 | 3,605 | 2,811 | 1.04× |

### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,195 | 46 (n/c) | 155 (n/c) | 7.71× |
| Double | 308 | 110 (n/c) | 262 | 1.18× |
| Int64 | 737 | 40 | 146 (n/c) | 5.03× |
| String | 802 (n/c) | 441 (n/c) | 622 | 1.29× |
| Uint64 | 774 | 40 (n/c) | 134 (n/c) | 5.77× |
| Apache Builds (minified) | 12,362 | 3,515 (n/c) | 9,836 | 1.26× |
| Apache Builds (prettified) | 11,934 | 3,740 | 295 | 3.19× |
| Canada (minified) | 1,608 | 1,358 | 1,469 (n/c) | 1.09× |
| Canada (prettified) | 3,574 (n/c) | 2,358 | 260 (n/c) | 1.52× |
| CitmCatalog (minified) | 7,379 | 1,488 | 8,616 | 0.86× |
| CitmCatalog (prettified) | 13,366 | 3,323 | 238 (n/c) | 4.02× |
| Discord (minified) | 10,169 | 2,086 | 8,697 (n/c) | 1.17× |
| Discord (prettified) | 13,210 | 2,202 | 354 | 6.00× |
| Github Events (minified) | 13,200 (n/c) | 3,111 | 10,278 | 1.28× |
| Github Events (prettified) | 11,578 (n/c) | 2,722 | 324 | 4.25× |
| Google Maps Response (minified) | 9,958 | 1,633 | 9,489 | 1.05× |
| Google Maps Response (prettified) | 14,854 (n/c) | 3,263 | 316 | 4.55× |
| Instruments (minified) | 10,277 (n/c) | 1,341 (n/c) | 12,649 | 0.81× |
| Instruments (prettified) | 13,219 | 2,040 | 207 (n/c) | 6.48× |
| Marine IK (minified) | 1,059 | 534 | 762 | 1.39× |
| Marine IK (prettified) | 4,486 | 1,864 | 232 (n/c) | 2.41× |
| Mesh (minified) | 1,026 | 747 | 1,336 (n/c) | 0.77× |
| Mesh (prettified) | 2,225 | 1,149 | 191 (n/c) | 1.94× |
| Semantic Scholar (minified) | 4,170 | 2,508 (n/c) | 4,889 | 0.85× |
| Semantic Scholar (prettified) | 2,845 (n/c) | 2,776 (n/c) | 270 (n/c) | 1.02× |
| Twitter (minified) | 12,565 | 3,004 | 9,802 | 1.28× |
| Twitter (prettified) | 7,871 | 3,533 | 375 | 2.23× |
| Update Center (minified) | 9,147 | 1,865 | 7,593 (n/c) | 1.20× |
| Update Center (prettified) | 2,562 (n/c) | 2,481 | 291 | 1.03× |
| Apache Builds Small (minified) | 6,311 | 2,390 (n/c) | 6,421 | 0.98× |
| Apache Builds Small (prettified) | 9,672 (n/c) | 3,401 | 289 (n/c) | 2.84× |
| Canada Small (minified) | 1,368 | 1,313 | 1,658 | 0.82× |
| Canada Small (prettified) | 4,697 | 2,369 | 306 | 1.98× |
| CitmCatalog Small (minified) | 7,371 (n/c) | 1,427 | 7,446 (n/c) | 0.99× |
| CitmCatalog Small (prettified) | 12,109 (n/c) | 2,331 | 362 | 5.20× |
| Discord Small (minified) | 10,737 | 2,221 | 8,016 | 1.34× |
| Discord Small (prettified) | 12,246 (n/c) | 2,234 | 305 | 5.48× |
| Github Events Small (minified) | 9,304 | 2,655 | 9,368 (n/c) | 0.99× |
| Github Events Small (prettified) | 10,800 (n/c) | 2,454 | 359 | 4.40× |
| Google Maps Response Small (minified) | 9,223 | 1,546 | 8,254 | 1.12× |
| Google Maps Response Small (prettified) | 13,485 | 3,520 | 363 (n/c) | 3.83× |
| Instruments Small (minified) | 10,850 (n/c) | 1,385 | 11,087 (n/c) | 0.98× |
| Instruments Small (prettified) | 5,660 (n/c) | 1,722 | 290 (n/c) | 3.29× |
| Marine IK Small (minified) | 1,882 | 780 | 1,190 | 1.58× |
| Marine IK Small (prettified) | 6,986 | 2,463 | 336 | 2.84× |
| Mesh Small (minified) | 1,458 | 906 | 1,551 | 0.94× |
| Mesh Small (prettified) | 2,412 (n/c) | 1,194 | 218 | 2.02× |
| Semantic Scholar Small (minified) | 3,719 (n/c) | 2,921 | 9,061 | 0.41× |
| Semantic Scholar Small (prettified) | 13,162 | 3,171 (n/c) | 372 (n/c) | 4.15× |
| Twitter Small (minified) | 10,639 (n/c) | 2,545 | 9,028 | 1.18× |
| Twitter Small (prettified) | 12,073 | 2,653 (n/c) | 381 | 4.55× |
| Update Center Small (minified) | 12,660 (n/c) | 4,176 | 12,027 (n/c) | 1.05× |
| Update Center Small (prettified) | 8,794 | 1,543 | 405 | 5.70× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,983 | 1,258 | 6,224 | 1.12× |
| Prettify | 2,482 | 1,787 (n/c) | 1,455 (n/c) | 1.39× |

### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,724 | 43 (n/c) | 39.82× |
| Double | 240 | 92 (n/c) | 2.61× |
| Int64 | 595 | 44 | 13.67× |
| String | 789 | 427 (n/c) | 1.85× |
| Uint64 | 580 | 39 (n/c) | 14.70× |
| Apache Builds (minified) | 10,380 | 2,562 | 4.05× |
| Apache Builds (prettified) | 9,983 (n/c) | 1,854 | 5.39× |
| Canada (minified) | 1,403 | 1,246 | 1.13× |
| Canada (prettified) | 2,415 (n/c) | 1,904 (n/c) | 1.27× |
| CitmCatalog (minified) | 7,112 | 1,876 | 3.79× |
| CitmCatalog (prettified) | 10,037 | 3,464 | 2.90× |
| Discord (minified) | 8,751 (n/c) | 2,708 | 3.23× |
| Discord (prettified) | 8,647 (n/c) | 2,158 (n/c) | 4.01× |
| Github Events (minified) | 10,988 | 3,322 (n/c) | 3.31× |
| Github Events (prettified) | 9,849 | 2,790 | 3.53× |
| Google Maps Response (minified) | 7,675 | 1,902 | 4.04× |
| Google Maps Response (prettified) | 9,829 | 3,247 | 3.03× |
| Instruments (minified) | 8,283 | 1,596 | 5.19× |
| Instruments (prettified) | 11,237 (n/c) | 2,177 | 5.16× |
| Marine IK (minified) | 879 (n/c) | 493 (n/c) | 1.79× |
| Marine IK (prettified) | 4,762 (n/c) | 1,948 (n/c) | 2.44× |
| Mesh (minified) | 1,399 (n/c) | 898 (n/c) | 1.56× |
| Mesh (prettified) | 2,471 | 1,369 | 1.81× |
| Semantic Scholar (minified) | 5,346 | 2,107 (n/c) | 2.54× |
| Semantic Scholar (prettified) | 2,800 (n/c) | 2,599 (n/c) | 1.08× |
| Twitter (minified) | 12,512 | 4,021 | 3.11× |
| Twitter (prettified) | 7,504 | 3,501 | 2.14× |
| Update Center (minified) | 9,566 | 2,341 | 4.09× |
| Update Center (prettified) | 3,219 | 2,645 | 1.22× |
| Apache Builds Small (minified) | 7,109 | 2,632 | 2.70× |
| Apache Builds Small (prettified) | 8,160 | 2,792 | 2.92× |
| Canada Small (minified) | 1,586 | 1,378 | 1.15× |
| Canada Small (prettified) | 4,640 | 2,681 | 1.73× |
| CitmCatalog Small (minified) | 5,893 (n/c) | 1,413 | 4.17× |
| CitmCatalog Small (prettified) | 10,253 | 2,080 | 4.93× |
| Discord Small (minified) | 9,337 | 2,577 | 3.62× |
| Discord Small (prettified) | 10,479 | 2,587 | 4.05× |
| Github Events Small (minified) | 8,490 | 2,958 | 2.87× |
| Github Events Small (prettified) | 9,371 | 2,481 | 3.78× |
| Google Maps Response Small (minified) | 7,422 | 1,928 | 3.85× |
| Google Maps Response Small (prettified) | 11,716 | 3,084 | 3.80× |
| Instruments Small (minified) | 8,735 | 1,851 | 4.72× |
| Instruments Small (prettified) | 11,388 | 2,726 | 4.18× |
| Marine IK Small (minified) | 1,901 (n/c) | 778 | 2.44× |
| Marine IK Small (prettified) | 6,753 | 2,686 | 2.51× |
| Mesh Small (minified) | 1,295 | 868 | 1.49× |
| Mesh Small (prettified) | 2,681 | 1,179 (n/c) | 2.27× |
| Semantic Scholar Small (minified) | 9,189 | 3,170 (n/c) | 2.90× |
| Semantic Scholar Small (prettified) | 9,326 | 3,406 | 2.74× |
| Twitter Small (minified) | 8,571 | 3,272 | 2.62× |
| Twitter Small (prettified) | 10,422 | 2,783 | 3.75× |
| Update Center Small (minified) | 11,905 | 3,822 | 3.11× |
| Update Center Small (prettified) | 12,168 | 3,715 | 3.28× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,969 | 1,387 | 6,066 | 1.15× |
| Prettify | 2,762 | 2,075 | 1,503 | 1.33× |

### Reused output strings

With the string's capacity kept across iterations, Jsonifier is fastest in 261 of the 275 write tests, ties 7 and loses 7. The losses and ties are listed in *Losses and ties* below.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 42 | 7 | 6 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 55 | 0 | 0 |
| **Total** | **275** | **261** | **7** | **7** |

#### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,344 | 385 | 6.09× |
| Double | 877 | 540 | 1.62× |
| Int64 | 661 | 335 | 1.97× |
| String | 4,361 | 2,279 | 1.91× |
| Uint64 | 720 | 350 | 2.06× |
| Apache Builds (minified) | 13,178 | 5,003 | 2.63× |
| Apache Builds (prettified) | 11,569 | 5,235 | 2.21× |
| Canada (minified) | 1,603 | 1,155 | 1.39× |
| Canada (prettified) | 4,284 | 3,163 | 1.35× |
| CitmCatalog (minified) | 9,682 | 4,630 | 2.09× |
| CitmCatalog (prettified) | 11,626 | 7,341 | 1.58× |
| Discord (minified) | 11,391 | 4,685 | 2.43× |
| Discord (prettified) | 11,613 | 4,774 | 2.43× |
| Github Events (minified) | 11,824 | 6,250 | 1.89× |
| Github Events (prettified) | 10,173 | 3,854 | 2.64× |
| Google Maps Response (minified) | 10,806 | 3,838 | 2.82× |
| Google Maps Response (prettified) | 14,029 | 6,182 | 2.27× |
| Instruments (minified) | 14,218 | 4,836 | 2.94× |
| Instruments (prettified) | 13,980 | 4,577 | 3.05× |
| Marine IK (minified) | 1,924 | 714 | 2.69× |
| Marine IK (prettified) | 6,590 | 3,277 | 2.01× |
| Mesh (minified) | 1,762 | 1,132 | 1.56× |
| Mesh (prettified) | 2,824 | 1,950 | 1.45× |
| Semantic Scholar (minified) | 8,951 | 4,662 | 1.92× |
| Semantic Scholar (prettified) | 7,503 | 4,628 | 1.62× |
| Twitter (minified) | 15,093 | 5,695 | 2.65× |
| Twitter (prettified) | 7,301 | 3,270 | 2.23× |
| Update Center (minified) | 10,500 | 3,494 | 3.00× |
| Update Center (prettified) | 3,466 | 3,852 | 0.90× |
| Apache Builds Small (minified) | 11,238 | 4,348 | 2.58× |
| Apache Builds Small (prettified) | 11,085 | 4,724 | 2.35× |
| Canada Small (minified) | 1,755 | 1,266 | 1.39× |
| Canada Small (prettified) | 4,352 | 3,338 | 1.30× |
| CitmCatalog Small (minified) | 9,190 | 4,332 | 2.12× |
| CitmCatalog Small (prettified) | 8,554 | 5,391 | 1.59× |
| Discord Small (minified) | 10,535 | 4,781 | 2.20× |
| Discord Small (prettified) | 7,868 | 3,138 | 2.51× |
| Github Events Small (minified) | 12,090 | 5,703 | 2.12× |
| Github Events Small (prettified) | 10,735 | 4,889 | 2.20× |
| Google Maps Response Small (minified) | 9,968 | 4,150 | 2.40× |
| Google Maps Response Small (prettified) | 13,942 | 5,830 | 2.39× |
| Instruments Small (minified) | 14,842 | 3,428 | 4.33× |
| Instruments Small (prettified) | 11,210 | 3,238 (n/c) | 3.46× |
| Marine IK Small (minified) | 2,819 | 1,031 | 2.73× |
| Marine IK Small (prettified) | 7,480 | 3,614 | 2.07× |
| Mesh Small (minified) | 1,859 | 995 | 1.87× |
| Mesh Small (prettified) | 3,029 | 1,854 | 1.63× |
| Semantic Scholar Small (minified) | 15,704 | 6,239 | 2.52× |
| Semantic Scholar Small (prettified) | 11,683 | 6,206 | 1.88× |
| Twitter Small (minified) | 12,294 | 5,832 | 2.11× |
| Twitter Small (prettified) | 7,912 | 4,644 | 1.70× |
| Update Center Small (minified) | 17,273 | 7,800 | 2.21× |
| Update Center Small (prettified) | 13,211 | 6,782 | 1.95× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,534 | 1,863 | 10,966 | 1.14× |
| Prettify | 3,962 | 2,770 | 1,486 | 1.43× |

#### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 5,874 | 568 | 10.34× |
| Double | 984 | 793 | 1.24× |
| Int64 | 1,228 | 504 | 2.44× |
| String | 5,430 | 2,862 | 1.90× |
| Uint64 | 1,327 | 509 | 2.61× |
| Apache Builds (minified) | 18,677 | 6,186 | 3.02× |
| Apache Builds (prettified) | 19,299 | 6,027 | 3.20× |
| Canada (minified) | 1,781 | 1,023 | 1.74× |
| Canada (prettified) | 4,628 | 3,902 | 1.19× |
| CitmCatalog (minified) | 10,787 | 5,813 | 1.86× |
| CitmCatalog (prettified) | 14,446 | 7,085 | 2.04× |
| Discord (minified) | 15,683 | 5,685 | 2.76× |
| Discord (prettified) | 16,103 | 4,489 | 3.59× |
| Github Events (minified) | 17,195 | 6,158 | 2.79× |
| Github Events (prettified) | 16,391 | 5,399 | 3.04× |
| Google Maps Response (minified) | 12,874 | 4,308 | 2.99× |
| Google Maps Response (prettified) | 16,953 | 5,809 | 2.92× |
| Instruments (minified) | 16,571 | 5,063 | 3.27× |
| Instruments (prettified) | 18,624 | 5,380 | 3.46× |
| Marine IK (minified) | 1,989 | 658 | 3.02× |
| Marine IK (prettified) | 7,373 | 4,077 | 1.81× |
| Mesh (minified) | 1,956 | 982 | 1.99× |
| Mesh (prettified) | 3,342 | 1,786 | 1.87× |
| Semantic Scholar (minified) | 11,510 | 5,435 | 2.12× |
| Semantic Scholar (prettified) | 10,277 | 5,307 | 1.94× |
| Twitter (minified) | 20,840 | 6,972 | 2.99× |
| Twitter (prettified) | 10,258 | 5,768 | 1.78× |
| Update Center (minified) | 15,254 | 3,821 | 3.99× |
| Update Center (prettified) | 4,208 | 4,040 | 1.04× |
| Apache Builds Small (minified) | 11,764 | 3,668 | 3.21× |
| Apache Builds Small (prettified) | 13,262 | 3,953 | 3.36× |
| Canada Small (minified) | 1,808 | 1,025 | 1.76× |
| Canada Small (prettified) | 5,098 | 3,635 | 1.40× |
| CitmCatalog Small (minified) | 8,505 | 3,078 | 2.76× |
| CitmCatalog Small (prettified) | 10,720 | 3,886 | 2.76× |
| Discord Small (minified) | 11,634 | 3,476 | 3.35× |
| Discord Small (prettified) | 12,130 | 2,650 | 4.58× |
| Github Events Small (minified) | 11,993 | 3,982 | 3.01× |
| Github Events Small (prettified) | 11,884 | 4,429 | 2.68× |
| Google Maps Response Small (minified) | 11,898 | 4,197 | 2.83× |
| Google Maps Response Small (prettified) | 17,246 | 5,592 | 3.08× |
| Instruments Small (minified) | 13,768 | 2,602 | 5.29× |
| Instruments Small (prettified) | 15,563 | 2,882 | 5.40× |
| Marine IK Small (minified) | 2,908 | 861 | 3.38× |
| Marine IK Small (prettified) | 8,392 | 3,889 | 2.16× |
| Mesh Small (minified) | 1,932 | 835 | 2.31× |
| Mesh Small (prettified) | 3,380 | 1,616 | 2.09× |
| Semantic Scholar Small (minified) | 13,468 | 5,184 | 2.60× |
| Semantic Scholar Small (prettified) | 13,005 | 4,340 | 3.00× |
| Twitter Small (minified) | 11,067 | 4,274 | 2.59× |
| Twitter Small (prettified) | 11,790 | 3,376 | 3.49× |
| Update Center Small (minified) | 17,316 | 6,349 | 2.73× |
| Update Center Small (prettified) | 16,559 | 5,504 | 3.01× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,072 | 2,695 | 11,151 | 1.17× |
| Prettify | 4,454 | 3,562 | 2,555 | 1.25× |

#### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,312 | 904 | 1,586 | 1.46× |
| Double | 1,042 | 814 | 745 | 1.28× |
| Int64 | 1,712 | 777 | 1,306 | 1.31× |
| String | 5,429 | 3,610 | 4,195 | 1.29× |
| Uint64 | 1,964 | 796 | 1,429 | 1.37× |
| Apache Builds (minified) | 22,849 | 9,402 | 16,967 | 1.35× |
| Apache Builds (prettified) | 22,831 | 8,321 | 619 | 2.74× |
| Canada (minified) | 1,803 | 1,559 | 1,604 | 1.12× |
| Canada (prettified) | 4,659 | 4,005 | 445 | 1.16× |
| CitmCatalog (minified) | 13,676 | 7,250 | 12,878 | 1.06× |
| CitmCatalog (prettified) | 17,190 | 7,849 | 585 | 2.19× |
| Discord (minified) | 15,838 | 6,980 | 13,924 | 1.14× |
| Discord (prettified) | 17,730 | 6,918 | 532 | 2.56× |
| Github Events (minified) | 15,723 | 8,847 | 13,693 | 1.15× |
| Github Events (prettified) | 15,310 | 5,594 | 676 | 2.74× |
| Google Maps Response (minified) | 15,668 | 5,125 | 12,474 | 1.26× |
| Google Maps Response (prettified) | 20,588 | 7,779 | 525 | 2.65× |
| Instruments (minified) | 17,762 | 6,585 | 17,339 | 1.02× |
| Instruments (prettified) | 19,117 | 6,446 | 472 | 2.97× |
| Marine IK (minified) | 2,071 | 1,021 | 1,399 | 1.48× |
| Marine IK (prettified) | 7,952 | 4,125 | 430 | 1.93× |
| Mesh (minified) | 1,972 | 1,591 | 1,917 | 1.03× |
| Mesh (prettified) | 3,358 | 2,346 | 356 | 1.43× |
| Semantic Scholar (minified) | 11,615 | 6,431 | 8,811 | 1.32× |
| Semantic Scholar (prettified) | 10,250 | 5,845 | 448 | 1.75× |
| Twitter (minified) | 19,855 | 9,069 | 13,837 | 1.43× |
| Twitter (prettified) | 10,920 | 6,601 | 546 | 1.65× |
| Update Center (minified) | 16,036 | 4,333 | 10,028 | 1.60× |
| Update Center (prettified) | 4,589 | 4,406 | 490 | 1.04× |
| Apache Builds Small (minified) | 12,950 | 5,174 | 9,573 | 1.35× |
| Apache Builds Small (prettified) | 14,880 | 4,800 | 544 | 3.10× |
| Canada Small (minified) | 1,914 | 1,755 | 1,850 | 1.03× |
| Canada Small (prettified) | 4,608 | 3,870 | 461 | 1.19× |
| CitmCatalog Small (minified) | 9,956 | 4,085 | 8,561 | 1.16× |
| CitmCatalog Small (prettified) | 12,298 | 3,506 | 524 | 3.51× |
| Discord Small (minified) | 11,986 | 4,903 | 9,661 | 1.24× |
| Discord Small (prettified) | 12,623 | 3,545 | 513 | 3.56× |
| Github Events Small (minified) | 11,861 | 5,014 | 8,412 | 1.41× |
| Github Events Small (prettified) | 11,561 | 4,754 | 549 | 2.43× |
| Google Maps Response Small (minified) | 12,938 | 4,026 | 10,801 | 1.20× |
| Google Maps Response Small (prettified) | 19,822 | 7,363 | 513 | 2.69× |
| Instruments Small (minified) | 17,004 | 4,656 | 13,404 | 1.27× |
| Instruments Small (prettified) | 16,681 | 3,623 | 515 | 4.60× |
| Marine IK Small (minified) | 2,596 | 1,262 | 1,962 | 1.32× |
| Marine IK Small (prettified) | 8,315 | 3,898 | 521 | 2.13× |
| Mesh Small (minified) | 2,020 | 1,296 | 1,662 | 1.22× |
| Mesh Small (prettified) | 3,451 | 1,920 | 312 | 1.80× |
| Semantic Scholar Small (minified) | 15,510 | 7,448 | 12,298 | 1.26× |
| Semantic Scholar Small (prettified) | 13,977 | 5,151 | 544 | 2.71× |
| Twitter Small (minified) | 10,677 | 6,797 | 8,400 | 1.27× |
| Twitter Small (prettified) | 10,883 | 4,341 | 555 | 2.51× |
| Update Center Small (minified) | 19,439 | 8,699 | 16,104 | 1.21× |
| Update Center Small (prettified) | 17,307 | 6,952 | 719 | 2.49× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,246 | 2,594 | 11,057 | 1.20× |
| Prettify | 3,748 | 3,591 | 2,789 | 1.04× |

#### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,691 | 181 | 813 (n/c) | 2.08× |
| Double | 789 | 258 (n/c) | 515 | 1.53× |
| Int64 | 1,016 | 119 (n/c) | 857 (n/c) | 1.19× |
| String | 2,599 (n/c) | 1,249 | 2,541 | 1.02× |
| Uint64 | 1,372 | 143 (n/c) | 859 | 1.60× |
| Apache Builds (minified) | 12,738 | 5,275 (n/c) | 8,665 | 1.47× |
| Apache Builds (prettified) | 11,955 (n/c) | 3,740 | 314 | 3.20× |
| Canada (minified) | 1,581 | 1,401 (n/c) | 1,229 | 1.13× |
| Canada (prettified) | 3,302 | 2,681 (n/c) | 287 (n/c) | 1.23× |
| CitmCatalog (minified) | 8,346 | 1,539 | 9,111 | 0.92× |
| CitmCatalog (prettified) | 14,988 | 4,050 | 319 (n/c) | 3.70× |
| Discord (minified) | 10,582 | 2,257 | 9,121 | 1.16× |
| Discord (prettified) | 12,996 (n/c) | 2,001 | 312 | 6.49× |
| Github Events (minified) | 12,477 | 3,898 | 11,327 | 1.10× |
| Github Events (prettified) | 14,826 | 4,076 (n/c) | 353 | 3.64× |
| Google Maps Response (minified) | 11,283 (n/c) | 1,426 | 9,645 | 1.17× |
| Google Maps Response (prettified) | 15,744 | 4,122 | 329 | 3.82× |
| Instruments (minified) | 13,072 | 1,387 (n/c) | 9,180 | 1.42× |
| Instruments (prettified) | 15,082 | 2,149 | 278 (n/c) | 7.02× |
| Marine IK (minified) | 1,049 | 563 (n/c) | 851 | 1.23× |
| Marine IK (prettified) | 3,511 | 2,042 (n/c) | 251 | 1.72× |
| Mesh (minified) | 1,315 | 813 | 1,359 (n/c) | 0.97× |
| Mesh (prettified) | 2,247 (n/c) | 1,169 (n/c) | 222 (n/c) | 1.92× |
| Semantic Scholar (minified) | 4,165 (n/c) | 2,981 | 4,825 | 0.86× |
| Semantic Scholar (prettified) | 5,970 (n/c) | 3,123 | 295 (n/c) | 1.91× |
| Twitter (minified) | 13,110 (n/c) | 3,660 (n/c) | 11,090 | 1.18× |
| Twitter (prettified) | 8,814 | 3,665 | 393 | 2.40× |
| Update Center (minified) | 8,787 (n/c) | 2,808 | 7,157 | 1.23× |
| Update Center (prettified) | 3,423 | 3,239 | 340 (n/c) | 1.06× |
| Apache Builds Small (minified) | 6,342 (n/c) | 3,718 | 7,151 (n/c) | 0.89× |
| Apache Builds Small (prettified) | 11,717 | 3,589 (n/c) | 304 | 3.26× |
| Canada Small (minified) | 1,429 | 1,345 | 1,930 | 0.74× |
| Canada Small (prettified) | 4,182 | 2,878 | 300 | 1.45× |
| CitmCatalog Small (minified) | 8,063 (n/c) | 1,676 | 8,827 (n/c) | 0.91× |
| CitmCatalog Small (prettified) | 12,171 (n/c) | 2,575 | 347 (n/c) | 4.73× |
| Discord Small (minified) | 11,543 (n/c) | 2,580 | 8,452 | 1.37× |
| Discord Small (prettified) | 4,298 (n/c) | 1,894 | 182 | 2.27× |
| Github Events Small (minified) | 12,100 (n/c) | 3,484 (n/c) | 9,751 (n/c) | 1.24× |
| Github Events Small (prettified) | 12,502 (n/c) | 3,444 | 141 | 3.63× |
| Google Maps Response Small (minified) | 9,339 (n/c) | 1,734 | 8,360 (n/c) | 1.12× |
| Google Maps Response Small (prettified) | 15,981 (n/c) | 3,662 (n/c) | 360 | 4.36× |
| Instruments Small (minified) | 4,281 (n/c) | 1,801 | 11,644 (n/c) | 0.37× |
| Instruments Small (prettified) | 16,220 (n/c) | 1,931 | 293 | 8.40× |
| Marine IK Small (minified) | 1,877 (n/c) | 820 | 1,712 | 1.10× |
| Marine IK Small (prettified) | 7,011 | 2,822 | 341 | 2.48× |
| Mesh Small (minified) | 1,528 | 962 (n/c) | 1,644 (n/c) | 0.93× |
| Mesh Small (prettified) | 3,023 (n/c) | 1,368 | 232 | 2.21× |
| Semantic Scholar Small (minified) | 12,933 (n/c) | 1,718 | 12,105 (n/c) | 1.07× |
| Semantic Scholar Small (prettified) | 13,001 (n/c) | 3,414 | 395 | 3.81× |
| Twitter Small (minified) | 8,445 | 3,094 | 10,164 (n/c) | 0.83× |
| Twitter Small (prettified) | 13,543 (n/c) | 3,069 | 385 | 4.41× |
| Update Center Small (minified) | 13,721 (n/c) | 5,626 | 13,807 (n/c) | 0.99× |
| Update Center Small (prettified) | 5,567 | 3,623 | 409 | 1.54× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,442 | 1,405 | 6,013 (n/c) | 1.07× |
| Prettify | 2,460 | 1,899 | 1,524 (n/c) | 1.30× |

#### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,538 | 160 | 15.86× |
| Double | 763 | 162 (n/c) | 4.71× |
| Int64 | 584 | 149 | 3.92× |
| String | 1,970 | 1,036 (n/c) | 1.90× |
| Uint64 | 629 | 142 (n/c) | 4.42× |
| Apache Builds (minified) | 9,359 | 3,439 | 2.72× |
| Apache Builds (prettified) | 9,304 | 2,897 | 3.21× |
| Canada (minified) | 1,436 | 1,210 (n/c) | 1.19× |
| Canada (prettified) | 3,048 (n/c) | 2,396 | 1.27× |
| CitmCatalog (minified) | 5,457 (n/c) | 1,749 | 3.12× |
| CitmCatalog (prettified) | 11,540 | 3,862 | 2.99× |
| Discord (minified) | 9,839 | 3,199 | 3.08× |
| Discord (prettified) | 9,174 (n/c) | 2,165 | 4.24× |
| Github Events (minified) | 10,404 | 3,563 | 2.92× |
| Github Events (prettified) | 10,107 | 3,942 | 2.56× |
| Google Maps Response (minified) | 4,307 | 1,493 (n/c) | 2.89× |
| Google Maps Response (prettified) | 12,316 | 3,594 | 3.43× |
| Instruments (minified) | 8,587 (n/c) | 1,743 | 4.92× |
| Instruments (prettified) | 13,611 (n/c) | 2,460 | 5.53× |
| Marine IK (minified) | 993 | 518 | 1.92× |
| Marine IK (prettified) | 4,857 (n/c) | 2,130 (n/c) | 2.28× |
| Mesh (minified) | 1,438 | 827 (n/c) | 1.74× |
| Mesh (prettified) | 2,470 (n/c) | 1,291 | 1.91× |
| Semantic Scholar (minified) | 5,257 (n/c) | 2,898 (n/c) | 1.81× |
| Semantic Scholar (prettified) | 5,930 (n/c) | 3,236 (n/c) | 1.83× |
| Twitter (minified) | 12,992 (n/c) | 4,337 | 3.00× |
| Twitter (prettified) | 7,269 (n/c) | 3,961 | 1.84× |
| Update Center (minified) | 8,584 | 2,758 | 3.11× |
| Update Center (prettified) | 3,115 | 2,916 | 1.07× |
| Apache Builds Small (minified) | 8,357 | 3,485 | 2.40× |
| Apache Builds Small (prettified) | 9,333 | 3,004 | 3.11× |
| Canada Small (minified) | 1,637 | 1,510 | 1.08× |
| Canada Small (prettified) | 4,690 | 2,956 | 1.59× |
| CitmCatalog Small (minified) | 6,666 | 1,792 | 3.72× |
| CitmCatalog Small (prettified) | 11,264 | 2,504 | 4.50× |
| Discord Small (minified) | 10,439 | 3,482 | 3.00× |
| Discord Small (prettified) | 11,116 | 2,973 | 3.74× |
| Github Events Small (minified) | 10,910 | 4,129 | 2.64× |
| Github Events Small (prettified) | 11,633 | 3,688 | 3.15× |
| Google Maps Response Small (minified) | 8,002 | 2,218 | 3.61× |
| Google Maps Response Small (prettified) | 11,404 | 3,675 | 3.10× |
| Instruments Small (minified) | 9,923 | 2,208 | 4.49× |
| Instruments Small (prettified) | 12,198 | 2,942 | 4.15× |
| Marine IK Small (minified) | 2,049 (n/c) | 959 | 2.14× |
| Marine IK Small (prettified) | 6,948 | 2,761 (n/c) | 2.52× |
| Mesh Small (minified) | 1,319 (n/c) | 897 | 1.47× |
| Mesh Small (prettified) | 3,087 | 1,442 (n/c) | 2.14× |
| Semantic Scholar Small (minified) | 11,441 | 4,955 | 2.31× |
| Semantic Scholar Small (prettified) | 11,176 | 4,089 | 2.73× |
| Twitter Small (minified) | 10,659 | 3,878 | 2.75× |
| Twitter Small (prettified) | 11,795 | 3,453 (n/c) | 3.42× |
| Update Center Small (minified) | 14,238 | 6,099 | 2.33× |
| Update Center Small (prettified) | 12,559 | 4,768 (n/c) | 2.63× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,332 | 1,428 | 6,330 | 1.16× |
| Prettify | 2,723 | 2,011 | 1,472 | 1.35× |

### Losses and ties

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| Windows/MSVC | Fresh | Prettify | Loss | Glaze 2,726 | 2,410 | 0.88× |
| Windows/MSVC | Reused | Update Center (prettified) | Loss | Glaze 3,852 | 3,466 | 0.90× |
| macOS/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 8,616 | 7,379 | 0.86× |
| macOS/GCC | Fresh | Google Maps Response (minified) | Tie | Reflection writer 9,489 | 9,958 | 1.05× |
| macOS/GCC | Fresh | Instruments (minified) | Loss | Reflection writer 12,649 | 10,277 (n/c) | 0.81× |
| macOS/GCC | Fresh | Mesh (minified) | Loss | Reflection writer 1,336 (n/c) | 1,026 | 0.77× |
| macOS/GCC | Fresh | Semantic Scholar (minified) | Loss | Reflection writer 4,889 | 4,170 | 0.85× |
| macOS/GCC | Fresh | Semantic Scholar (prettified) | Tie | Glaze 2,776 (n/c) | 2,845 (n/c) | 1.02× |
| macOS/GCC | Fresh | Update Center (prettified) | Tie | Glaze 2,481 | 2,562 (n/c) | 1.03× |
| macOS/GCC | Fresh | Apache Builds Small (minified) | Tie | Reflection writer 6,421 | 6,311 | 0.98× |
| macOS/GCC | Fresh | Canada Small (minified) | Tie | Reflection writer 1,658 | 1,368 | 0.82× |
| macOS/GCC | Fresh | CitmCatalog Small (minified) | Tie | Reflection writer 7,446 (n/c) | 7,371 (n/c) | 0.99× |
| macOS/GCC | Fresh | Github Events Small (minified) | Tie | Reflection writer 9,368 (n/c) | 9,304 | 0.99× |
| macOS/GCC | Fresh | Instruments Small (minified) | Tie | Reflection writer 11,087 (n/c) | 10,850 (n/c) | 0.98× |
| macOS/GCC | Fresh | Mesh Small (minified) | Tie | Reflection writer 1,551 | 1,458 | 0.94× |
| macOS/GCC | Fresh | Semantic Scholar Small (minified) | Loss | Reflection writer 9,061 | 3,719 (n/c) | 0.41× |
| macOS/GCC | Fresh | Twitter Small (minified) | Tie | Reflection writer 9,028 | 10,639 (n/c) | 1.18× |
| macOS/GCC | Fresh | Update Center Small (minified) | Tie | Reflection writer 12,027 (n/c) | 12,660 (n/c) | 1.05× |
| macOS/GCC | Reused | String | Tie | Reflection writer 2,541 | 2,599 (n/c) | 1.02× |
| macOS/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 9,111 | 8,346 | 0.92× |
| macOS/GCC | Reused | Mesh (minified) | Tie | Reflection writer 1,359 (n/c) | 1,315 | 0.97× |
| macOS/GCC | Reused | Semantic Scholar (minified) | Loss | Reflection writer 4,825 | 4,165 (n/c) | 0.86× |
| macOS/GCC | Reused | Apache Builds Small (minified) | Loss | Reflection writer 7,151 (n/c) | 6,342 (n/c) | 0.89× |
| macOS/GCC | Reused | Canada Small (minified) | Loss | Reflection writer 1,930 | 1,429 | 0.74× |
| macOS/GCC | Reused | CitmCatalog Small (minified) | Tie | Reflection writer 8,827 (n/c) | 8,063 (n/c) | 0.91× |
| macOS/GCC | Reused | Google Maps Response Small (minified) | Tie | Reflection writer 8,360 (n/c) | 9,339 (n/c) | 1.12× |
| macOS/GCC | Reused | Instruments Small (minified) | Loss | Reflection writer 11,644 (n/c) | 4,281 (n/c) | 0.37× |
| macOS/GCC | Reused | Mesh Small (minified) | Tie | Reflection writer 1,644 (n/c) | 1,528 | 0.93× |
| macOS/GCC | Reused | Semantic Scholar Small (minified) | Tie | Reflection writer 12,105 (n/c) | 12,933 (n/c) | 1.07× |
| macOS/GCC | Reused | Twitter Small (minified) | Loss | Reflection writer 10,164 (n/c) | 8,445 | 0.83× |
| macOS/GCC | Reused | Update Center Small (minified) | Tie | Reflection writer 13,807 (n/c) | 13,721 (n/c) | 0.99× |

The Canada Small tie on macOS / GCC is with Glaze, for second place. We have not profiled why the reflection writer is ahead on macOS / GCC.

## AVX-512 builds

The same 55 write tests also ran on six AVX-512 builds.

Freshly allocated, Jsonifier was fastest in 320 of the 330 write tests, tied 3 and lost 7. Reused, it was fastest in 324, tied 1 and lost 5.

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| AMD Windows/MSVC | Fresh | Prettify | Loss | Glaze 2,928 | 2,446 | 0.84× |
| AMD Linux/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 10,208 | 10,146 | 0.99× |
| AMD Linux/GCC | Fresh | Update Center Small (minified) | Loss | Reflection writer 19,465 | 19,170 | 0.98× |
| AMD Linux/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 10,276 | 9,668 | 0.94× |
| Intel Windows/MSVC | Fresh | Prettify | Loss | Glaze 1,441 | 1,408 | 0.98× |
| Intel Windows/MSVC | Reused | Update Center (prettified) | Loss | Glaze 2,110 | 1,932 | 0.92× |
| Intel Linux/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 8,571 | 8,084 | 0.94× |
| Intel Linux/GCC | Fresh | Instruments (minified) | Loss | Reflection writer 13,001 | 12,703 | 0.98× |
| Intel Linux/GCC | Fresh | Mesh (minified) | Tie | Reflection writer 1,323 | 1,328 | 1.00× |
| Intel Linux/GCC | Fresh | Canada Small (minified) | Loss | Reflection writer 1,193 | 1,168 | 0.98× |
| Intel Linux/GCC | Fresh | CitmCatalog Small (minified) | Tie | Reflection writer 4,327 | 4,323 | 1.00× |
| Intel Linux/GCC | Fresh | Semantic Scholar Small (minified) | Tie | Reflection writer 5,927 | 5,944 | 1.00× |
| Intel Linux/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 8,581 | 8,113 | 0.95× |
| Intel Linux/GCC | Reused | Instruments (minified) | Loss | Reflection writer 13,750 | 12,810 | 0.93× |
| Intel Linux/GCC | Reused | Canada Small (minified) | Loss | Glaze 1,249 | 1,199 | 0.96× |
| Intel Linux/GCC | Reused | CitmCatalog Small (minified) | Tie | Reflection writer 5,370 | 5,360 | 1.00× |

### AVX-512 method

These ran on the `benchmarking-avx512-amd-main` and `benchmarking-avx512-intel-main` branches of Json-Performance, on the same dates and with the same commits, limits and method as above.

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1024-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Linux / GCC 16.2 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1024-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Windows / MSVC 19.52 | AMD EPYC 9V45 (cloud VM) | Windows 10.0.26100 | AVX-512 | AVX2 / SSE4.1 | icelake |
| Linux / Clang 24.0 | Intel Xeon 6975P-C (cloud VM) | Linux 7.0.0-1021-aws | AVX-512 | AVX2 / SSE4.1 | icelake |
| Linux / GCC 16.2 | Intel Xeon 6975P-C (cloud VM) | Linux 7.0.0-1021-aws | AVX-512 | AVX2 / SSE4.1 | icelake |
| Windows / MSVC 19.52 | Intel Xeon Platinum 8573C (cloud VM) | Windows 10.0.26100 | AVX-512 | AVX2 / SSE4.1 | icelake |

The runners are shared virtual machines. Only compare libraries within one build, since the machines differ between builds.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 53 | 0 | 2 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 49 | 3 | 3 |
| **Total** | **330** | **320** | **3** | **7** |

### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 428 | 23 (n/c) | 18.93× |
| Double | 239 | 47 (n/c) | 5.10× |
| Int64 | 263 | 23 (n/c) | 11.19× |
| String | 291 | 206 | 1.41× |
| Uint64 | 299 | 22 (n/c) | 13.32× |
| Apache Builds (minified) | 10,316 | 4,500 | 2.29× |
| Apache Builds (prettified) | 9,228 | 3,811 | 2.42× |
| Canada (minified) | 1,003 | 655 | 1.53× |
| Canada (prettified) | 2,157 | 937 | 2.30× |
| CitmCatalog (minified) | 7,765 | 2,940 | 2.64× |
| CitmCatalog (prettified) | 3,110 | 1,837 (n/c) | 1.69× |
| Discord (minified) | 10,069 | 2,854 | 3.53× |
| Discord (prettified) | 10,296 | 3,020 | 3.41× |
| Github Events (minified) | 10,371 | 4,545 | 2.28× |
| Github Events (prettified) | 9,005 | 4,286 | 2.10× |
| Google Maps Response (minified) | 8,653 | 2,654 | 3.26× |
| Google Maps Response (prettified) | 10,686 | 3,807 | 2.81× |
| Instruments (minified) | 14,368 | 2,918 | 4.92× |
| Instruments (prettified) | 12,860 | 3,358 | 3.83× |
| Marine IK (minified) | 1,121 (n/c) | 443 | 2.53× |
| Marine IK (prettified) | 2,104 | 971 | 2.17× |
| Mesh (minified) | 1,119 | 716 | 1.56× |
| Mesh (prettified) | 1,548 | 1,097 | 1.41× |
| Semantic Scholar (minified) | 2,342 (n/c) | 883 | 2.65× |
| Semantic Scholar (prettified) | 1,373 (n/c) | 973 (n/c) | 1.41× |
| Twitter (minified) | 11,955 | 4,660 | 2.57× |
| Twitter (prettified) | 5,336 | 2,558 | 2.09× |
| Update Center (minified) | 2,906 | 1,995 | 1.46× |
| Update Center (prettified) | 4,301 | 2,143 | 2.01× |
| Apache Builds Small (minified) | 9,035 | 3,235 | 2.79× |
| Apache Builds Small (prettified) | 8,483 | 3,251 | 2.61× |
| Canada Small (minified) | 1,383 | 877 | 1.58× |
| Canada Small (prettified) | 3,854 | 2,387 | 1.61× |
| CitmCatalog Small (minified) | 7,081 | 2,514 | 2.82× |
| CitmCatalog Small (prettified) | 7,182 | 3,595 | 2.00× |
| Discord Small (minified) | 7,562 | 2,821 | 2.68× |
| Discord Small (prettified) | 4,120 | 2,879 | 1.43× |
| Github Events Small (minified) | 9,170 | 3,259 | 2.81× |
| Github Events Small (prettified) | 8,213 | 3,224 | 2.55× |
| Google Maps Response Small (minified) | 8,452 | 2,620 | 3.23× |
| Google Maps Response Small (prettified) | 10,609 | 3,592 | 2.95× |
| Instruments Small (minified) | 12,666 | 2,722 | 4.65× |
| Instruments Small (prettified) | 9,653 | 3,150 | 3.06× |
| Marine IK Small (minified) | 2,114 | 735 | 2.88× |
| Marine IK Small (prettified) | 6,756 | 2,831 | 2.39× |
| Mesh Small (minified) | 1,437 | 687 | 2.09× |
| Mesh Small (prettified) | 1,523 | 1,299 | 1.17× |
| Semantic Scholar Small (minified) | 11,870 | 3,917 | 3.03× |
| Semantic Scholar Small (prettified) | 7,141 | 4,182 | 1.71× |
| Twitter Small (minified) | 7,006 | 3,968 | 1.77× |
| Twitter Small (prettified) | 6,445 | 3,430 | 1.88× |
| Update Center Small (minified) | 8,704 | 4,860 | 1.79× |
| Update Center Small (prettified) | 7,636 | 4,619 | 1.65× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 21,287 | 1,729 | 18,516 | 1.15× |
| Prettify | 2,446 | 2,928 | 1,682 | 0.84× |

### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,209 | 23 | 141.81× |
| Double | 425 (n/c) | 60 | 7.07× |
| Int64 | 779 | 28 | 28.23× |
| String | 1,374 | 1,096 | 1.25× |
| Uint64 | 788 | 198 | 3.98× |
| Apache Builds (minified) | 19,886 | 5,124 | 3.88× |
| Apache Builds (prettified) | 17,985 | 5,857 | 3.07× |
| Canada (minified) | 1,633 | 970 | 1.68× |
| Canada (prettified) | 4,507 | 3,123 | 1.44× |
| CitmCatalog (minified) | 9,351 | 3,588 | 2.61× |
| CitmCatalog (prettified) | 13,415 | 4,795 | 2.80× |
| Discord (minified) | 14,871 | 3,513 | 4.23× |
| Discord (prettified) | 17,545 | 3,223 | 5.44× |
| Github Events (minified) | 16,170 | 5,570 | 2.90× |
| Github Events (prettified) | 15,865 | 4,539 | 3.49× |
| Google Maps Response (minified) | 11,181 | 2,857 | 3.91× |
| Google Maps Response (prettified) | 16,210 | 4,902 | 3.31× |
| Instruments (minified) | 17,357 | 3,673 | 4.73× |
| Instruments (prettified) | 19,610 | 3,766 | 5.21× |
| Marine IK (minified) | 1,946 | 637 | 3.05× |
| Marine IK (prettified) | 7,994 | 3,063 (n/c) | 2.61× |
| Mesh (minified) | 1,780 | 926 | 1.92× |
| Mesh (prettified) | 3,153 | 1,724 | 1.83× |
| Semantic Scholar (minified) | 5,852 (n/c) | 2,794 | 2.09× |
| Semantic Scholar (prettified) | 3,742 | 3,159 | 1.18× |
| Twitter (minified) | 16,820 | 5,480 | 3.07× |
| Twitter (prettified) | 8,665 | 4,595 | 1.89× |
| Update Center (minified) | 11,954 | 3,835 | 3.12× |
| Update Center (prettified) | 5,335 | 3,808 | 1.40× |
| Apache Builds Small (minified) | 11,062 | 3,856 | 2.87× |
| Apache Builds Small (prettified) | 13,949 | 4,274 | 3.26× |
| Canada Small (minified) | 1,672 | 982 | 1.70× |
| Canada Small (prettified) | 4,736 | 2,982 | 1.59× |
| CitmCatalog Small (minified) | 9,554 | 3,064 | 3.12× |
| CitmCatalog Small (prettified) | 10,377 | 3,946 | 2.63× |
| Discord Small (minified) | 9,095 | 3,669 | 2.48× |
| Discord Small (prettified) | 12,000 | 3,350 | 3.58× |
| Github Events Small (minified) | 13,358 | 4,830 | 2.77× |
| Github Events Small (prettified) | 12,931 | 4,082 | 3.17× |
| Google Maps Response Small (minified) | 10,837 | 2,793 | 3.88× |
| Google Maps Response Small (prettified) | 14,606 | 4,263 | 3.43× |
| Instruments Small (minified) | 15,643 | 3,650 | 4.29× |
| Instruments Small (prettified) | 15,581 | 3,664 | 4.25× |
| Marine IK Small (minified) | 2,949 | 811 | 3.64× |
| Marine IK Small (prettified) | 9,045 | 3,712 | 2.44× |
| Mesh Small (minified) | 1,887 | 772 | 2.44× |
| Mesh Small (prettified) | 3,377 | 1,614 | 2.09× |
| Semantic Scholar Small (minified) | 11,682 | 5,428 | 2.15× |
| Semantic Scholar Small (prettified) | 16,709 | 4,667 | 3.58× |
| Twitter Small (minified) | 11,242 | 5,067 | 2.22× |
| Twitter Small (prettified) | 10,306 | 4,014 | 2.57× |
| Update Center Small (minified) | 18,429 | 6,257 | 2.95× |
| Update Center Small (prettified) | 19,423 | 4,944 | 3.93× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 27,893 | 2,746 | 24,598 | 1.13× |
| Prettify | 5,948 | 3,631 | 2,770 | 1.64× |

### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,973 | 25 | 278 | 7.11× |
| Double | 464 | 66 | 359 (n/c) | 1.29× |
| Int64 | 1,147 | 29 | 269 | 4.26× |
| String | 1,661 (n/c) | 1,523 | 1,205 | 1.09× |
| Uint64 | 1,165 | 230 (n/c) | 256 | 4.55× |
| Apache Builds (minified) | 26,468 | 6,153 | 17,420 | 1.52× |
| Apache Builds (prettified) | 24,284 | 6,228 | 584 | 3.90× |
| Canada (minified) | 1,649 | 1,404 | 1,275 | 1.17× |
| Canada (prettified) | 4,570 | 3,327 | 449 | 1.37× |
| CitmCatalog (minified) | 10,146 | 3,930 | 10,208 | 0.99× |
| CitmCatalog (prettified) | 15,246 | 5,269 | 633 | 2.89× |
| Discord (minified) | 16,692 | 5,535 | 14,635 | 1.14× |
| Discord (prettified) | 16,776 | 5,117 | 575 | 3.28× |
| Github Events (minified) | 16,734 | 6,863 | 12,717 | 1.32× |
| Github Events (prettified) | 15,513 | 5,216 | 730 | 2.97× |
| Google Maps Response (minified) | 15,314 | 3,876 | 12,726 | 1.20× |
| Google Maps Response (prettified) | 21,020 | 5,781 | 599 | 3.64× |
| Instruments (minified) | 17,901 | 2,489 | 17,557 | 1.02× |
| Instruments (prettified) | 19,558 | 4,313 | 547 | 4.53× |
| Marine IK (minified) | 1,967 | 944 | 1,126 | 1.75× |
| Marine IK (prettified) | 7,626 | 3,150 | 419 | 2.42× |
| Mesh (minified) | 1,777 | 1,382 | 1,536 | 1.16× |
| Mesh (prettified) | 3,093 | 2,332 | 349 | 1.33× |
| Semantic Scholar (minified) | 9,746 | 3,615 | 1,858 | 2.70× |
| Semantic Scholar (prettified) | 3,862 | 2,942 (n/c) | 198 (n/c) | 1.31× |
| Twitter (minified) | 17,170 | 6,164 | 12,733 | 1.35× |
| Twitter (prettified) | 8,063 | 4,516 | 644 | 1.79× |
| Update Center (minified) | 12,913 | 4,208 | 11,201 | 1.15× |
| Update Center (prettified) | 5,896 | 4,129 | 495 | 1.43× |
| Apache Builds Small (minified) | 11,174 | 4,236 | 9,178 | 1.22× |
| Apache Builds Small (prettified) | 11,057 | 4,327 | 612 | 2.56× |
| Canada Small (minified) | 1,679 | 1,432 | 1,302 | 1.17× |
| Canada Small (prettified) | 4,880 | 3,211 | 480 | 1.52× |
| CitmCatalog Small (minified) | 10,205 | 2,599 | 9,284 | 1.10× |
| CitmCatalog Small (prettified) | 11,198 | 3,995 | 550 | 2.80× |
| Discord Small (minified) | 9,583 | 3,916 | 7,746 | 1.24× |
| Discord Small (prettified) | 12,889 | 4,098 | 521 | 3.15× |
| Github Events Small (minified) | 14,207 | 6,086 | 11,814 | 1.20× |
| Github Events Small (prettified) | 16,625 | 4,095 | 611 | 4.06× |
| Google Maps Response Small (minified) | 13,890 | 3,433 | 12,279 | 1.13× |
| Google Maps Response Small (prettified) | 20,546 | 5,299 | 599 | 3.88× |
| Instruments Small (minified) | 16,391 | 1,932 | 10,706 | 1.53× |
| Instruments Small (prettified) | 14,083 | 3,422 | 527 | 4.12× |
| Marine IK Small (minified) | 2,571 | 1,001 | 1,483 | 1.73× |
| Marine IK Small (prettified) | 8,261 | 3,414 | 545 | 2.42× |
| Mesh Small (minified) | 1,750 | 1,027 | 1,324 | 1.32× |
| Mesh Small (prettified) | 3,255 | 1,838 | 296 | 1.77× |
| Semantic Scholar Small (minified) | 17,888 | 6,117 | 15,215 | 1.18× |
| Semantic Scholar Small (prettified) | 14,717 | 5,101 | 601 | 2.88× |
| Twitter Small (minified) | 11,178 | 5,300 | 10,281 | 1.09× |
| Twitter Small (prettified) | 9,880 | 3,764 | 567 | 2.62× |
| Update Center Small (minified) | 19,170 | 7,025 | 19,465 | 0.98× |
| Update Center Small (prettified) | 19,067 | 5,000 | 749 | 3.81× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 26,134 | 2,539 | 16,964 | 1.54× |
| Prettify | 5,122 | 3,355 | 2,783 | 1.53× |

### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 258 | 42 (n/c) | 6.18× |
| Double | 172 | 94 (n/c) | 1.83× |
| Int64 | 171 | 48 | 3.54× |
| String | 393 | 273 (n/c) | 1.44× |
| Uint64 | 178 | 41 | 4.38× |
| Apache Builds (minified) | 6,897 | 2,245 | 3.07× |
| Apache Builds (prettified) | 6,355 | 2,461 | 2.58× |
| Canada (minified) | 662 | 456 | 1.45× |
| Canada (prettified) | 1,356 | 743 | 1.83× |
| CitmCatalog (minified) | 5,469 | 2,312 | 2.37× |
| CitmCatalog (prettified) | 1,939 | 965 | 2.01× |
| Discord (minified) | 6,131 | 2,385 | 2.57× |
| Discord (prettified) | 6,090 | 2,308 | 2.64× |
| Github Events (minified) | 6,126 | 2,890 | 2.12× |
| Github Events (prettified) | 5,081 | 1,813 | 2.80× |
| Google Maps Response (minified) | 5,355 | 1,914 | 2.80× |
| Google Maps Response (prettified) | 7,580 | 2,688 | 2.82× |
| Instruments (minified) | 7,545 | 2,372 | 3.18× |
| Instruments (prettified) | 7,544 | 2,218 | 3.40× |
| Marine IK (minified) | 802 | 320 | 2.51× |
| Marine IK (prettified) | 1,600 | 653 | 2.45× |
| Mesh (minified) | 727 | 453 | 1.60× |
| Mesh (prettified) | 1,053 | 754 | 1.40× |
| Semantic Scholar (minified) | 1,964 | 804 | 2.44× |
| Semantic Scholar (prettified) | 1,226 (n/c) | 849 | 1.44× |
| Twitter (minified) | 8,263 | 2,836 | 2.91× |
| Twitter (prettified) | 3,852 | 903 | 4.27× |
| Update Center (minified) | 1,652 | 874 | 1.89× |
| Update Center (prettified) | 1,823 | 622 | 2.93× |
| Apache Builds Small (minified) | 5,258 | 1,994 | 2.64× |
| Apache Builds Small (prettified) | 5,301 | 2,081 | 2.55× |
| Canada Small (minified) | 957 | 634 | 1.51× |
| Canada Small (prettified) | 2,515 | 1,702 | 1.48× |
| CitmCatalog Small (minified) | 3,733 | 1,833 | 2.04× |
| CitmCatalog Small (prettified) | 4,613 | 2,269 | 2.03× |
| Discord Small (minified) | 5,490 | 2,140 | 2.57× |
| Discord Small (prettified) | 4,095 | 2,052 | 2.00× |
| Github Events Small (minified) | 5,256 | 1,871 | 2.81× |
| Github Events Small (prettified) | 3,961 | 2,210 | 1.79× |
| Google Maps Response Small (minified) | 4,454 | 1,751 | 2.54× |
| Google Maps Response Small (prettified) | 3,665 | 2,779 | 1.32× |
| Instruments Small (minified) | 6,864 | 1,785 | 3.85× |
| Instruments Small (prettified) | 6,271 | 1,782 (n/c) | 3.52× |
| Marine IK Small (minified) | 1,362 | 510 | 2.67× |
| Marine IK Small (prettified) | 4,003 | 1,699 | 2.36× |
| Mesh Small (minified) | 915 | 532 | 1.72× |
| Mesh Small (prettified) | 1,552 | 940 | 1.65× |
| Semantic Scholar Small (minified) | 7,001 | 2,783 | 2.52× |
| Semantic Scholar Small (prettified) | 4,880 | 2,763 | 1.77× |
| Twitter Small (minified) | 4,424 | 2,195 | 2.02× |
| Twitter Small (prettified) | 3,497 | 1,570 (n/c) | 2.23× |
| Update Center Small (minified) | 7,102 | 2,634 | 2.70× |
| Update Center Small (prettified) | 5,636 | 2,808 | 2.01× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 9,828 | 982 | 9,057 | 1.09× |
| Prettify | 1,408 | 1,441 | 699 | 0.98× |

### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,463 | 31 (n/c) | 47.29× |
| Double | 355 | 76 | 4.69× |
| Int64 | 610 | 36 (n/c) | 17.06× |
| String | 1,540 | 1,191 | 1.29× |
| Uint64 | 615 | 134 | 4.60× |
| Apache Builds (minified) | 15,295 | 3,977 | 3.85× |
| Apache Builds (prettified) | 15,650 | 4,204 | 3.72× |
| Canada (minified) | 1,319 | 673 | 1.96× |
| Canada (prettified) | 3,388 | 2,077 | 1.63× |
| CitmCatalog (minified) | 7,032 | 3,149 | 2.23× |
| CitmCatalog (prettified) | 9,773 | 3,409 | 2.87× |
| Discord (minified) | 11,857 | 3,583 | 3.31× |
| Discord (prettified) | 13,624 | 3,136 | 4.34× |
| Github Events (minified) | 12,810 | 3,942 | 3.25× |
| Github Events (prettified) | 12,786 | 3,255 | 3.93× |
| Google Maps Response (minified) | 6,739 | 2,718 | 2.48× |
| Google Maps Response (prettified) | 12,014 | 3,701 | 3.25× |
| Instruments (minified) | 14,016 | 2,549 | 5.50× |
| Instruments (prettified) | 15,730 | 3,249 | 4.84× |
| Marine IK (minified) | 1,541 | 446 | 3.46× |
| Marine IK (prettified) | 5,131 | 2,043 | 2.51× |
| Mesh (minified) | 1,443 | 663 | 2.18× |
| Mesh (prettified) | 2,462 | 1,145 | 2.15× |
| Semantic Scholar (minified) | 8,059 | 2,750 | 2.93× |
| Semantic Scholar (prettified) | 3,221 | 2,794 | 1.15× |
| Twitter (minified) | 14,677 | 3,750 | 3.91× |
| Twitter (prettified) | 7,375 | 2,998 | 2.46× |
| Update Center (minified) | 8,718 | 1,968 | 4.43× |
| Update Center (prettified) | 3,120 | 988 | 3.16× |
| Apache Builds Small (minified) | 5,111 | 2,102 | 2.43× |
| Apache Builds Small (prettified) | 5,505 | 2,245 | 2.45× |
| Canada Small (minified) | 1,177 | 687 | 1.71× |
| Canada Small (prettified) | 3,545 | 2,138 | 1.66× |
| CitmCatalog Small (minified) | 4,068 | 1,879 | 2.17× |
| CitmCatalog Small (prettified) | 5,891 | 2,213 | 2.66× |
| Discord Small (minified) | 5,888 | 1,935 | 3.04× |
| Discord Small (prettified) | 6,640 | 1,855 | 3.58× |
| Github Events Small (minified) | 3,812 | 2,213 | 1.72× |
| Github Events Small (prettified) | 4,474 | 1,918 | 2.33× |
| Google Maps Response Small (minified) | 5,758 | 2,312 | 2.49× |
| Google Maps Response Small (prettified) | 9,754 | 2,942 | 3.32× |
| Instruments Small (minified) | 6,407 | 1,449 | 4.42× |
| Instruments Small (prettified) | 7,970 | 2,128 | 3.74× |
| Marine IK Small (minified) | 1,899 | 546 | 3.48× |
| Marine IK Small (prettified) | 5,524 | 2,448 | 2.26× |
| Mesh Small (minified) | 1,155 | 525 | 2.20× |
| Mesh Small (prettified) | 1,719 | 961 | 1.79× |
| Semantic Scholar Small (minified) | 6,565 | 2,710 | 2.42× |
| Semantic Scholar Small (prettified) | 7,091 | 2,275 | 3.12× |
| Twitter Small (minified) | 4,357 | 2,442 | 1.78× |
| Twitter Small (prettified) | 5,249 | 1,862 | 2.82× |
| Update Center Small (minified) | 7,987 | 3,514 | 2.27× |
| Update Center Small (prettified) | 7,960 | 2,954 | 2.69× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,314 | 1,927 | 16,723 | 1.10× |
| Prettify | 3,747 | 2,585 | 1,898 | 1.45× |

### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,475 | 30 (n/c) | 185 | 7.97× |
| Double | 361 | 68 (n/c) | 315 | 1.15× |
| Int64 | 790 | 33 | 196 | 4.04× |
| String | 1,602 | 1,432 | 1,363 | 1.12× |
| Uint64 | 828 | 157 | 197 | 4.20× |
| Apache Builds (minified) | 17,797 | 4,427 | 11,139 | 1.60× |
| Apache Builds (prettified) | 17,327 | 4,547 | 444 | 3.81× |
| Canada (minified) | 1,237 | 1,066 | 1,106 | 1.12× |
| Canada (prettified) | 3,252 | 2,330 | 253 (n/c) | 1.40× |
| CitmCatalog (minified) | 8,084 | 3,468 | 8,571 | 0.94× |
| CitmCatalog (prettified) | 10,631 | 3,700 | 402 | 2.87× |
| Discord (minified) | 11,550 | 4,449 | 10,818 | 1.07× |
| Discord (prettified) | 12,560 | 4,094 | 397 | 3.07× |
| Github Events (minified) | 12,115 | 5,015 | 10,312 | 1.17× |
| Github Events (prettified) | 11,322 | 3,732 | 476 | 3.03× |
| Google Maps Response (minified) | 9,050 | 2,732 | 7,854 | 1.15× |
| Google Maps Response (prettified) | 12,744 | 4,177 | 378 | 3.05× |
| Instruments (minified) | 12,703 | 3,485 | 13,001 | 0.98× |
| Instruments (prettified) | 13,169 | 3,584 | 344 | 3.67× |
| Marine IK (minified) | 1,457 | 710 | 1,039 | 1.40× |
| Marine IK (prettified) | 4,970 | 2,174 | 247 | 2.29× |
| Mesh (minified) | 1,328 | 1,110 | 1,323 | 1.00× |
| Mesh (prettified) | 2,362 | 1,758 | 246 | 1.34× |
| Semantic Scholar (minified) | 7,960 | 3,048 | 2,399 | 2.61× |
| Semantic Scholar (prettified) | 3,331 | 2,962 | 224 | 1.12× |
| Twitter (minified) | 14,834 | 5,083 | 11,197 | 1.32× |
| Twitter (prettified) | 6,990 | 3,198 | 382 | 2.19× |
| Update Center (minified) | 9,054 | 2,216 | 6,027 | 1.50× |
| Update Center (prettified) | 3,301 | 1,042 | 360 | 3.17× |
| Apache Builds Small (minified) | 6,098 | 2,688 | 4,803 | 1.27× |
| Apache Builds Small (prettified) | 6,960 | 2,505 | 385 | 2.78× |
| Canada Small (minified) | 1,168 | 1,138 | 1,193 | 0.98× |
| Canada Small (prettified) | 3,124 | 2,470 | 359 | 1.26× |
| CitmCatalog Small (minified) | 4,323 | 2,288 | 4,327 | 1.00× |
| CitmCatalog Small (prettified) | 6,158 | 2,115 | 372 | 2.91× |
| Discord Small (minified) | 6,533 | 2,562 | 5,219 | 1.25× |
| Discord Small (prettified) | 7,164 | 2,065 | 354 | 3.47× |
| Github Events Small (minified) | 4,162 | 2,850 | 3,965 | 1.05× |
| Github Events Small (prettified) | 4,813 | 2,103 | 379 | 2.29× |
| Google Maps Response Small (minified) | 6,928 | 2,378 | 5,890 | 1.18× |
| Google Maps Response Small (prettified) | 9,782 | 3,617 | 379 | 2.70× |
| Instruments Small (minified) | 6,504 | 2,626 | 5,593 | 1.16× |
| Instruments Small (prettified) | 7,536 | 1,991 | 362 | 3.79× |
| Marine IK Small (minified) | 1,815 | 850 | 1,282 | 1.42× |
| Marine IK Small (prettified) | 4,824 | 2,316 | 394 | 2.08× |
| Mesh Small (minified) | 1,159 | 829 | 996 | 1.16× |
| Mesh Small (prettified) | 2,071 | 1,178 | 219 | 1.76× |
| Semantic Scholar Small (minified) | 5,944 | 3,427 | 5,927 | 1.00× |
| Semantic Scholar Small (prettified) | 6,574 | 2,218 | 424 | 2.96× |
| Twitter Small (minified) | 4,670 | 3,380 | 4,457 | 1.05× |
| Twitter Small (prettified) | 5,325 | 1,904 | 395 | 2.80× |
| Update Center Small (minified) | 9,032 | 3,947 | 7,704 | 1.17× |
| Update Center Small (prettified) | 8,443 | 3,020 | 500 | 2.80× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,148 | 1,862 | 14,580 | 1.24× |
| Prettify | 3,302 | 2,574 | 1,854 | 1.28× |

### Reused output strings

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 51 | 1 | 3 |
| **Total** | **330** | **324** | **1** | **5** |

#### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,821 | 165 (n/c) | 11.01× |
| Double | 693 | 101 | 6.85× |
| Int64 | 577 | 131 (n/c) | 4.40× |
| String | 1,467 | 618 | 2.37× |
| Uint64 | 640 | 141 | 4.54× |
| Apache Builds (minified) | 10,441 | 5,110 | 2.04× |
| Apache Builds (prettified) | 10,089 | 4,140 | 2.44× |
| Canada (minified) | 1,237 | 859 | 1.44× |
| Canada (prettified) | 3,666 | 2,328 | 1.57× |
| CitmCatalog (minified) | 8,120 | 3,240 | 2.51× |
| CitmCatalog (prettified) | 11,134 | 5,801 | 1.92× |
| Discord (minified) | 10,954 | 3,083 | 3.55× |
| Discord (prettified) | 10,447 | 3,334 | 3.13× |
| Github Events (minified) | 11,154 | 5,262 | 2.12× |
| Github Events (prettified) | 9,761 | 4,838 | 2.02× |
| Google Maps Response (minified) | 9,753 | 3,055 | 3.19× |
| Google Maps Response (prettified) | 11,636 | 4,277 | 2.72× |
| Instruments (minified) | 15,190 | 3,060 | 4.96× |
| Instruments (prettified) | 12,747 | 3,779 | 3.37× |
| Marine IK (minified) | 1,588 | 543 | 2.92× |
| Marine IK (prettified) | 4,892 (n/c) | 2,346 | 2.08× |
| Mesh (minified) | 1,457 | 861 | 1.69× |
| Mesh (prettified) | 2,300 | 1,465 | 1.57× |
| Semantic Scholar (minified) | 3,017 (n/c) | 1,718 (n/c) | 1.76× |
| Semantic Scholar (prettified) | 3,451 | 1,528 | 2.26× |
| Twitter (minified) | 12,392 | 5,342 | 2.32× |
| Twitter (prettified) | 5,413 | 5,048 | 1.07× |
| Update Center (minified) | 9,260 | 3,591 | 2.58× |
| Update Center (prettified) | 4,206 | 3,933 | 1.07× |
| Apache Builds Small (minified) | 9,898 | 3,937 | 2.51× |
| Apache Builds Small (prettified) | 10,275 | 3,697 | 2.78× |
| Canada Small (minified) | 1,470 | 939 | 1.56× |
| Canada Small (prettified) | 3,954 | 2,563 | 1.54× |
| CitmCatalog Small (minified) | 7,881 | 2,920 | 2.70× |
| CitmCatalog Small (prettified) | 7,713 | 4,216 | 1.83× |
| Discord Small (minified) | 8,799 | 3,457 | 2.55× |
| Discord Small (prettified) | 7,299 | 3,305 | 2.21× |
| Github Events Small (minified) | 10,272 | 4,191 | 2.45× |
| Github Events Small (prettified) | 8,711 | 4,048 | 2.15× |
| Google Maps Response Small (minified) | 8,614 | 2,900 | 2.97× |
| Google Maps Response Small (prettified) | 12,149 | 4,246 | 2.86× |
| Instruments Small (minified) | 13,915 | 3,130 | 4.45× |
| Instruments Small (prettified) | 10,928 | 3,722 | 2.94× |
| Marine IK Small (minified) | 2,237 | 758 | 2.95× |
| Marine IK Small (prettified) | 7,148 | 3,160 | 2.26× |
| Mesh Small (minified) | 1,495 | 748 | 2.00× |
| Mesh Small (prettified) | 2,590 | 1,411 | 1.84× |
| Semantic Scholar Small (minified) | 14,005 | 5,181 | 2.70× |
| Semantic Scholar Small (prettified) | 10,821 | 4,942 | 2.19× |
| Twitter Small (minified) | 9,024 | 4,565 | 1.98× |
| Twitter Small (prettified) | 6,997 | 4,415 | 1.58× |
| Update Center Small (minified) | 16,083 | 6,631 | 2.43× |
| Update Center Small (prettified) | 12,133 | 5,781 | 2.10× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 22,780 | 1,622 | 22,287 | 1.02× |
| Prettify | 4,488 | 2,947 | 1,644 | 1.52× |

#### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 4,880 | 625 | 7.80× |
| Double | 792 | 760 | 1.04× |
| Int64 | 1,003 | 528 | 1.90× |
| String | 4,278 | 1,836 (n/c) | 2.33× |
| Uint64 | 1,067 | 556 | 1.92× |
| Apache Builds (minified) | 19,610 | 5,742 | 3.41× |
| Apache Builds (prettified) | 18,773 | 6,349 | 2.96× |
| Canada (minified) | 1,596 | 1,001 | 1.59× |
| Canada (prettified) | 4,565 | 3,401 | 1.34× |
| CitmCatalog (minified) | 9,367 | 3,915 | 2.39× |
| CitmCatalog (prettified) | 15,485 | 5,814 | 2.66× |
| Discord (minified) | 15,156 | 3,949 | 3.84× |
| Discord (prettified) | 17,694 | 3,519 | 5.03× |
| Github Events (minified) | 16,101 | 6,340 | 2.54× |
| Github Events (prettified) | 15,978 | 5,329 | 3.00× |
| Google Maps Response (minified) | 12,021 | 3,232 | 3.72× |
| Google Maps Response (prettified) | 17,260 | 5,289 | 3.26× |
| Instruments (minified) | 17,267 | 3,991 | 4.33× |
| Instruments (prettified) | 19,642 | 4,100 | 4.79× |
| Marine IK (minified) | 1,964 | 674 | 2.91× |
| Marine IK (prettified) | 7,815 | 3,865 | 2.02× |
| Mesh (minified) | 1,881 | 957 | 1.96× |
| Mesh (prettified) | 3,126 | 1,778 | 1.76× |
| Semantic Scholar (minified) | 8,168 | 3,772 | 2.17× |
| Semantic Scholar (prettified) | 8,546 | 4,339 | 1.97× |
| Twitter (minified) | 16,897 | 6,147 | 2.75× |
| Twitter (prettified) | 8,694 | 5,312 | 1.64× |
| Update Center (minified) | 12,010 | 4,618 | 2.60× |
| Update Center (prettified) | 5,457 | 4,446 | 1.23× |
| Apache Builds Small (minified) | 13,577 | 4,339 | 3.13× |
| Apache Builds Small (prettified) | 14,439 | 4,696 | 3.07× |
| Canada Small (minified) | 1,730 | 1,028 | 1.68× |
| Canada Small (prettified) | 4,990 | 3,468 | 1.44× |
| CitmCatalog Small (minified) | 10,933 | 3,317 | 3.30× |
| CitmCatalog Small (prettified) | 11,464 | 4,347 | 2.64× |
| Discord Small (minified) | 13,913 | 4,162 | 3.34× |
| Discord Small (prettified) | 15,670 | 3,585 | 4.37× |
| Github Events Small (minified) | 15,692 | 5,225 | 3.00× |
| Github Events Small (prettified) | 16,154 | 4,873 | 3.31× |
| Google Maps Response Small (minified) | 11,122 | 3,036 | 3.66× |
| Google Maps Response Small (prettified) | 17,970 | 5,473 | 3.28× |
| Instruments Small (minified) | 16,138 | 4,099 | 3.94× |
| Instruments Small (prettified) | 18,556 | 4,171 | 4.45× |
| Marine IK Small (minified) | 2,935 | 882 | 3.33× |
| Marine IK Small (prettified) | 9,182 | 4,341 | 2.12× |
| Mesh Small (minified) | 1,966 | 829 | 2.37× |
| Mesh Small (prettified) | 3,577 | 1,703 | 2.10× |
| Semantic Scholar Small (minified) | 18,660 | 6,442 | 2.90× |
| Semantic Scholar Small (prettified) | 18,667 | 5,382 | 3.47× |
| Twitter Small (minified) | 12,826 | 4,160 | 3.08× |
| Twitter Small (prettified) | 12,455 | 4,596 | 2.71× |
| Update Center Small (minified) | 23,470 | 8,037 | 2.92× |
| Update Center Small (prettified) | 21,449 | 6,336 | 3.39× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 27,008 | 2,637 | 20,923 | 1.29× |
| Prettify | 5,967 | 3,736 | 2,705 | 1.60× |

#### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,314 | 953 | 1,607 | 1.44× |
| Double | 903 | 820 | 665 | 1.10× |
| Int64 | 1,315 | 794 | 1,099 | 1.20× |
| String | 4,556 | 3,205 | 3,264 | 1.40× |
| Uint64 | 1,535 | 829 | 1,109 | 1.38× |
| Apache Builds (minified) | 27,148 | 6,334 | 16,457 | 1.65× |
| Apache Builds (prettified) | 24,794 | 6,767 | 615 | 3.66× |
| Canada (minified) | 1,650 | 1,423 | 1,273 | 1.16× |
| Canada (prettified) | 4,736 | 3,579 | 452 | 1.32× |
| CitmCatalog (minified) | 9,668 | 4,367 | 10,276 | 0.94× |
| CitmCatalog (prettified) | 17,590 | 6,480 | 627 | 2.71× |
| Discord (minified) | 17,485 | 5,728 | 15,130 | 1.16× |
| Discord (prettified) | 18,181 | 5,726 | 576 | 3.18× |
| Github Events (minified) | 16,795 | 7,789 | 13,036 | 1.29× |
| Github Events (prettified) | 15,546 | 6,010 | 730 | 2.59× |
| Google Maps Response (minified) | 15,679 | 4,408 | 13,298 | 1.18× |
| Google Maps Response (prettified) | 24,347 | 6,299 | 591 | 3.87× |
| Instruments (minified) | 18,242 | 2,615 | 17,790 | 1.03× |
| Instruments (prettified) | 21,273 | 4,723 | 549 | 4.50× |
| Marine IK (minified) | 1,974 | 940 | 1,127 | 1.75× |
| Marine IK (prettified) | 7,806 | 3,945 | 409 | 1.98× |
| Mesh (minified) | 1,768 | 1,421 | 1,530 | 1.16× |
| Mesh (prettified) | 3,106 | 2,493 | 356 | 1.25× |
| Semantic Scholar (minified) | 8,832 | 5,025 | 7,230 | 1.22× |
| Semantic Scholar (prettified) | 7,429 | 4,082 | 242 | 1.82× |
| Twitter (minified) | 17,176 | 7,231 | 12,819 | 1.34× |
| Twitter (prettified) | 7,991 | 5,280 | 637 | 1.51× |
| Update Center (minified) | 13,098 | 5,409 | 11,263 | 1.16× |
| Update Center (prettified) | 6,038 | 4,921 | 492 | 1.23× |
| Apache Builds Small (minified) | 14,601 | 4,670 | 10,802 | 1.35× |
| Apache Builds Small (prettified) | 17,644 | 4,821 | 587 | 3.66× |
| Canada Small (minified) | 1,713 | 1,498 | 1,327 | 1.14× |
| Canada Small (prettified) | 4,823 | 3,675 | 479 | 1.31× |
| CitmCatalog Small (minified) | 10,874 | 2,876 | 9,818 | 1.11× |
| CitmCatalog Small (prettified) | 12,061 | 4,590 | 543 | 2.63× |
| Discord Small (minified) | 14,445 | 4,602 | 10,927 | 1.32× |
| Discord Small (prettified) | 13,504 | 4,454 | 527 | 3.03× |
| Github Events Small (minified) | 17,194 | 6,914 | 15,242 | 1.13× |
| Github Events Small (prettified) | 17,750 | 5,262 | 612 | 3.37× |
| Google Maps Response Small (minified) | 14,790 | 3,998 | 12,891 | 1.15× |
| Google Maps Response Small (prettified) | 23,886 | 6,349 | 569 | 3.76× |
| Instruments Small (minified) | 16,681 | 2,197 | 12,748 | 1.31× |
| Instruments Small (prettified) | 16,126 | 3,795 | 521 | 4.25× |
| Marine IK Small (minified) | 2,709 | 1,074 | 1,493 | 1.81× |
| Marine IK Small (prettified) | 8,349 | 3,879 | 551 | 2.15× |
| Mesh Small (minified) | 1,800 | 1,078 | 1,365 | 1.32× |
| Mesh Small (prettified) | 3,337 | 1,968 | 305 | 1.70× |
| Semantic Scholar Small (minified) | 19,261 | 7,377 | 17,051 | 1.13× |
| Semantic Scholar Small (prettified) | 17,250 | 5,720 | 613 | 3.02× |
| Twitter Small (minified) | 13,352 | 6,444 | 12,431 | 1.07× |
| Twitter Small (prettified) | 11,104 | 4,414 | 571 | 2.52× |
| Update Center Small (minified) | 21,392 | 8,757 | 20,681 | 1.03× |
| Update Center Small (prettified) | 23,434 | 7,298 | 760 | 3.21× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 26,351 | 2,540 | 17,022 | 1.55× |
| Prettify | 5,022 | 3,460 | 2,801 | 1.45× |

#### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,221 | 151 | 8.08× |
| Double | 484 | 267 | 1.81× |
| Int64 | 366 | 116 | 3.16× |
| String | 2,394 (n/c) | 1,018 (n/c) | 2.35× |
| Uint64 | 395 | 126 | 3.13× |
| Apache Builds (minified) | 7,264 | 2,476 | 2.93× |
| Apache Builds (prettified) | 6,705 | 2,687 | 2.50× |
| Canada (minified) | 862 | 632 | 1.36× |
| Canada (prettified) | 2,339 | 1,762 | 1.33× |
| CitmCatalog (minified) | 5,647 | 2,610 | 2.16× |
| CitmCatalog (prettified) | 6,719 | 3,985 | 1.69× |
| Discord (minified) | 6,416 | 2,629 | 2.44× |
| Discord (prettified) | 6,318 | 2,729 | 2.32× |
| Github Events (minified) | 6,530 | 3,421 | 1.91× |
| Github Events (prettified) | 5,254 | 2,141 | 2.45× |
| Google Maps Response (minified) | 6,224 | 2,234 | 2.79× |
| Google Maps Response (prettified) | 7,839 | 3,449 | 2.27× |
| Instruments (minified) | 7,618 | 2,525 | 3.02× |
| Instruments (prettified) | 7,779 | 2,483 | 3.13× |
| Marine IK (minified) | 1,071 | 415 | 2.58× |
| Marine IK (prettified) | 3,547 | 1,824 | 1.95× |
| Mesh (minified) | 1,026 | 639 | 1.60× |
| Mesh (prettified) | 1,645 | 1,111 | 1.48× |
| Semantic Scholar (minified) | 4,702 | 2,554 | 1.84× |
| Semantic Scholar (prettified) | 4,002 | 2,583 | 1.55× |
| Twitter (minified) | 8,459 | 3,242 | 2.61× |
| Twitter (prettified) | 3,868 | 1,795 | 2.15× |
| Update Center (minified) | 6,097 | 1,880 | 3.24× |
| Update Center (prettified) | 1,932 | 2,110 | 0.92× |
| Apache Builds Small (minified) | 6,167 | 2,402 | 2.57× |
| Apache Builds Small (prettified) | 6,302 | 2,420 | 2.60× |
| Canada Small (minified) | 950 | 730 | 1.30× |
| Canada Small (prettified) | 2,667 | 1,932 | 1.38× |
| CitmCatalog Small (minified) | 5,185 | 2,202 | 2.35× |
| CitmCatalog Small (prettified) | 5,041 | 2,763 | 1.82× |
| Discord Small (minified) | 5,938 | 2,723 | 2.18× |
| Discord Small (prettified) | 4,396 | 2,372 | 1.85× |
| Github Events Small (minified) | 6,958 | 2,769 | 2.51× |
| Github Events Small (prettified) | 6,129 | 2,805 | 2.19× |
| Google Maps Response Small (minified) | 5,534 | 2,309 | 2.40× |
| Google Maps Response Small (prettified) | 7,947 | 3,334 (n/c) | 2.38× |
| Instruments Small (minified) | 7,826 | 2,415 | 3.24× |
| Instruments Small (prettified) | 6,582 | 1,641 | 4.01× |
| Marine IK Small (minified) | 1,461 | 548 | 2.67× |
| Marine IK Small (prettified) | 4,206 | 1,922 | 2.19× |
| Mesh Small (minified) | 906 | 574 | 1.58× |
| Mesh Small (prettified) | 1,750 | 958 | 1.83× |
| Semantic Scholar Small (minified) | 8,515 | 3,723 | 2.29× |
| Semantic Scholar Small (prettified) | 6,786 | 3,287 (n/c) | 2.06× |
| Twitter Small (minified) | 7,057 | 3,179 | 2.22× |
| Twitter Small (prettified) | 4,435 | 2,256 | 1.97× |
| Update Center Small (minified) | 9,955 | 3,918 | 2.54× |
| Update Center Small (prettified) | 7,735 | 3,587 | 2.16× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,420 | 1,026 | 11,819 | 1.14× |
| Prettify | 2,465 | 1,525 | 564 | 1.62× |

#### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,119 | 372 | 8.39× |
| Double | 725 | 384 | 1.89× |
| Int64 | 889 | 338 | 2.63× |
| String | 4,130 | 2,443 | 1.69× |
| Uint64 | 925 | 341 | 2.71× |
| Apache Builds (minified) | 15,922 | 4,656 | 3.42× |
| Apache Builds (prettified) | 15,893 | 4,649 | 3.42× |
| Canada (minified) | 1,327 | 703 | 1.89× |
| Canada (prettified) | 3,435 | 2,540 | 1.35× |
| CitmCatalog (minified) | 7,080 | 4,013 | 1.76× |
| CitmCatalog (prettified) | 10,898 | 4,785 | 2.28× |
| Discord (minified) | 12,210 | 3,887 | 3.14× |
| Discord (prettified) | 13,842 | 3,417 | 4.05× |
| Github Events (minified) | 13,175 | 4,542 | 2.90× |
| Github Events (prettified) | 13,135 | 3,675 | 3.57× |
| Google Maps Response (minified) | 7,776 | 3,079 | 2.53× |
| Google Maps Response (prettified) | 13,294 | 4,325 | 3.07× |
| Instruments (minified) | 14,318 | 2,705 | 5.29× |
| Instruments (prettified) | 15,988 | 3,799 | 4.21× |
| Marine IK (minified) | 1,541 | 463 | 3.33× |
| Marine IK (prettified) | 5,191 | 2,711 | 1.91× |
| Mesh (minified) | 1,444 | 689 | 2.10× |
| Mesh (prettified) | 2,467 | 1,212 | 2.04× |
| Semantic Scholar (minified) | 8,072 | 3,895 | 2.07× |
| Semantic Scholar (prettified) | 6,899 | 3,828 | 1.80× |
| Twitter (minified) | 14,930 | 5,080 | 2.94× |
| Twitter (prettified) | 7,419 | 4,116 | 1.80× |
| Update Center (minified) | 8,793 | 2,606 | 3.37× |
| Update Center (prettified) | 3,146 | 2,916 | 1.08× |
| Apache Builds Small (minified) | 7,571 | 2,539 | 2.98× |
| Apache Builds Small (prettified) | 7,860 | 2,542 | 3.09× |
| Canada Small (minified) | 1,243 | 709 | 1.75× |
| Canada Small (prettified) | 3,653 | 2,578 | 1.42× |
| CitmCatalog Small (minified) | 5,132 | 2,197 | 2.34× |
| CitmCatalog Small (prettified) | 6,766 | 2,569 | 2.63× |
| Discord Small (minified) | 6,842 | 2,163 | 3.16× |
| Discord Small (prettified) | 7,715 | 2,022 | 3.82× |
| Github Events Small (minified) | 5,450 | 2,918 | 1.87× |
| Github Events Small (prettified) | 5,925 | 2,548 | 2.33× |
| Google Maps Response Small (minified) | 7,430 | 2,628 | 2.83× |
| Google Maps Response Small (prettified) | 11,352 | 3,672 | 3.09× |
| Instruments Small (minified) | 7,956 | 1,576 | 5.05× |
| Instruments Small (prettified) | 9,498 | 2,213 | 4.29× |
| Marine IK Small (minified) | 1,962 | 598 | 3.28× |
| Marine IK Small (prettified) | 5,956 | 2,721 | 2.19× |
| Mesh Small (minified) | 1,318 | 572 | 2.30× |
| Mesh Small (prettified) | 2,221 | 1,091 | 2.04× |
| Semantic Scholar Small (minified) | 8,881 | 3,518 | 2.52× |
| Semantic Scholar Small (prettified) | 9,307 | 2,845 | 3.27× |
| Twitter Small (minified) | 5,741 | 3,080 | 1.86× |
| Twitter Small (prettified) | 6,477 | 2,119 | 3.06× |
| Update Center Small (minified) | 10,761 | 4,660 | 2.31× |
| Update Center Small (prettified) | 10,320 | 3,019 | 3.42× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,868 | 1,909 | 16,819 | 1.12× |
| Prettify | 3,806 | 2,589 | 1,847 | 1.47× |

#### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 3,485 | 524 | 1,060 | 3.29× |
| Double | 763 | 639 | 602 | 1.19× |
| Int64 | 1,191 | 487 | 890 | 1.34× |
| String | 4,234 | 3,159 | 3,600 | 1.18× |
| Uint64 | 1,301 | 508 | 808 | 1.61× |
| Apache Builds (minified) | 18,821 | 5,223 | 11,334 | 1.66× |
| Apache Builds (prettified) | 16,928 | 5,114 | 443 | 3.31× |
| Canada (minified) | 1,237 | 1,139 | 1,106 | 1.09× |
| Canada (prettified) | 3,346 | 2,935 | 329 | 1.14× |
| CitmCatalog (minified) | 8,113 | 4,292 | 8,581 | 0.95× |
| CitmCatalog (prettified) | 11,917 | 5,386 | 406 | 2.21× |
| Discord (minified) | 12,430 | 5,012 | 11,044 | 1.13× |
| Discord (prettified) | 12,516 | 4,806 | 394 | 2.60× |
| Github Events (minified) | 12,498 | 6,094 | 10,479 | 1.19× |
| Github Events (prettified) | 11,806 | 4,415 | 477 | 2.67× |
| Google Maps Response (minified) | 10,627 | 3,103 | 8,985 | 1.18× |
| Google Maps Response (prettified) | 15,300 | 4,825 | 382 | 3.17× |
| Instruments (minified) | 12,810 | 3,676 | 13,750 | 0.93× |
| Instruments (prettified) | 13,431 | 4,275 | 341 | 3.14× |
| Marine IK (minified) | 1,453 | 754 | 1,041 | 1.39× |
| Marine IK (prettified) | 5,030 | 2,986 | 332 | 1.68× |
| Mesh (minified) | 1,338 | 1,186 | 1,321 | 1.01× |
| Mesh (prettified) | 2,373 | 1,888 | 246 | 1.26× |
| Semantic Scholar (minified) | 7,966 | 4,572 | 5,553 | 1.43× |
| Semantic Scholar (prettified) | 6,685 | 4,133 | 364 | 1.62× |
| Twitter (minified) | 14,986 | 6,653 | 11,504 | 1.30× |
| Twitter (prettified) | 7,056 | 4,387 | 379 | 1.61× |
| Update Center (minified) | 9,177 | 3,007 | 6,033 | 1.52× |
| Update Center (prettified) | 3,314 | 3,152 | 360 | 1.05× |
| Apache Builds Small (minified) | 7,891 | 3,115 | 6,030 | 1.31× |
| Apache Builds Small (prettified) | 8,580 | 2,961 | 384 | 2.90× |
| Canada Small (minified) | 1,199 | 1,249 | 1,225 | 0.96× |
| Canada Small (prettified) | 3,216 | 2,760 | 359 | 1.17× |
| CitmCatalog Small (minified) | 5,360 | 2,496 | 5,370 | 1.00× |
| CitmCatalog Small (prettified) | 7,017 | 2,266 | 367 | 3.10× |
| Discord Small (minified) | 7,765 | 3,445 | 6,031 | 1.29× |
| Discord Small (prettified) | 7,635 | 2,331 | 351 | 3.28× |
| Github Events Small (minified) | 5,734 | 3,999 | 5,235 | 1.10× |
| Github Events Small (prettified) | 6,503 | 2,610 | 378 | 2.49× |
| Google Maps Response Small (minified) | 8,543 | 2,523 | 7,625 | 1.12× |
| Google Maps Response Small (prettified) | 11,023 | 4,445 | 376 | 2.48× |
| Instruments Small (minified) | 7,893 | 3,101 | 6,586 | 1.20× |
| Instruments Small (prettified) | 8,398 | 2,148 | 362 | 3.91× |
| Marine IK Small (minified) | 1,940 | 936 | 1,331 | 1.46× |
| Marine IK Small (prettified) | 5,003 | 2,714 | 399 | 1.84× |
| Mesh Small (minified) | 1,291 | 925 | 1,136 | 1.14× |
| Mesh Small (prettified) | 2,337 | 1,309 | 219 | 1.79× |
| Semantic Scholar Small (minified) | 8,828 | 4,554 | 7,836 | 1.13× |
| Semantic Scholar Small (prettified) | 7,972 | 2,470 | 418 | 3.23× |
| Twitter Small (minified) | 5,746 | 4,463 | 5,446 | 1.06× |
| Twitter Small (prettified) | 6,258 | 2,232 | 395 | 2.80× |
| Update Center Small (minified) | 12,494 | 5,854 | 9,715 | 1.29× |
| Update Center Small (prettified) | 10,236 | 3,831 | 506 | 2.67× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,228 | 1,876 | 14,047 | 1.30× |
| Prettify | 3,293 | 2,584 | 1,881 | 1.27× |

## SVE2 builds

The same 55 write tests also ran on two SVE2 builds, on a Pixel 10. They are not part of the totals above.

Freshly allocated, Jsonifier was fastest in 99 of the 110 write tests, tied 0 and lost 11. Reused, it was fastest in 99, tied 0 and lost 11.

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| Android/Clang | Fresh | Canada Small (minified) | Loss | Glaze 1,131 | 1,023 | 0.90× |
| Android/Clang | Fresh | Minify | Loss | simdjson On Demand 2,682 | 2,515 | 0.94× |
| Android/Clang | Reused | Canada (minified) | Loss | Glaze 1,235 | 1,106 | 0.90× |
| Android/Clang | Reused | Mesh (minified) | Loss | Glaze 977 | 971 | 0.99× |
| Android/Clang | Reused | Canada Small (minified) | Loss | Glaze 1,283 | 1,240 | 0.97× |
| Android/Clang | Reused | Minify | Loss | simdjson On Demand 6,690 | 5,925 | 0.89× |
| Android/GCC | Fresh | Canada (minified) | Loss | Reflection writer 1,531 | 1,133 | 0.74× |
| Android/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 8,674 | 8,106 | 0.93× |
| Android/GCC | Fresh | Google Maps Response (minified) | Loss | Reflection writer 9,040 | 8,937 | 0.99× |
| Android/GCC | Fresh | Instruments (minified) | Loss | Reflection writer 13,896 | 13,631 | 0.98× |
| Android/GCC | Fresh | Mesh (minified) | Loss | Reflection writer 1,606 | 1,262 | 0.79× |
| Android/GCC | Fresh | Semantic Scholar (prettified) | Loss | Glaze 2,447 | 2,156 | 0.88× |
| Android/GCC | Fresh | Canada Small (minified) | Loss | Reflection writer 1,554 | 1,201 | 0.77× |
| Android/GCC | Fresh | CitmCatalog Small (minified) | Loss | Reflection writer 7,488 | 7,107 | 0.95× |
| Android/GCC | Fresh | Mesh Small (minified) | Loss | Reflection writer 1,372 | 1,265 | 0.92× |
| Android/GCC | Reused | Canada (minified) | Loss | Reflection writer 1,528 | 1,132 | 0.74× |
| Android/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 8,468 | 7,886 | 0.93× |
| Android/GCC | Reused | Google Maps Response (minified) | Loss | Reflection writer 9,455 | 9,236 | 0.98× |
| Android/GCC | Reused | Mesh (minified) | Loss | Reflection writer 1,594 | 1,263 | 0.79× |
| Android/GCC | Reused | Canada Small (minified) | Loss | Reflection writer 1,568 | 1,224 | 0.78× |
| Android/GCC | Reused | CitmCatalog Small (minified) | Loss | Reflection writer 8,034 | 7,882 | 0.98× |
| Android/GCC | Reused | Mesh Small (minified) | Loss | Reflection writer 1,400 | 1,304 | 0.93× |

### SVE2 method

These ran on December 31, 2026, and the results are on the [`benchmarking-sve2-main`](https://github.com/nihilai-collective/Json-Performance/tree/benchmarking-sve2-main) branch of Json-Performance, which also lists the build steps. They used Jsonifier [951e1d3](https://github.com/nihilai-collective/jsonifier/commit/951e1d3), Glaze [5f35c55](https://github.com/stephenberry/glaze/commit/5f35c55c), simdjson [e148475](https://github.com/simdjson/simdjson/commit/e14847559) and BenchmarkSuite [32342cd](https://github.com/nihilai-collective/benchmarksuite/commit/32342cd), with the same limits. The process was pinned to the phone's one Cortex-X4 core.

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Android / Clang 23.1 | Google Tensor G5 (Cortex-X4) | Android 16 | SVE2 (128-bit) | NEON / NEON | arm64 |
| Android / GCC 16.2 | Google Tensor G5 (Cortex-X4) | Android 16 | SVE2 (128-bit) | NEON / NEON | arm64 |

Android's NDK has no GCC, so the GCC build is a static binary with glibc and libstdc++, where the Clang one uses Android's own C library and libc++. Only compare results within one build, since comparing the two also compares those.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 55 | 53 | 0 | 2 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 55 | 46 | 0 | 9 |
| **Total** | **110** | **99** | **0** | **11** |

### Android / Clang 23.1 (Pixel 10, SVE2)

| Test | Jsonifier | Glaze | Lead |
|---|---|---|---|
| Bool | 428 | 10 | 41.37× |
| Double | 94 | 30 | 3.20× |
| Int64 | 255 | 11 | 23.30× |
| String | 187 | 120 | 1.56× |
| Uint64 | 264 | 11 | 24.60× |
| Apache Builds (minified) | 2,964 | 1,213 | 2.44× |
| Apache Builds (prettified) | 2,964 | 1,363 | 2.17× |
| Canada (minified) | 842 | 696 | 1.21× |
| Canada (prettified) | 1,644 | 870 | 1.89× |
| CitmCatalog (minified) | 2,593 | 1,063 | 2.44× |
| CitmCatalog (prettified) | 3,033 | 1,052 | 2.88× |
| Discord (minified) | 2,608 | 1,488 | 1.75× |
| Discord (prettified) | 2,981 | 1,191 | 2.50× |
| Github Events (minified) | 2,365 | 1,923 | 1.23× |
| Github Events (prettified) | 2,370 | 1,307 | 1.81× |
| Google Maps Response (minified) | 6,804 | 1,599 | 4.25× |
| Google Maps Response (prettified) | 11,070 | 2,688 | 4.12× |
| Instruments (minified) | 2,921 | 1,159 | 2.52× |
| Instruments (prettified) | 3,252 | 1,154 | 2.82× |
| Marine IK (minified) | 1,098 | 470 | 2.34× |
| Marine IK (prettified) | 1,914 | 686 | 2.79× |
| Mesh (minified) | 821 | 613 | 1.34× |
| Mesh (prettified) | 1,396 | 875 | 1.59× |
| Semantic Scholar (minified) | 1,638 | 732 | 2.24× |
| Semantic Scholar (prettified) | 1,105 | 762 | 1.45× |
| Twitter (minified) | 3,382 | 1,560 | 2.17× |
| Twitter (prettified) | 2,683 | 1,133 | 2.37× |
| Update Center (minified) | 2,318 | 937 | 2.47× |
| Update Center (prettified) | 1,913 | 1,045 | 1.83× |
| Apache Builds Small (minified) | 6,397 | 1,873 | 3.42× |
| Apache Builds Small (prettified) | 6,942 | 2,274 | 3.05× |
| Canada Small (minified) | 1,023 | 1,131 | 0.90× |
| Canada Small (prettified) | 3,423 | 2,278 | 1.50× |
| CitmCatalog Small (minified) | 6,169 | 1,927 | 3.20× |
| CitmCatalog Small (prettified) | 8,839 | 2,499 | 3.54× |
| Discord Small (minified) | 7,517 | 1,919 | 3.92× |
| Discord Small (prettified) | 8,389 | 1,879 | 4.46× |
| Github Events Small (minified) | 6,670 | 2,652 | 2.51× |
| Github Events Small (prettified) | 7,532 | 2,093 | 3.60× |
| Google Maps Response Small (minified) | 5,341 | 1,484 | 3.60× |
| Google Maps Response Small (prettified) | 9,161 | 2,479 | 3.69× |
| Instruments Small (minified) | 8,070 | 2,036 | 3.96× |
| Instruments Small (prettified) | 11,405 | 2,471 | 4.62× |
| Marine IK Small (minified) | 2,019 | 796 | 2.54× |
| Marine IK Small (prettified) | 6,393 | 2,343 | 2.73× |
| Mesh Small (minified) | 962 | 841 | 1.14× |
| Mesh Small (prettified) | 1,818 | 1,113 | 1.63× |
| Semantic Scholar Small (minified) | 7,459 | 3,003 | 2.48× |
| Semantic Scholar Small (prettified) | 7,638 | 2,506 | 3.05× |
| Twitter Small (minified) | 6,969 | 2,908 | 2.40× |
| Twitter Small (prettified) | 8,169 | 2,404 | 3.40× |
| Update Center Small (minified) | 8,729 | 3,586 | 2.43× |
| Update Center Small (prettified) | 8,672 | 2,725 | 3.18× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
|---|---|---|---|---|
| Minify | 2,515 | 1,207 | 2,682 | 0.94× |
| Prettify | 1,585 | 1,445 | 677 | 1.10× |

### Android / GCC 16.2 (Pixel 10, SVE2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
|---|---|---|---|---|
| Bool | 1,456 | 22 | 182 | 8.01× |
| Double | 313 | 56 | 293 | 1.07× |
| Int64 | 934 | 27 | 176 | 5.30× |
| String | 1,080 | 1,015 | 853 | 1.06× |
| Uint64 | 1,004 | 151 | 183 | 5.49× |
| Apache Builds (minified) | 13,394 | 2,872 | 12,457 | 1.08× |
| Apache Builds (prettified) | 14,513 | 2,893 | 427 | 5.02× |
| Canada (minified) | 1,133 | 1,168 | 1,531 | 0.74× |
| Canada (prettified) | 2,980 | 2,233 | 197 | 1.33× |
| CitmCatalog (minified) | 8,106 | 2,291 | 8,674 | 0.93× |
| CitmCatalog (prettified) | 11,676 | 3,105 | 320 | 3.76× |
| Discord (minified) | 11,295 | 2,648 | 10,253 | 1.10× |
| Discord (prettified) | 12,190 | 2,590 | 391 | 4.71× |
| Github Events (minified) | 13,731 | 4,222 | 12,210 | 1.12× |
| Github Events (prettified) | 12,285 | 3,763 | 510 | 3.26× |
| Google Maps Response (minified) | 8,937 | 1,881 | 9,040 | 0.99× |
| Google Maps Response (prettified) | 13,023 | 2,983 | 352 | 4.37× |
| Instruments (minified) | 13,631 | 2,384 | 13,896 | 0.98× |
| Instruments (prettified) | 15,250 | 2,676 | 353 | 5.70× |
| Marine IK (minified) | 1,686 | 654 | 1,043 | 1.62× |
| Marine IK (prettified) | 5,465 | 1,868 | 178 (n/c) | 2.93× |
| Mesh (minified) | 1,262 | 942 | 1,606 | 0.79× |
| Mesh (prettified) | 2,265 | 1,464 | 169 | 1.55× |
| Semantic Scholar (minified) | 4,938 | 2,602 | 1,783 | 1.90× |
| Semantic Scholar (prettified) | 2,156 | 2,447 | 180 (n/c) | 0.88× |
| Twitter (minified) | 14,608 | 4,536 | 11,866 | 1.23× |
| Twitter (prettified) | 8,799 | 3,842 | 418 | 2.29× |
| Update Center (minified) | 10,954 | 3,293 | 10,260 | 1.07× |
| Update Center (prettified) | 5,861 | 3,268 | 366 | 1.79× |
| Apache Builds Small (minified) | 7,755 | 2,596 | 7,196 | 1.08× |
| Apache Builds Small (prettified) | 9,575 | 2,541 | 412 | 3.77× |
| Canada Small (minified) | 1,201 | 1,157 | 1,554 | 0.77× |
| Canada Small (prettified) | 3,400 | 2,337 | 304 | 1.45× |
| CitmCatalog Small (minified) | 7,107 | 2,018 | 7,488 | 0.95× |
| CitmCatalog Small (prettified) | 10,466 | 2,638 | 345 | 3.97× |
| Discord Small (minified) | 6,521 | 2,529 | 6,364 | 1.02× |
| Discord Small (prettified) | 10,962 | 2,435 | 391 | 4.50× |
| Github Events Small (minified) | 8,708 | 3,021 | 8,132 | 1.07× |
| Github Events Small (prettified) | 9,662 | 2,768 | 426 | 3.49× |
| Google Maps Response Small (minified) | 7,961 | 1,809 | 7,881 | 1.01× |
| Google Maps Response Small (prettified) | 12,501 | 2,786 | 352 | 4.49× |
| Instruments Small (minified) | 11,373 | 2,267 | 10,937 | 1.04× |
| Instruments Small (prettified) | 13,777 | 2,324 | 352 | 5.93× |
| Marine IK Small (minified) | 2,282 | 854 | 1,469 | 1.55× |
| Marine IK Small (prettified) | 6,857 | 2,604 | 307 | 2.63× |
| Mesh Small (minified) | 1,265 | 875 | 1,372 | 0.92× |
| Mesh Small (prettified) | 2,377 | 1,302 | 217 | 1.83× |
| Semantic Scholar Small (minified) | 10,652 | 3,292 | 10,288 | 1.04× |
| Semantic Scholar Small (prettified) | 10,390 | 3,243 | 423 | 3.20× |
| Twitter Small (minified) | 10,030 | 3,558 | 8,497 | 1.18× |
| Twitter Small (prettified) | 11,426 | 2,861 | 434 | 3.99× |
| Update Center Small (minified) | 12,208 | 3,989 | 11,940 | 1.02× |
| Update Center Small (prettified) | 13,594 | 3,370 | 535 | 4.03× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
|---|---|---|---|---|
| Minify | 7,112 | 1,644 | 6,667 | 1.07× |
| Prettify | 2,884 | 2,586 | 1,788 | 1.12× |

### Reused output strings

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 55 | 51 | 0 | 4 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 55 | 48 | 0 | 7 |
| **Total** | **110** | **99** | **0** | **11** |

#### Android / Clang 23.1 (Pixel 10, SVE2)

| Test | Jsonifier | Glaze | Lead |
|---|---|---|---|
| Bool | 956 | 249 | 3.84× |
| Double | 575 | 568 | 1.01× |
| Int64 | 380 | 244 | 1.56× |
| String | 2,244 | 1,434 | 1.57× |
| Uint64 | 401 | 246 | 1.63× |
| Apache Builds (minified) | 11,583 | 2,848 | 4.07× |
| Apache Builds (prettified) | 11,033 | 2,989 | 3.69× |
| Canada (minified) | 1,106 | 1,235 | 0.90× |
| Canada (prettified) | 3,162 | 2,458 | 1.29× |
| CitmCatalog (minified) | 7,098 | 2,341 | 3.03× |
| CitmCatalog (prettified) | 12,476 | 3,791 | 3.29× |
| Discord (minified) | 11,240 | 2,621 | 4.29× |
| Discord (prettified) | 11,852 | 2,676 | 4.43× |
| Github Events (minified) | 8,441 | 4,329 | 1.95× |
| Github Events (prettified) | 9,401 | 3,734 | 2.52× |
| Google Maps Response (minified) | 8,286 | 1,595 | 5.19× |
| Google Maps Response (prettified) | 13,386 | 3,148 | 4.25× |
| Instruments (minified) | 10,703 | 2,478 | 4.32× |
| Instruments (prettified) | 12,526 | 2,886 | 4.34× |
| Marine IK (minified) | 1,646 | 673 | 2.44× |
| Marine IK (prettified) | 5,323 | 2,414 | 2.20× |
| Mesh (minified) | 971 | 977 | 0.99× |
| Mesh (prettified) | 2,085 | 1,397 | 1.49× |
| Semantic Scholar (minified) | 4,445 | 2,982 | 1.49× |
| Semantic Scholar (prettified) | 3,382 | 2,685 | 1.26× |
| Twitter (minified) | 11,759 | 4,519 | 2.60× |
| Twitter (prettified) | 7,859 | 4,022 | 1.95× |
| Update Center (minified) | 9,307 | 3,234 | 2.88× |
| Update Center (prettified) | 4,520 | 3,115 | 1.45× |
| Apache Builds Small (minified) | 8,960 | 2,815 | 3.18× |
| Apache Builds Small (prettified) | 9,846 | 2,490 | 3.95× |
| Canada Small (minified) | 1,240 | 1,283 | 0.97× |
| Canada Small (prettified) | 3,566 | 2,548 | 1.40× |
| CitmCatalog Small (minified) | 7,653 | 2,300 | 3.33× |
| CitmCatalog Small (prettified) | 10,731 | 2,982 | 3.60× |
| Discord Small (minified) | 9,427 | 2,777 | 3.39× |
| Discord Small (prettified) | 10,018 | 2,602 | 3.85× |
| Github Events Small (minified) | 10,456 | 3,380 | 3.09× |
| Github Events Small (prettified) | 10,390 | 3,027 | 3.43× |
| Google Maps Response Small (minified) | 7,823 | 1,720 | 4.55× |
| Google Maps Response Small (prettified) | 12,519 | 3,102 | 4.04× |
| Instruments Small (minified) | 9,878 | 2,553 | 3.87× |
| Instruments Small (prettified) | 12,928 | 2,699 | 4.79× |
| Marine IK Small (minified) | 2,284 | 873 | 2.62× |
| Marine IK Small (prettified) | 7,215 | 2,801 | 2.58× |
| Mesh Small (minified) | 1,001 | 865 | 1.16× |
| Mesh Small (prettified) | 2,280 | 1,322 | 1.72× |
| Semantic Scholar Small (minified) | 10,637 | 3,831 | 2.78× |
| Semantic Scholar Small (prettified) | 11,047 | 2,879 | 3.84× |
| Twitter Small (minified) | 10,613 | 3,931 | 2.70× |
| Twitter Small (prettified) | 11,113 | 3,152 | 3.53× |
| Update Center Small (minified) | 12,839 | 5,139 | 2.50× |
| Update Center Small (prettified) | 13,070 | 3,967 | 3.30× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
|---|---|---|---|---|
| Minify | 5,925 | 1,912 | 6,690 | 0.89× |
| Prettify | 2,456 | 2,381 | 672 | 1.03× |

#### Android / GCC 16.2 (Pixel 10, SVE2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
|---|---|---|---|---|
| Bool | 2,014 | 479 | 1,461 | 1.38× |
| Double | 742 | 711 | 666 | 1.04× |
| Int64 | 1,367 | 424 | 1,019 | 1.34× |
| String | 3,607 | 2,009 | 2,682 | 1.34× |
| Uint64 | 1,556 | 421 | 1,128 | 1.38× |
| Apache Builds (minified) | 12,976 | 3,077 | 12,630 | 1.03× |
| Apache Builds (prettified) | 14,229 | 3,131 | 424 | 4.54× |
| Canada (minified) | 1,132 | 1,237 | 1,528 | 0.74× |
| Canada (prettified) | 2,789 (n/c) | 2,626 | 257 | 1.06× |
| CitmCatalog (minified) | 7,886 | 2,387 | 8,468 | 0.93× |
| CitmCatalog (prettified) | 12,687 | 3,575 | 314 | 3.55× |
| Discord (minified) | 11,686 | 2,744 | 10,897 | 1.07× |
| Discord (prettified) | 12,921 | 2,808 | 393 | 4.60× |
| Github Events (minified) | 12,866 | 4,818 | 12,546 | 1.03× |
| Github Events (prettified) | 13,681 | 4,084 | 507 | 3.35× |
| Google Maps Response (minified) | 9,236 | 1,971 | 9,455 | 0.98× |
| Google Maps Response (prettified) | 13,588 | 3,272 | 349 | 4.15× |
| Instruments (minified) | 13,874 | 2,595 | 12,766 | 1.09× |
| Instruments (prettified) | 15,524 | 2,932 | 348 | 5.29× |
| Marine IK (minified) | 1,682 | 680 | 1,042 | 1.61× |
| Marine IK (prettified) | 5,608 | 2,461 | 227 | 2.28× |
| Mesh (minified) | 1,263 | 961 | 1,594 | 0.79× |
| Mesh (prettified) | 2,291 | 1,492 | 172 | 1.54× |
| Semantic Scholar (minified) | 4,823 | 3,541 | 4,418 | 1.09× |
| Semantic Scholar (prettified) | 3,370 | 3,147 | 222 | 1.07× |
| Twitter (minified) | 14,158 | 4,865 | 11,705 | 1.21× |
| Twitter (prettified) | 8,700 | 4,347 | 418 | 2.00× |
| Update Center (minified) | 10,936 | 3,787 | 10,220 | 1.07× |
| Update Center (prettified) | 5,916 | 3,589 | 366 | 1.65× |
| Apache Builds Small (minified) | 9,087 | 2,787 | 8,324 | 1.09× |
| Apache Builds Small (prettified) | 10,353 | 2,787 | 386 | 3.71× |
| Canada Small (minified) | 1,224 | 1,270 | 1,568 | 0.78× |
| Canada Small (prettified) | 3,087 | 2,571 | 296 | 1.20× |
| CitmCatalog Small (minified) | 7,882 | 2,362 | 8,034 | 0.98× |
| CitmCatalog Small (prettified) | 11,144 | 2,990 | 347 | 3.73× |
| Discord Small (minified) | 10,113 | 2,935 | 9,649 | 1.05× |
| Discord Small (prettified) | 11,256 | 2,732 | 392 | 4.12× |
| Github Events Small (minified) | 9,816 | 3,587 | 9,265 | 1.06× |
| Github Events Small (prettified) | 10,929 | 3,152 | 423 | 3.47× |
| Google Maps Response Small (minified) | 8,598 | 1,940 | 8,389 | 1.02× |
| Google Maps Response Small (prettified) | 13,362 | 3,137 | 336 | 4.26× |
| Instruments Small (minified) | 12,282 | 2,587 | 11,616 | 1.06× |
| Instruments Small (prettified) | 14,557 | 2,930 | 362 | 4.97× |
| Marine IK Small (minified) | 2,399 | 922 | 1,467 | 1.64× |
| Marine IK Small (prettified) | 7,052 | 2,949 | 309 | 2.39× |
| Mesh Small (minified) | 1,304 | 894 | 1,400 | 0.93× |
| Mesh Small (prettified) | 2,506 | 1,440 | 218 | 1.74× |
| Semantic Scholar Small (minified) | 11,236 | 3,898 | 10,788 | 1.04× |
| Semantic Scholar Small (prettified) | 12,067 | 3,602 | 424 | 3.35× |
| Twitter Small (minified) | 10,961 | 3,949 | 9,741 | 1.13× |
| Twitter Small (prettified) | 11,998 | 3,660 | 430 | 3.28× |
| Update Center Small (minified) | 13,966 | 5,603 | 13,401 | 1.04× |
| Update Center Small (prettified) | 14,344 | 4,615 | 543 | 3.11× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
|---|---|---|---|---|
| Minify | 6,822 | 1,631 | 6,566 | 1.04× |
| Prettify | 2,832 | 2,564 | 1,763 | 1.10× |

## Limitations

- **Registration:** every type needs a `jsonifier::core<T>` specialization. If you want 100% registration-free serializing and are willing to use GCC, use Glaze or simdjson. On Clang and MSVC, use Glaze, which does it there for aggregate structs.
- **Large strings:** a string that is passed to `serializeJson` on its own reserves about 6 times its length.
- **Excluded keys:** types with `jsonifierExcludedKeys` look up every member in a set at runtime.
- **Big-endian:** untested.

## Dedication

This paper is dedicated to Sonny Moore (Skrillex), for showing what it looks like when someone's vocation is also their resting state.

## References

1. Nihilai Collective Corp. "CAFBERIHT." Nihilai Collective Corp, 2026. https://nihilai-collective.net/cafberiht
2. memcpy-decomp benchmark harness. https://github.com/nihilai-collective/memcpy-decomp
3. Nihilai Collective Corp. "Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier." Nihilai Collective Corp, 2026.
4. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
5. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
6. Glaze. https://github.com/stephenberry/glaze
7. simdjson. https://github.com/simdjson/simdjson
8. BenchmarkSuite. https://github.com/nihilai-collective/benchmarksuite
9. zmij, by Victor Zverovich. https://github.com/vitaut/zmij
