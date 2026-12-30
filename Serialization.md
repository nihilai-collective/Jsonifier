# Jsonifier Serialization: Design and Performance

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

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

On the Bool test, Jsonifier leads Glaze by 6.06–58.92× freshly allocated on the five AVX2 and NEON builds.

### Strings

Strings under 16 bytes are loaded 16 bytes at a time, which can read past the end of the string, but never into the next 4 KiB page. Part of our string copying is sampled from simdjson [7].

### Integers

Digits are copied from a table, up to 4 at a time. The idea for this version of our original 4-digit algorithm came from simdjson [7].

With the string reused, Jsonifier leads the fastest other library on all five AVX2 and NEON builds, by 1.32× to 6.31× on Int64 and by 1.35× to 4.34× on Uint64.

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

Across eleven builds, Jsonifier was fastest in 578 of 605 write tests with freshly allocated strings, tied 15 and lost 12. With the output string reused, it was fastest in 583, tied 9 and lost 13. On the five AVX2 and NEON builds, that was 259 of 275 freshly allocated and 261 reused. Linux / Clang and Linux / GCC won all 55 tests in both runs.

Each build runs 55 write tests: five single-value tests, twelve corpus documents in minified and prettified form, "Small" copies of the same documents (at most 5 KiB minified) in both forms, and the Minify and Prettify tests, which reformat existing JSON text.

These results come from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [4] sweep of December 29 and 30, 2026, with Jsonifier [d95b7fa](https://github.com/nihilai-collective/jsonifier/commit/d95b7fa) [5], Glaze [ee58258](https://github.com/stephenberry/glaze/commit/ee58258b) [6], simdjson [3473141](https://github.com/simdjson/simdjson/commit/347314131) [7] and BenchmarkSuite [58bec3d](https://github.com/nihilai-collective/benchmarksuite/commit/58bec3d) [8] on every build. `simdjson (reflection)` is simdjson 5's C++26 `to_json`, which only runs on GCC, because it needs P2996 reflection.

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
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 44 | 7 | 4 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 51 | 3 | 1 |
| **Total** | **275** | **259** | **10** | **6** |

Every table is in MiB/s. Lead is Jsonifier's throughput divided by the fastest other library's, so a value under 1 is a loss.

### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 515 | 85 (n/c) | 6.06× |
| Double | 302 | 165 | 1.83× |
| Int64 | 291 | 76 (n/c) | 3.83× |
| String | 781 (n/c) | 561 (n/c) | 1.39× |
| Uint64 | 318 | 59 | 5.35× |
| Apache Builds (minified) | 12,696 | 3,824 | 3.32× |
| Apache Builds (prettified) | 11,272 | 4,724 | 2.39× |
| Canada (minified) | 1,191 | 800 | 1.49× |
| Canada (prettified) | 2,676 | 1,396 | 1.92× |
| CitmCatalog (minified) | 9,513 | 3,913 | 2.43× |
| CitmCatalog (prettified) | 3,775 | 1,845 | 2.05× |
| Discord (minified) | 10,773 | 4,030 | 2.67× |
| Discord (prettified) | 10,322 | 3,729 | 2.77× |
| Github Events (minified) | 11,363 | 5,061 | 2.25× |
| Github Events (prettified) | 9,650 | 3,282 | 2.94× |
| Google Maps Response (minified) | 10,018 | 3,542 | 2.83× |
| Google Maps Response (prettified) | 12,831 | 5,414 | 2.37× |
| Instruments (minified) | 13,842 | 3,656 | 3.79× |
| Instruments (prettified) | 13,543 | 4,198 (n/c) | 3.23× |
| Marine IK (minified) | 1,419 | 551 | 2.58× |
| Marine IK (prettified) | 3,288 | 1,280 (n/c) | 2.57× |
| Mesh (minified) | 1,397 | 848 | 1.65× |
| Mesh (prettified) | 1,910 | 1,416 | 1.35× |
| Semantic Scholar (minified) | 3,871 (n/c) | 1,399 | 2.77× |
| Semantic Scholar (prettified) | 2,303 (n/c) | 1,605 | 1.43× |
| Twitter (minified) | 14,789 | 4,835 | 3.06× |
| Twitter (prettified) | 7,291 | 1,637 | 4.45× |
| Update Center (minified) | 3,622 | 1,581 | 2.29× |
| Update Center (prettified) | 3,308 | 1,828 | 1.81× |
| Apache Builds Small (minified) | 7,521 (n/c) | 3,775 | 1.99× |
| Apache Builds Small (prettified) | 9,190 | 3,912 | 2.35× |
| Canada Small (minified) | 1,626 | 1,191 | 1.36× |
| Canada Small (prettified) | 4,619 | 2,996 | 1.54× |
| CitmCatalog Small (minified) | 8,197 | 3,547 | 2.31× |
| CitmCatalog Small (prettified) | 8,069 | 4,300 | 1.88× |
| Discord Small (minified) | 9,264 | 3,723 | 2.49× |
| Discord Small (prettified) | 7,518 | 3,663 (n/c) | 2.05× |
| Github Events Small (minified) | 9,849 | 4,007 | 2.46× |
| Github Events Small (prettified) | 8,808 | 4,205 | 2.09× |
| Google Maps Response Small (minified) | 9,793 | 3,519 | 2.78× |
| Google Maps Response Small (prettified) | 12,345 | 4,840 | 2.55× |
| Instruments Small (minified) | 12,256 | 3,987 | 3.07× |
| Instruments Small (prettified) | 10,501 | 3,039 (n/c) | 3.46× |
| Marine IK Small (minified) | 2,462 | 914 | 2.70× |
| Marine IK Small (prettified) | 7,216 | 3,035 | 2.38× |
| Mesh Small (minified) | 1,772 (n/c) | 880 | 2.01× |
| Mesh Small (prettified) | 2,621 | 1,726 | 1.52× |
| Semantic Scholar Small (minified) | 12,130 | 4,516 | 2.69× |
| Semantic Scholar Small (prettified) | 8,474 | 5,102 | 1.66× |
| Twitter Small (minified) | 10,490 | 4,595 | 2.28× |
| Twitter Small (prettified) | 7,194 | 3,411 | 2.11× |
| Update Center Small (minified) | 10,717 | 5,529 | 1.94× |
| Update Center Small (prettified) | 10,037 | 5,343 | 1.88× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,146 | 1,766 | 10,490 | 1.16× |
| Prettify | 2,187 | 2,769 | 1,478 | 0.79× |

### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,028 | 34 | 58.92× |
| Double | 487 | 91 | 5.33× |
| Int64 | 804 | 44 | 18.27× |
| String | 2,066 | 1,648 | 1.25× |
| Uint64 | 921 | 220 | 4.18× |
| Apache Builds (minified) | 18,642 | 5,421 | 3.44× |
| Apache Builds (prettified) | 18,979 | 5,411 | 3.51× |
| Canada (minified) | 1,746 | 969 | 1.80× |
| Canada (prettified) | 4,547 | 3,334 | 1.36× |
| CitmCatalog (minified) | 10,719 | 5,089 | 2.11× |
| CitmCatalog (prettified) | 13,036 | 5,439 | 2.40× |
| Discord (minified) | 15,234 | 4,988 | 3.05× |
| Discord (prettified) | 16,404 | 4,176 | 3.93× |
| Github Events (minified) | 17,051 | 5,166 | 3.30× |
| Github Events (prettified) | 16,119 | 4,254 | 3.79× |
| Google Maps Response (minified) | 11,486 | 3,954 | 2.90× |
| Google Maps Response (prettified) | 16,196 | 5,261 | 3.08× |
| Instruments (minified) | 16,339 | 4,894 | 3.34× |
| Instruments (prettified) | 18,252 | 4,953 | 3.68× |
| Marine IK (minified) | 2,009 | 641 | 3.13× |
| Marine IK (prettified) | 7,359 | 3,113 | 2.36× |
| Mesh (minified) | 1,944 | 950 | 2.05× |
| Mesh (prettified) | 3,328 | 1,700 | 1.96× |
| Semantic Scholar (minified) | 11,554 | 3,793 | 3.05× |
| Semantic Scholar (prettified) | 4,995 | 3,821 | 1.31× |
| Twitter (minified) | 20,500 | 6,280 | 3.26× |
| Twitter (prettified) | 10,119 | 4,791 | 2.11× |
| Update Center (minified) | 15,519 | 3,182 | 4.88× |
| Update Center (prettified) | 4,242 | 3,522 | 1.20× |
| Apache Builds Small (minified) | 8,788 | 3,492 | 2.52× |
| Apache Builds Small (prettified) | 8,728 | 3,555 | 2.46× |
| Canada Small (minified) | 1,822 | 1,002 | 1.82× |
| Canada Small (prettified) | 4,623 | 3,369 | 1.37× |
| CitmCatalog Small (minified) | 7,566 | 2,712 | 2.79× |
| CitmCatalog Small (prettified) | 10,324 | 3,371 | 3.06× |
| Discord Small (minified) | 8,199 | 2,858 | 2.87× |
| Discord Small (prettified) | 9,586 | 2,230 | 4.30× |
| Github Events Small (minified) | 9,778 | 4,068 | 2.40× |
| Github Events Small (prettified) | 10,409 | 3,384 | 3.08× |
| Google Maps Response Small (minified) | 10,222 | 3,393 | 3.01× |
| Google Maps Response Small (prettified) | 16,686 | 4,391 | 3.80× |
| Instruments Small (minified) | 12,629 | 2,457 | 5.14× |
| Instruments Small (prettified) | 13,144 | 2,733 | 4.81× |
| Marine IK Small (minified) | 2,191 | 753 | 2.91× |
| Marine IK Small (prettified) | 7,538 | 3,289 | 2.29× |
| Mesh Small (minified) | 1,853 | 817 | 2.27× |
| Mesh Small (prettified) | 3,309 | 1,502 | 2.20× |
| Semantic Scholar Small (minified) | 9,669 | 4,745 | 2.04× |
| Semantic Scholar Small (prettified) | 12,288 | 3,659 | 3.36× |
| Twitter Small (minified) | 9,309 | 4,104 | 2.27× |
| Twitter Small (prettified) | 10,262 | 3,120 | 3.29× |
| Update Center Small (minified) | 13,182 | 5,540 | 2.38× |
| Update Center Small (prettified) | 14,570 | 3,983 | 3.66× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,020 | 2,598 | 11,000 | 1.18× |
| Prettify | 4,425 | 4,000 | 2,536 | 1.11× |

### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,405 | 32 (n/c) | 262 | 5.36× |
| Double | 499 | 89 | 417 | 1.20× |
| Int64 | 1,041 | 42 | 269 | 3.87× |
| String | 1,942 | 1,786 | 1,644 | 1.09× |
| Uint64 | 1,183 | 244 | 265 | 4.47× |
| Apache Builds (minified) | 22,364 | 7,867 | 16,802 | 1.33× |
| Apache Builds (prettified) | 22,192 | 7,237 | 624 | 3.07× |
| Canada (minified) | 1,801 | 1,478 | 1,622 | 1.11× |
| Canada (prettified) | 4,611 | 3,380 | 452 | 1.36× |
| CitmCatalog (minified) | 13,397 | 6,035 | 12,781 | 1.05× |
| CitmCatalog (prettified) | 15,462 | 5,705 | 588 | 2.71× |
| Discord (minified) | 15,517 | 6,027 | 13,595 | 1.14× |
| Discord (prettified) | 17,680 | 6,025 | 519 | 2.93× |
| Github Events (minified) | 15,504 | 7,041 | 13,396 | 1.16× |
| Github Events (prettified) | 15,030 | 4,623 | 675 | 3.25× |
| Google Maps Response (minified) | 14,074 | 4,643 | 11,277 | 1.25× |
| Google Maps Response (prettified) | 18,184 | 6,737 | 533 | 2.70× |
| Instruments (minified) | 18,077 | 5,704 | 17,646 | 1.02× |
| Instruments (prettified) | 19,594 | 5,561 | 478 | 3.52× |
| Marine IK (minified) | 2,097 | 973 | 1,406 | 1.49× |
| Marine IK (prettified) | 7,854 | 3,126 | 448 | 2.51× |
| Mesh (minified) | 1,981 | 1,508 | 1,906 | 1.04× |
| Mesh (prettified) | 3,349 | 2,439 | 360 | 1.37× |
| Semantic Scholar (minified) | 11,704 | 4,332 | 3,183 | 2.70× |
| Semantic Scholar (prettified) | 5,392 | 4,108 | 310 | 1.31× |
| Twitter (minified) | 19,558 | 7,497 | 13,883 | 1.41× |
| Twitter (prettified) | 10,982 | 5,238 | 543 | 2.10× |
| Update Center (minified) | 15,562 | 3,411 | 10,398 | 1.50× |
| Update Center (prettified) | 4,554 | 3,721 | 496 | 1.22× |
| Apache Builds Small (minified) | 10,283 | 4,105 | 7,522 | 1.37× |
| Apache Builds Small (prettified) | 7,372 | 4,505 | 539 | 1.64× |
| Canada Small (minified) | 1,974 | 1,472 | 1,746 | 1.13× |
| Canada Small (prettified) | 4,799 | 3,467 | 462 | 1.38× |
| CitmCatalog Small (minified) | 8,704 | 3,123 | 7,966 | 1.09× |
| CitmCatalog Small (prettified) | 11,498 | 3,005 | 510 | 3.83× |
| Discord Small (minified) | 7,111 | 3,717 | 6,282 | 1.13× |
| Discord Small (prettified) | 12,148 | 3,145 | 498 | 3.86× |
| Github Events Small (minified) | 9,747 | 5,017 | 7,115 | 1.37× |
| Github Events Small (prettified) | 9,817 | 3,466 | 554 | 2.83× |
| Google Maps Response Small (minified) | 11,393 | 3,617 | 9,617 | 1.18× |
| Google Maps Response Small (prettified) | 17,455 | 5,530 | 513 | 3.16× |
| Instruments Small (minified) | 15,984 | 3,747 | 12,133 | 1.32× |
| Instruments Small (prettified) | 13,153 | 3,515 | 511 | 3.74× |
| Marine IK Small (minified) | 2,017 | 1,197 | 1,892 | 1.07× |
| Marine IK Small (prettified) | 8,417 | 3,390 | 555 | 2.48× |
| Mesh Small (minified) | 1,854 | 1,177 | 1,608 | 1.15× |
| Mesh Small (prettified) | 3,147 | 1,807 | 313 | 1.74× |
| Semantic Scholar Small (minified) | 9,063 | 5,117 | 8,094 | 1.12× |
| Semantic Scholar Small (prettified) | 12,348 | 3,528 | 543 | 3.50× |
| Twitter Small (minified) | 9,338 | 5,793 | 7,430 | 1.26× |
| Twitter Small (prettified) | 10,165 | 3,155 | 555 | 3.22× |
| Update Center Small (minified) | 16,006 | 5,900 | 13,686 | 1.17× |
| Update Center Small (prettified) | 15,437 | 4,234 | 699 | 3.65× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,089 | 2,644 | 11,072 | 1.18× |
| Prettify | 3,782 | 3,562 | 2,680 | 1.06× |

### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,182 | 46 | 174 | 6.77× |
| Double | 338 | 110 | 286 | 1.18× |
| Int64 | 776 | 42 (n/c) | 179 (n/c) | 4.33× |
| String | 870 (n/c) | 475 (n/c) | 706 (n/c) | 1.23× |
| Uint64 | 1,001 | 38 | 170 (n/c) | 5.88× |
| Apache Builds (minified) | 13,722 | 4,444 | 8,099 | 1.69× |
| Apache Builds (prettified) | 13,376 | 3,546 | 365 | 3.77× |
| Canada (minified) | 1,173 (n/c) | 1,094 (n/c) | 1,772 | 0.66× |
| Canada (prettified) | 3,798 (n/c) | 2,800 | 348 | 1.36× |
| CitmCatalog (minified) | 9,281 | 1,781 | 9,103 | 1.02× |
| CitmCatalog (prettified) | 10,800 (n/c) | 3,449 | 351 (n/c) | 3.13× |
| Discord (minified) | 11,594 | 2,296 | 9,592 | 1.21× |
| Discord (prettified) | 12,733 | 2,244 (n/c) | 336 | 5.67× |
| Github Events (minified) | 11,008 | 2,945 | 10,865 | 1.01× |
| Github Events (prettified) | 9,526 | 3,166 | 364 | 3.01× |
| Google Maps Response (minified) | 9,645 | 1,684 | 9,640 | 1.00× |
| Google Maps Response (prettified) | 15,873 | 4,199 | 369 | 3.78× |
| Instruments (minified) | 12,793 | 1,729 | 11,816 | 1.08× |
| Instruments (prettified) | 14,133 | 2,155 | 357 | 6.56× |
| Marine IK (minified) | 1,261 | 790 | 1,231 | 1.02× |
| Marine IK (prettified) | 4,194 (n/c) | 2,119 (n/c) | 325 (n/c) | 1.98× |
| Mesh (minified) | 1,469 | 898 | 1,727 (n/c) | 0.85× |
| Mesh (prettified) | 2,732 (n/c) | 1,372 | 254 | 1.99× |
| Semantic Scholar (minified) | 4,591 (n/c) | 2,692 (n/c) | 4,146 (n/c) | 1.11× |
| Semantic Scholar (prettified) | 3,499 (n/c) | 2,530 (n/c) | 353 (n/c) | 1.38× |
| Twitter (minified) | 13,820 | 3,246 | 10,014 | 1.38× |
| Twitter (prettified) | 8,963 | 3,120 | 294 | 2.87× |
| Update Center (minified) | 10,718 | 2,389 | 8,805 | 1.22× |
| Update Center (prettified) | 4,395 | 2,751 | 367 (n/c) | 1.60× |
| Apache Builds Small (minified) | 7,444 (n/c) | 3,037 | 7,422 | 1.00× |
| Apache Builds Small (prettified) | 6,620 (n/c) | 2,173 (n/c) | 318 (n/c) | 3.05× |
| Canada Small (minified) | 1,473 | 1,231 | 1,775 | 0.83× |
| Canada Small (prettified) | 4,710 | 2,663 | 353 | 1.77× |
| CitmCatalog Small (minified) | 7,155 | 1,636 | 8,004 (n/c) | 0.89× |
| CitmCatalog Small (prettified) | 11,958 | 2,321 | 349 | 5.15× |
| Discord Small (minified) | 10,230 (n/c) | 2,157 | 8,471 | 1.21× |
| Discord Small (prettified) | 12,098 | 2,290 | 337 | 5.28× |
| Github Events Small (minified) | 9,285 | 2,716 | 8,075 (n/c) | 1.15× |
| Github Events Small (prettified) | 11,189 (n/c) | 2,738 | 351 | 4.09× |
| Google Maps Response Small (minified) | 8,794 | 1,669 | 8,553 | 1.03× |
| Google Maps Response Small (prettified) | 15,732 | 3,402 | 384 | 4.62× |
| Instruments Small (minified) | 11,554 | 1,487 | 11,986 | 0.96× |
| Instruments Small (prettified) | 15,029 | 2,051 | 338 | 7.33× |
| Marine IK Small (minified) | 1,949 (n/c) | 789 | 1,841 | 1.06× |
| Marine IK Small (prettified) | 6,411 | 2,507 | 348 (n/c) | 2.56× |
| Mesh Small (minified) | 1,502 | 849 | 1,649 | 0.91× |
| Mesh Small (prettified) | 2,676 | 1,258 | 227 | 2.13× |
| Semantic Scholar Small (minified) | 10,667 | 2,519 | 9,444 (n/c) | 1.13× |
| Semantic Scholar Small (prettified) | 12,207 (n/c) | 3,184 | 393 (n/c) | 3.83× |
| Twitter Small (minified) | 9,351 (n/c) | 3,197 | 8,311 (n/c) | 1.13× |
| Twitter Small (prettified) | 10,086 (n/c) | 2,584 | 397 | 3.90× |
| Update Center Small (minified) | 11,103 | 3,737 | 11,598 | 0.96× |
| Update Center Small (prettified) | 16,059 | 3,710 | 425 | 4.33× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,389 (n/c) | 1,329 | 5,994 | 1.07× |
| Prettify | 2,795 | 1,859 | 1,345 (n/c) | 1.50× |

### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,010 | 45 | 44.88× |
| Double | 315 | 121 (n/c) | 2.61× |
| Int64 | 528 (n/c) | 40 | 13.16× |
| String | 757 | 461 (n/c) | 1.64× |
| Uint64 | 565 (n/c) | 48 (n/c) | 11.86× |
| Apache Builds (minified) | 10,690 | 2,403 | 4.45× |
| Apache Builds (prettified) | 9,724 | 3,174 | 3.06× |
| Canada (minified) | 492 | 1,131 (n/c) | 0.44× |
| Canada (prettified) | 2,631 (n/c) | 1,919 | 1.37× |
| CitmCatalog (minified) | 6,648 | 1,614 (n/c) | 4.12× |
| CitmCatalog (prettified) | 9,369 (n/c) | 3,600 | 2.60× |
| Discord (minified) | 10,763 | 2,753 | 3.91× |
| Discord (prettified) | 10,148 | 2,318 (n/c) | 4.38× |
| Github Events (minified) | 12,752 | 3,838 | 3.32× |
| Github Events (prettified) | 11,904 | 2,928 (n/c) | 4.07× |
| Google Maps Response (minified) | 8,215 | 1,824 | 4.50× |
| Google Maps Response (prettified) | 11,372 (n/c) | 1,963 | 5.79× |
| Instruments (minified) | 10,107 | 2,067 | 4.89× |
| Instruments (prettified) | 8,406 (n/c) | 2,292 | 3.67× |
| Marine IK (minified) | 1,053 (n/c) | 507 (n/c) | 2.08× |
| Marine IK (prettified) | 4,307 (n/c) | 1,726 | 2.49× |
| Mesh (minified) | 928 (n/c) | 906 | 1.02× |
| Mesh (prettified) | 2,235 | 1,338 (n/c) | 1.67× |
| Semantic Scholar (minified) | 5,963 | 3,098 | 1.92× |
| Semantic Scholar (prettified) | 3,078 | 3,112 | 0.99× |
| Twitter (minified) | 8,561 | 3,747 | 2.28× |
| Twitter (prettified) | 8,033 | 3,552 (n/c) | 2.26× |
| Update Center (minified) | 7,703 | 2,101 | 3.67× |
| Update Center (prettified) | 2,584 (n/c) | 2,256 (n/c) | 1.15× |
| Apache Builds Small (minified) | 7,045 | 2,689 | 2.62× |
| Apache Builds Small (prettified) | 8,507 | 2,571 | 3.31× |
| Canada Small (minified) | 1,569 | 1,315 | 1.19× |
| Canada Small (prettified) | 2,355 (n/c) | 2,295 | 1.03× |
| CitmCatalog Small (minified) | 6,480 | 1,575 | 4.12× |
| CitmCatalog Small (prettified) | 10,332 | 2,532 | 4.08× |
| Discord Small (minified) | 9,007 | 2,654 | 3.39× |
| Discord Small (prettified) | 10,306 | 2,575 | 4.00× |
| Github Events Small (minified) | 8,397 | 2,990 | 2.81× |
| Github Events Small (prettified) | 9,409 | 2,760 | 3.41× |
| Google Maps Response Small (minified) | 6,738 (n/c) | 1,886 (n/c) | 3.57× |
| Google Maps Response Small (prettified) | 12,254 | 3,314 | 3.70× |
| Instruments Small (minified) | 9,089 | 1,819 | 5.00× |
| Instruments Small (prettified) | 11,805 | 2,380 | 4.96× |
| Marine IK Small (minified) | 2,106 | 913 | 2.31× |
| Marine IK Small (prettified) | 6,475 | 2,693 | 2.40× |
| Mesh Small (minified) | 1,428 (n/c) | 871 | 1.64× |
| Mesh Small (prettified) | 2,410 | 1,269 | 1.90× |
| Semantic Scholar Small (minified) | 9,438 | 1,281 (n/c) | 7.37× |
| Semantic Scholar Small (prettified) | 8,952 | 3,224 | 2.78× |
| Twitter Small (minified) | 8,516 | 3,362 | 2.53× |
| Twitter Small (prettified) | 9,793 | 2,738 | 3.58× |
| Update Center Small (minified) | 11,880 | 3,007 | 3.95× |
| Update Center Small (prettified) | 11,824 | 3,772 | 3.13× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,345 | 1,489 | 6,075 (n/c) | 1.04× |
| Prettify | 2,344 | 1,916 | 1,548 | 1.22× |

### Reused output strings

With the string's capacity kept across iterations, Jsonifier is fastest in 261 of the 275 write tests, ties 7 and loses 7. The losses and ties are listed in *Losses and ties* below.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 44 | 7 | 4 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 53 | 0 | 2 |
| **Total** | **275** | **261** | **7** | **7** |

#### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,200 | 356 (n/c) | 6.19× |
| Double | 813 | 557 | 1.46× |
| Int64 | 591 | 301 | 1.97× |
| String | 3,785 | 2,059 | 1.84× |
| Uint64 | 714 | 314 | 2.27× |
| Apache Builds (minified) | 12,187 | 4,239 | 2.87× |
| Apache Builds (prettified) | 11,542 | 4,784 | 2.41× |
| Canada (minified) | 1,536 | 1,076 | 1.43× |
| Canada (prettified) | 4,032 | 3,160 | 1.28× |
| CitmCatalog (minified) | 9,733 | 4,488 | 2.17× |
| CitmCatalog (prettified) | 10,836 | 7,035 | 1.54× |
| Discord (minified) | 11,088 | 4,775 | 2.32× |
| Discord (prettified) | 10,658 | 4,379 | 2.43× |
| Github Events (minified) | 12,066 | 5,527 | 2.18× |
| Github Events (prettified) | 10,177 | 3,819 | 2.66× |
| Google Maps Response (minified) | 11,212 | 4,036 | 2.78× |
| Google Maps Response (prettified) | 13,658 | 6,365 (n/c) | 2.15× |
| Instruments (minified) | 13,468 | 4,190 | 3.21× |
| Instruments (prettified) | 13,452 | 4,958 | 2.71× |
| Marine IK (minified) | 1,810 | 695 | 2.60× |
| Marine IK (prettified) | 6,342 | 3,139 | 2.02× |
| Mesh (minified) | 1,776 | 1,100 | 1.61× |
| Mesh (prettified) | 2,669 | 2,003 | 1.33× |
| Semantic Scholar (minified) | 8,886 | 4,222 | 2.10× |
| Semantic Scholar (prettified) | 6,916 | 4,203 | 1.65× |
| Twitter (minified) | 14,607 | 5,466 | 2.67× |
| Twitter (prettified) | 6,882 | 3,168 | 2.17× |
| Update Center (minified) | 10,129 | 3,330 | 3.04× |
| Update Center (prettified) | 3,344 | 3,556 | 0.94× |
| Apache Builds Small (minified) | 11,003 | 4,243 | 2.59× |
| Apache Builds Small (prettified) | 10,649 | 4,586 | 2.32× |
| Canada Small (minified) | 1,629 | 1,266 | 1.29× |
| Canada Small (prettified) | 4,755 | 3,248 | 1.46× |
| CitmCatalog Small (minified) | 9,494 | 4,251 | 2.23× |
| CitmCatalog Small (prettified) | 8,551 | 5,310 | 1.61× |
| Discord Small (minified) | 10,560 | 4,457 | 2.37× |
| Discord Small (prettified) | 8,245 | 3,729 | 2.21× |
| Github Events Small (minified) | 12,585 | 5,793 | 2.17× |
| Github Events Small (prettified) | 10,345 | 5,359 | 1.93× |
| Google Maps Response Small (minified) | 10,508 | 4,002 | 2.63× |
| Google Maps Response Small (prettified) | 14,166 | 6,463 | 2.19× |
| Instruments Small (minified) | 13,483 | 3,364 (n/c) | 4.01× |
| Instruments Small (prettified) | 11,071 | 3,274 | 3.38× |
| Marine IK Small (minified) | 2,830 | 1,018 | 2.78× |
| Marine IK Small (prettified) | 7,591 | 3,350 | 2.27× |
| Mesh Small (minified) | 1,886 | 1,027 | 1.84× |
| Mesh Small (prettified) | 3,115 | 1,920 | 1.62× |
| Semantic Scholar Small (minified) | 14,487 | 6,613 (n/c) | 2.19× |
| Semantic Scholar Small (prettified) | 11,317 | 6,170 | 1.83× |
| Twitter Small (minified) | 12,353 | 5,499 | 2.25× |
| Twitter Small (prettified) | 8,146 | 4,096 (n/c) | 1.99× |
| Update Center Small (minified) | 16,437 | 6,884 | 2.39× |
| Update Center Small (prettified) | 13,896 | 6,673 | 2.08× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,377 | 1,772 | 10,627 | 1.16× |
| Prettify | 3,519 | 2,833 | 1,445 | 1.24× |

#### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 5,893 | 571 | 10.32× |
| Double | 970 | 804 | 1.21× |
| Int64 | 1,222 | 500 | 2.44× |
| String | 6,126 | 2,871 | 2.13× |
| Uint64 | 1,306 | 507 | 2.57× |
| Apache Builds (minified) | 18,616 | 6,104 | 3.05× |
| Apache Builds (prettified) | 19,630 | 5,947 | 3.30× |
| Canada (minified) | 1,751 | 1,019 | 1.72× |
| Canada (prettified) | 4,617 | 3,963 | 1.17× |
| CitmCatalog (minified) | 10,823 | 5,832 | 1.86× |
| CitmCatalog (prettified) | 14,554 | 7,122 | 2.04× |
| Discord (minified) | 15,485 | 5,654 | 2.74× |
| Discord (prettified) | 16,552 | 4,679 | 3.54× |
| Github Events (minified) | 17,411 | 6,097 | 2.86× |
| Github Events (prettified) | 16,393 | 5,133 | 3.19× |
| Google Maps Response (minified) | 12,640 | 4,572 | 2.76× |
| Google Maps Response (prettified) | 16,782 | 5,733 | 2.93× |
| Instruments (minified) | 16,429 | 5,539 | 2.97× |
| Instruments (prettified) | 18,503 | 5,666 | 3.27× |
| Marine IK (minified) | 2,015 | 665 | 3.03× |
| Marine IK (prettified) | 7,422 | 4,135 | 1.79× |
| Mesh (minified) | 1,949 | 981 | 1.99× |
| Mesh (prettified) | 3,334 | 1,770 | 1.88× |
| Semantic Scholar (minified) | 11,911 | 5,390 | 2.21× |
| Semantic Scholar (prettified) | 10,476 | 5,333 | 1.96× |
| Twitter (minified) | 20,162 | 7,151 | 2.82× |
| Twitter (prettified) | 10,247 | 5,968 | 1.72× |
| Update Center (minified) | 15,754 | 3,860 | 4.08× |
| Update Center (prettified) | 4,227 | 4,069 | 1.04× |
| Apache Builds Small (minified) | 12,208 | 3,712 | 3.29× |
| Apache Builds Small (prettified) | 13,271 | 3,680 | 3.61× |
| Canada Small (minified) | 1,888 | 1,028 | 1.84× |
| Canada Small (prettified) | 5,088 | 3,833 | 1.33× |
| CitmCatalog Small (minified) | 8,379 | 2,944 | 2.85× |
| CitmCatalog Small (prettified) | 10,796 | 3,674 | 2.94× |
| Discord Small (minified) | 11,874 | 3,273 | 3.63× |
| Discord Small (prettified) | 12,230 | 2,499 | 4.89× |
| Github Events Small (minified) | 12,311 | 4,372 | 2.82× |
| Github Events Small (prettified) | 11,810 | 3,991 | 2.96× |
| Google Maps Response Small (minified) | 11,275 | 3,549 | 3.18× |
| Google Maps Response Small (prettified) | 17,330 | 5,466 | 3.17× |
| Instruments Small (minified) | 13,866 | 2,778 | 4.99× |
| Instruments Small (prettified) | 15,724 | 3,114 | 5.05× |
| Marine IK Small (minified) | 2,393 | 843 | 2.84× |
| Marine IK Small (prettified) | 7,709 | 3,915 | 1.97× |
| Mesh Small (minified) | 1,908 | 835 | 2.28× |
| Mesh Small (prettified) | 3,359 | 1,636 | 2.05× |
| Semantic Scholar Small (minified) | 14,023 | 5,607 | 2.50× |
| Semantic Scholar Small (prettified) | 13,855 | 4,271 | 3.24× |
| Twitter Small (minified) | 10,955 | 4,006 | 2.73× |
| Twitter Small (prettified) | 11,612 | 3,627 | 3.20× |
| Update Center Small (minified) | 17,350 | 7,306 | 2.37× |
| Update Center Small (prettified) | 15,373 | 5,848 | 2.63× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,077 | 2,597 | 11,088 | 1.18× |
| Prettify | 4,403 | 3,998 | 2,538 | 1.10× |

#### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,296 | 930 | 1,582 | 1.45× |
| Double | 1,040 | 847 | 753 | 1.23× |
| Int64 | 1,751 | 784 | 1,315 | 1.33× |
| String | 5,549 | 3,616 | 4,307 | 1.29× |
| Uint64 | 1,923 | 793 | 1,424 | 1.35× |
| Apache Builds (minified) | 22,958 | 9,517 | 17,230 | 1.33× |
| Apache Builds (prettified) | 22,718 | 8,191 | 623 | 2.77× |
| Canada (minified) | 1,810 | 1,562 | 1,614 | 1.12× |
| Canada (prettified) | 4,666 | 4,012 | 450 | 1.16× |
| CitmCatalog (minified) | 13,487 | 7,184 | 12,699 | 1.06× |
| CitmCatalog (prettified) | 17,300 | 7,766 | 595 | 2.23× |
| Discord (minified) | 15,906 | 6,875 | 14,020 | 1.13× |
| Discord (prettified) | 17,986 | 7,019 | 523 | 2.56× |
| Github Events (minified) | 15,636 | 8,539 | 13,754 | 1.14× |
| Github Events (prettified) | 15,363 | 5,822 | 676 | 2.64× |
| Google Maps Response (minified) | 15,170 | 4,932 | 12,574 | 1.21× |
| Google Maps Response (prettified) | 20,874 | 7,545 | 521 | 2.77× |
| Instruments (minified) | 18,266 | 6,721 | 17,173 | 1.06× |
| Instruments (prettified) | 19,786 | 6,576 | 476 | 3.01× |
| Marine IK (minified) | 2,084 | 1,021 | 1,407 | 1.48× |
| Marine IK (prettified) | 8,002 | 4,114 | 445 | 1.95× |
| Mesh (minified) | 1,974 | 1,599 | 1,921 | 1.03× |
| Mesh (prettified) | 3,387 | 2,590 | 353 | 1.31× |
| Semantic Scholar (minified) | 11,656 | 6,473 | 8,902 | 1.31× |
| Semantic Scholar (prettified) | 10,506 | 5,915 | 447 | 1.78× |
| Twitter (minified) | 19,726 | 8,816 | 13,890 | 1.42× |
| Twitter (prettified) | 10,914 | 6,635 | 544 | 1.64× |
| Update Center (minified) | 15,768 | 4,207 | 10,264 | 1.54× |
| Update Center (prettified) | 4,624 | 4,349 | 489 | 1.06× |
| Apache Builds Small (minified) | 14,123 | 4,964 | 9,669 | 1.46× |
| Apache Builds Small (prettified) | 15,027 | 4,777 | 539 | 3.15× |
| Canada Small (minified) | 2,011 | 1,663 | 1,798 | 1.12× |
| Canada Small (prettified) | 4,908 | 4,033 | 459 | 1.22× |
| CitmCatalog Small (minified) | 10,191 | 4,135 | 8,523 | 1.20× |
| CitmCatalog Small (prettified) | 12,383 | 3,545 | 516 | 3.49× |
| Discord Small (minified) | 11,943 | 4,830 | 9,583 | 1.25× |
| Discord Small (prettified) | 12,607 | 4,082 | 498 | 3.09× |
| Github Events Small (minified) | 11,820 | 6,279 | 8,516 | 1.39× |
| Github Events Small (prettified) | 11,620 | 4,555 | 555 | 2.55× |
| Google Maps Response Small (minified) | 12,731 | 4,244 | 10,911 | 1.17× |
| Google Maps Response Small (prettified) | 19,366 | 7,154 | 511 | 2.71× |
| Instruments Small (minified) | 17,480 | 4,633 | 13,489 | 1.30× |
| Instruments Small (prettified) | 16,750 | 3,009 | 504 | 5.57× |
| Marine IK Small (minified) | 2,098 | 1,313 | 1,892 | 1.11× |
| Marine IK Small (prettified) | 8,650 | 3,944 | 545 | 2.19× |
| Mesh Small (minified) | 2,035 | 1,206 | 1,703 | 1.20× |
| Mesh Small (prettified) | 3,301 | 2,061 | 313 | 1.60× |
| Semantic Scholar Small (minified) | 15,452 | 7,326 | 12,241 | 1.26× |
| Semantic Scholar Small (prettified) | 14,257 | 5,646 | 526 | 2.53× |
| Twitter Small (minified) | 10,711 | 6,499 | 8,503 | 1.26× |
| Twitter Small (prettified) | 11,093 | 4,167 | 555 | 2.66× |
| Update Center Small (minified) | 18,868 | 8,874 | 15,978 | 1.18× |
| Update Center Small (prettified) | 17,844 | 6,865 | 701 | 2.60× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,160 | 2,595 | 11,103 | 1.19× |
| Prettify | 3,757 | 3,580 | 2,708 | 1.05× |

#### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,703 | 175 | 1,084 | 1.57× |
| Double | 910 | 262 | 557 | 1.63× |
| Int64 | 1,141 | 156 | 862 (n/c) | 1.32× |
| String | 3,069 (n/c) | 1,412 (n/c) | 2,229 (n/c) | 1.38× |
| Uint64 | 1,338 | 151 (n/c) | 951 (n/c) | 1.41× |
| Apache Builds (minified) | 14,474 | 5,324 | 10,324 | 1.40× |
| Apache Builds (prettified) | 13,457 | 4,233 | 354 | 3.18× |
| Canada (minified) | 1,597 | 1,215 | 1,793 | 0.89× |
| Canada (prettified) | 3,736 | 3,004 | 358 (n/c) | 1.24× |
| CitmCatalog (minified) | 7,978 | 1,799 | 8,445 (n/c) | 0.94× |
| CitmCatalog (prettified) | 14,782 (n/c) | 3,928 | 323 | 3.76× |
| Discord (minified) | 12,109 | 2,590 | 10,153 | 1.19× |
| Discord (prettified) | 13,464 (n/c) | 2,446 | 340 | 5.50× |
| Github Events (minified) | 14,387 | 4,396 | 11,729 | 1.23× |
| Github Events (prettified) | 12,954 | 3,975 | 309 | 3.26× |
| Google Maps Response (minified) | 11,009 | 1,697 | 8,977 (n/c) | 1.23× |
| Google Maps Response (prettified) | 15,891 | 4,149 | 395 | 3.83× |
| Instruments (minified) | 13,352 | 1,870 | 11,117 | 1.20× |
| Instruments (prettified) | 14,433 | 1,991 | 316 | 7.25× |
| Marine IK (minified) | 1,503 | 744 (n/c) | 1,273 | 1.18× |
| Marine IK (prettified) | 5,139 | 2,193 (n/c) | 341 | 2.34× |
| Mesh (minified) | 1,569 | 932 | 1,708 | 0.92× |
| Mesh (prettified) | 2,584 | 1,395 | 229 (n/c) | 1.85× |
| Semantic Scholar (minified) | 4,396 | 3,295 (n/c) | 4,499 (n/c) | 0.98× |
| Semantic Scholar (prettified) | 6,672 (n/c) | 3,141 | 347 (n/c) | 2.12× |
| Twitter (minified) | 14,912 | 3,889 | 10,034 | 1.49× |
| Twitter (prettified) | 8,774 | 3,803 | 240 | 2.31× |
| Update Center (minified) | 12,388 (n/c) | 3,393 | 8,135 | 1.52× |
| Update Center (prettified) | 3,929 | 3,049 (n/c) | 387 (n/c) | 1.29× |
| Apache Builds Small (minified) | 9,984 | 3,580 (n/c) | 8,182 (n/c) | 1.22× |
| Apache Builds Small (prettified) | 11,651 | 2,506 | 353 (n/c) | 4.65× |
| Canada Small (minified) | 1,658 | 1,351 | 1,879 | 0.88× |
| Canada Small (prettified) | 4,807 | 2,991 | 341 (n/c) | 1.61× |
| CitmCatalog Small (minified) | 8,856 | 1,790 | 8,812 | 1.00× |
| CitmCatalog Small (prettified) | 12,278 | 2,512 | 365 | 4.89× |
| Discord Small (minified) | 10,935 (n/c) | 2,538 | 9,309 (n/c) | 1.17× |
| Discord Small (prettified) | 13,477 | 2,491 | 335 | 5.41× |
| Github Events Small (minified) | 12,690 (n/c) | 3,276 | 9,732 (n/c) | 1.30× |
| Github Events Small (prettified) | 13,349 | 3,469 | 344 | 3.85× |
| Google Maps Response Small (minified) | 9,188 | 1,606 | 9,442 | 0.97× |
| Google Maps Response Small (prettified) | 16,234 | 4,448 | 349 | 3.65× |
| Instruments Small (minified) | 13,211 | 1,803 | 13,559 | 0.97× |
| Instruments Small (prettified) | 16,223 | 2,212 | 336 | 7.33× |
| Marine IK Small (minified) | 2,143 | 858 | 1,839 | 1.17× |
| Marine IK Small (prettified) | 7,221 (n/c) | 2,989 | 294 | 2.42× |
| Mesh Small (minified) | 1,689 (n/c) | 875 | 498 | 1.93× |
| Mesh Small (prettified) | 2,610 | 1,433 (n/c) | 210 | 1.82× |
| Semantic Scholar Small (minified) | 11,394 (n/c) | 3,584 | 11,393 (n/c) | 1.00× |
| Semantic Scholar Small (prettified) | 13,379 | 3,289 | 360 | 4.07× |
| Twitter Small (minified) | 10,798 | 2,933 | 9,511 (n/c) | 1.14× |
| Twitter Small (prettified) | 14,920 (n/c) | 2,404 (n/c) | 378 | 6.21× |
| Update Center Small (minified) | 14,314 (n/c) | 4,531 | 13,410 | 1.07× |
| Update Center Small (prettified) | 5,712 | 4,888 (n/c) | 454 | 1.17× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,551 | 1,225 | 6,367 (n/c) | 1.03× |
| Prettify | 2,478 | 2,143 | 1,519 (n/c) | 1.16× |

#### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,068 | 149 (n/c) | 20.54× |
| Double | 970 | 218 | 4.44× |
| Int64 | 671 (n/c) | 106 (n/c) | 6.31× |
| String | 2,492 (n/c) | 997 | 2.50× |
| Uint64 | 687 | 158 (n/c) | 4.34× |
| Apache Builds (minified) | 11,522 | 3,637 | 3.17× |
| Apache Builds (prettified) | 8,833 | 3,547 | 2.49× |
| Canada (minified) | 459 | 1,269 | 0.36× |
| Canada (prettified) | 3,122 (n/c) | 2,071 | 1.51× |
| CitmCatalog (minified) | 7,147 | 1,972 | 3.62× |
| CitmCatalog (prettified) | 12,306 | 3,799 | 3.24× |
| Discord (minified) | 10,732 | 3,303 | 3.25× |
| Discord (prettified) | 9,707 | 2,937 | 3.30× |
| Github Events (minified) | 12,990 | 4,977 | 2.61× |
| Github Events (prettified) | 10,582 (n/c) | 4,155 (n/c) | 2.55× |
| Google Maps Response (minified) | 8,893 | 2,308 | 3.85× |
| Google Maps Response (prettified) | 11,308 (n/c) | 3,518 | 3.21× |
| Instruments (minified) | 8,550 | 1,930 | 4.43× |
| Instruments (prettified) | 9,961 | 2,953 (n/c) | 3.37× |
| Marine IK (minified) | 1,122 (n/c) | 578 | 1.94× |
| Marine IK (prettified) | 3,647 | 2,334 (n/c) | 1.56× |
| Mesh (minified) | 1,010 (n/c) | 854 | 1.18× |
| Mesh (prettified) | 2,890 | 1,476 | 1.96× |
| Semantic Scholar (minified) | 6,867 | 3,559 | 1.93× |
| Semantic Scholar (prettified) | 5,996 | 3,439 | 1.74× |
| Twitter (minified) | 10,143 (n/c) | 4,013 (n/c) | 2.53× |
| Twitter (prettified) | 8,150 | 4,219 | 1.93× |
| Update Center (minified) | 6,763 | 2,416 | 2.80× |
| Update Center (prettified) | 3,122 (n/c) | 2,662 | 1.17× |
| Apache Builds Small (minified) | 8,280 | 3,224 | 2.57× |
| Apache Builds Small (prettified) | 9,032 | 3,162 | 2.86× |
| Canada Small (minified) | 1,315 | 1,419 | 0.93× |
| Canada Small (prettified) | 4,213 | 3,117 | 1.35× |
| CitmCatalog Small (minified) | 7,970 | 913 | 8.73× |
| CitmCatalog Small (prettified) | 9,424 | 2,631 | 3.58× |
| Discord Small (minified) | 10,482 | 2,966 | 3.53× |
| Discord Small (prettified) | 11,172 | 3,009 | 3.71× |
| Github Events Small (minified) | 6,612 | 3,036 | 2.18× |
| Github Events Small (prettified) | 11,565 | 3,716 | 3.11× |
| Google Maps Response Small (minified) | 7,974 | 2,139 (n/c) | 3.73× |
| Google Maps Response Small (prettified) | 13,584 | 3,816 | 3.56× |
| Instruments Small (minified) | 10,265 | 2,283 | 4.50× |
| Instruments Small (prettified) | 13,088 | 3,187 | 4.11× |
| Marine IK Small (minified) | 2,049 | 903 | 2.27× |
| Marine IK Small (prettified) | 6,965 | 3,243 | 2.15× |
| Mesh Small (minified) | 1,619 | 857 | 1.89× |
| Mesh Small (prettified) | 2,853 | 1,498 | 1.90× |
| Semantic Scholar Small (minified) | 11,424 | 4,246 | 2.69× |
| Semantic Scholar Small (prettified) | 11,095 | 4,134 | 2.68× |
| Twitter Small (minified) | 10,916 | 4,212 | 2.59× |
| Twitter Small (prettified) | 11,150 | 3,848 | 2.90× |
| Update Center Small (minified) | 13,937 | 6,062 | 2.30× |
| Update Center Small (prettified) | 14,002 | 5,178 | 2.70× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,290 | 1,458 | 5,475 | 1.33× |
| Prettify | 2,211 (n/c) | 1,912 (n/c) | 1,569 (n/c) | 1.16× |

### Losses and ties

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| Windows/MSVC | Fresh | Prettify | Loss | Glaze 2,769 | 2,187 | 0.79× |
| Windows/MSVC | Reused | Update Center (prettified) | Loss | Glaze 3,556 | 3,344 | 0.94× |
| macOS/GCC | Fresh | Canada (minified) | Tie | Reflection writer 1,772 | 1,173 (n/c) | 0.66× |
| macOS/GCC | Fresh | Github Events (minified) | Tie | Reflection writer 10,865 | 11,008 | 1.01× |
| macOS/GCC | Fresh | Google Maps Response (minified) | Tie | Reflection writer 9,640 | 9,645 | 1.00× |
| macOS/GCC | Fresh | Mesh (minified) | Loss | Reflection writer 1,727 (n/c) | 1,469 | 0.85× |
| macOS/GCC | Fresh | Apache Builds Small (minified) | Tie | Reflection writer 7,422 | 7,444 (n/c) | 1.00× |
| macOS/GCC | Fresh | Canada Small (minified) | Loss | Reflection writer 1,775 | 1,473 | 0.83× |
| macOS/GCC | Fresh | CitmCatalog Small (minified) | Loss | Reflection writer 8,004 (n/c) | 7,155 | 0.89× |
| macOS/GCC | Fresh | Google Maps Response Small (minified) | Tie | Reflection writer 8,553 | 8,794 | 1.03× |
| macOS/GCC | Fresh | Instruments Small (minified) | Tie | Reflection writer 11,986 | 11,554 | 0.96× |
| macOS/GCC | Fresh | Mesh Small (minified) | Loss | Reflection writer 1,649 | 1,502 | 0.91× |
| macOS/GCC | Fresh | Update Center Small (minified) | Tie | Reflection writer 11,598 | 11,103 | 0.96× |
| macOS/GCC | Reused | Canada (minified) | Loss | Reflection writer 1,793 | 1,597 | 0.89× |
| macOS/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 8,445 (n/c) | 7,978 | 0.94× |
| macOS/GCC | Reused | Mesh (minified) | Loss | Reflection writer 1,708 | 1,569 | 0.92× |
| macOS/GCC | Reused | Semantic Scholar (minified) | Tie | Reflection writer 4,499 (n/c) | 4,396 | 0.98× |
| macOS/GCC | Reused | Canada Small (minified) | Loss | Reflection writer 1,879 | 1,658 | 0.88× |
| macOS/GCC | Reused | CitmCatalog Small (minified) | Tie | Reflection writer 8,812 | 8,856 | 1.00× |
| macOS/GCC | Reused | Google Maps Response Small (minified) | Tie | Reflection writer 9,442 | 9,188 | 0.97× |
| macOS/GCC | Reused | Instruments Small (minified) | Tie | Reflection writer 13,559 | 13,211 | 0.97× |
| macOS/GCC | Reused | Semantic Scholar Small (minified) | Tie | Reflection writer 11,393 (n/c) | 11,394 (n/c) | 1.00× |
| macOS/GCC | Reused | Update Center Small (minified) | Tie | Reflection writer 13,410 | 14,314 (n/c) | 1.07× |
| macOS/GCC | Reused | Minify | Tie | simdjson On Demand 6,367 (n/c) | 6,551 | 1.03× |
| macOS/Clang | Fresh | Canada (minified) | Loss | Glaze 1,131 (n/c) | 492 | 0.44× |
| macOS/Clang | Fresh | Mesh (minified) | Tie | Glaze 906 | 928 (n/c) | 1.02× |
| macOS/Clang | Fresh | Semantic Scholar (prettified) | Tie | Glaze 3,112 | 3,078 | 0.99× |
| macOS/Clang | Fresh | Canada Small (prettified) | Tie | Glaze 2,295 | 2,355 (n/c) | 1.03× |
| macOS/Clang | Reused | Canada (minified) | Loss | Glaze 1,269 | 459 | 0.36× |
| macOS/Clang | Reused | Canada Small (minified) | Loss | Glaze 1,419 | 1,315 | 0.93× |

The Canada tie on macOS / GCC is with Glaze, for second place. We have not profiled why the reflection writer is ahead on macOS / GCC, or why Glaze is ahead on Canada on macOS / Clang.

## AVX-512 builds

The same 55 write tests also ran on six AVX-512 builds.

Freshly allocated, Jsonifier was fastest in 319 of the 330 write tests, tied 5 and lost 6. Reused, it was fastest in 322, tied 2 and lost 6.

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| AMD Windows/MSVC | Fresh | Prettify | Loss | Glaze 2,983 | 2,608 | 0.87× |
| AMD Windows/MSVC | Reused | Twitter (prettified) | Loss | Glaze 5,454 | 5,306 | 0.97× |
| AMD Linux/Clang | Reused | Double | Tie | Glaze 805 | 805 | 1.00× |
| AMD Linux/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 9,381 | 9,283 | 0.99× |
| AMD Linux/GCC | Fresh | Semantic Scholar Small (minified) | Loss | Reflection writer 16,398 | 16,027 | 0.98× |
| AMD Linux/GCC | Fresh | Twitter Small (minified) | Loss | Reflection writer 10,798 | 10,439 | 0.97× |
| AMD Linux/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 9,423 | 9,316 | 0.99× |
| Intel Windows/MSVC | Fresh | Prettify | Tie | Glaze 1,362 | 1,366 | 1.00× |
| Intel Windows/MSVC | Reused | Update Center (prettified) | Loss | Glaze 2,160 | 1,897 | 0.88× |
| Intel Linux/GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 8,485 | 8,421 | 0.99× |
| Intel Linux/GCC | Fresh | Discord (minified) | Tie | Reflection writer 10,628 | 10,731 | 1.01× |
| Intel Linux/GCC | Fresh | Instruments (minified) | Tie | Reflection writer 13,347 | 13,357 | 1.00× |
| Intel Linux/GCC | Fresh | Canada Small (minified) | Loss | Reflection writer 1,169 | 1,125 | 0.96× |
| Intel Linux/GCC | Fresh | CitmCatalog Small (minified) | Tie | Reflection writer 4,138 | 4,207 | 1.02× |
| Intel Linux/GCC | Fresh | Mesh Small (minified) | Tie | Reflection writer 1,000 | 886 | 0.89× |
| Intel Linux/GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 8,563 | 8,453 | 0.99× |
| Intel Linux/GCC | Reused | Canada Small (minified) | Loss | Glaze 1,256 | 1,186 | 0.94× |
| Intel Linux/GCC | Reused | CitmCatalog Small (minified) | Tie | Reflection writer 5,146 | 5,097 | 0.99× |
| Intel Linux/GCC | Reused | Mesh Small (minified) | Loss | Reflection writer 1,117 | 964 | 0.86× |

The Mesh Small tie is with Glaze, for second place.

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
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 52 | 0 | 3 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 1 | 0 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 49 | 4 | 2 |
| **Total** | **330** | **319** | **5** | **6** |

### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 494 | 39 (n/c) | 12.64× |
| Double | 277 | 140 (n/c) | 1.98× |
| Int64 | 313 | 64 | 4.89× |
| String | 462 (n/c) | 370 (n/c) | 1.25× |
| Uint64 | 315 | 24 (n/c) | 13.25× |
| Apache Builds (minified) | 11,234 | 5,151 | 2.18× |
| Apache Builds (prettified) | 10,023 | 3,981 | 2.52× |
| Canada (minified) | 1,044 | 674 | 1.55× |
| Canada (prettified) | 2,270 | 1,219 | 1.86× |
| CitmCatalog (minified) | 8,086 | 3,044 | 2.66× |
| CitmCatalog (prettified) | 3,695 | 2,051 | 1.80× |
| Discord (minified) | 10,838 | 3,007 | 3.60× |
| Discord (prettified) | 10,457 | 3,147 | 3.32× |
| Github Events (minified) | 11,049 | 4,734 | 2.33× |
| Github Events (prettified) | 9,846 | 4,476 | 2.20× |
| Google Maps Response (minified) | 8,628 | 2,661 | 3.24× |
| Google Maps Response (prettified) | 11,479 | 3,921 | 2.93× |
| Instruments (minified) | 14,274 | 3,026 | 4.72× |
| Instruments (prettified) | 12,752 | 3,677 | 3.47× |
| Marine IK (minified) | 1,204 | 481 | 2.50× |
| Marine IK (prettified) | 2,814 | 1,056 | 2.66× |
| Mesh (minified) | 1,187 | 737 | 1.61× |
| Mesh (prettified) | 1,630 | 1,269 | 1.28× |
| Semantic Scholar (minified) | 1,719 (n/c) | 937 | 1.83× |
| Semantic Scholar (prettified) | 1,234 (n/c) | 1,073 | 1.15× |
| Twitter (minified) | 12,092 | 4,834 | 2.50× |
| Twitter (prettified) | 5,172 | 2,555 | 2.02× |
| Update Center (minified) | 3,312 | 2,049 | 1.62× |
| Update Center (prettified) | 3,979 | 2,256 | 1.76× |
| Apache Builds Small (minified) | 8,626 | 3,333 | 2.59× |
| Apache Builds Small (prettified) | 9,303 | 3,540 | 2.63× |
| Canada Small (minified) | 1,465 | 890 | 1.65× |
| Canada Small (prettified) | 3,882 | 2,415 | 1.61× |
| CitmCatalog Small (minified) | 7,704 | 2,591 | 2.97× |
| CitmCatalog Small (prettified) | 7,467 | 3,782 | 1.97× |
| Discord Small (minified) | 4,686 | 2,926 | 1.60× |
| Discord Small (prettified) | 7,248 | 3,013 | 2.41× |
| Github Events Small (minified) | 9,793 | 3,340 | 2.93× |
| Github Events Small (prettified) | 8,943 | 3,232 | 2.77× |
| Google Maps Response Small (minified) | 8,394 | 2,682 | 3.13× |
| Google Maps Response Small (prettified) | 10,772 | 3,685 | 2.92× |
| Instruments Small (minified) | 12,124 | 2,709 | 4.48× |
| Instruments Small (prettified) | 9,660 | 3,362 | 2.87× |
| Marine IK Small (minified) | 2,190 | 741 | 2.96× |
| Marine IK Small (prettified) | 6,788 | 2,847 | 2.38× |
| Mesh Small (minified) | 1,489 | 726 | 2.05× |
| Mesh Small (prettified) | 2,470 | 1,336 | 1.85× |
| Semantic Scholar Small (minified) | 12,283 | 4,215 | 2.91× |
| Semantic Scholar Small (prettified) | 7,733 | 4,107 | 1.88× |
| Twitter Small (minified) | 7,495 | 3,840 | 1.95× |
| Twitter Small (prettified) | 6,601 | 3,475 | 1.90× |
| Update Center Small (minified) | 9,740 | 4,864 | 2.00× |
| Update Center Small (prettified) | 7,510 | 4,708 | 1.60× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 23,891 | 1,786 | 19,071 | 1.25× |
| Prettify | 2,608 | 2,983 | 1,690 | 0.87× |

### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,189 | 23 | 139.81× |
| Double | 413 | 65 (n/c) | 6.31× |
| Int64 | 800 | 31 | 26.10× |
| String | 1,379 | 1,317 | 1.05× |
| Uint64 | 832 | 193 | 4.32× |
| Apache Builds (minified) | 20,333 | 5,082 | 4.00× |
| Apache Builds (prettified) | 18,560 | 5,797 | 3.20× |
| Canada (minified) | 1,612 | 970 | 1.66× |
| Canada (prettified) | 4,526 | 3,102 | 1.46× |
| CitmCatalog (minified) | 9,100 | 3,668 | 2.48× |
| CitmCatalog (prettified) | 13,221 | 4,765 | 2.77× |
| Discord (minified) | 14,691 | 3,613 | 4.07× |
| Discord (prettified) | 17,738 | 3,374 | 5.26× |
| Github Events (minified) | 16,853 | 5,599 | 3.01× |
| Github Events (prettified) | 16,484 | 4,801 | 3.43× |
| Google Maps Response (minified) | 11,338 | 2,786 | 4.07× |
| Google Maps Response (prettified) | 16,456 | 5,095 | 3.23× |
| Instruments (minified) | 17,948 | 3,791 | 4.73× |
| Instruments (prettified) | 21,078 | 4,105 | 5.13× |
| Marine IK (minified) | 2,070 | 672 | 3.08× |
| Marine IK (prettified) | 7,684 | 3,162 | 2.43× |
| Mesh (minified) | 1,792 | 936 | 1.91× |
| Mesh (prettified) | 3,285 | 1,720 | 1.91× |
| Semantic Scholar (minified) | 9,754 (n/c) | 3,289 | 2.97× |
| Semantic Scholar (prettified) | 4,008 | 3,244 | 1.24× |
| Twitter (minified) | 16,341 | 5,298 | 3.08× |
| Twitter (prettified) | 8,429 | 4,236 | 1.99× |
| Update Center (minified) | 11,984 | 3,780 | 3.17× |
| Update Center (prettified) | 5,311 | 3,652 | 1.45× |
| Apache Builds Small (minified) | 12,716 | 3,814 | 3.33× |
| Apache Builds Small (prettified) | 11,345 | 4,200 | 2.70× |
| Canada Small (minified) | 1,743 | 1,004 | 1.74× |
| Canada Small (prettified) | 4,449 | 2,981 | 1.49× |
| CitmCatalog Small (minified) | 9,443 | 2,819 | 3.35× |
| CitmCatalog Small (prettified) | 10,082 | 3,952 | 2.55× |
| Discord Small (minified) | 9,761 | 3,524 | 2.77× |
| Discord Small (prettified) | 11,539 | 3,306 | 3.49× |
| Github Events Small (minified) | 12,068 | 4,366 | 2.76× |
| Github Events Small (prettified) | 12,639 | 4,208 | 3.00× |
| Google Maps Response Small (minified) | 10,495 | 2,732 | 3.84× |
| Google Maps Response Small (prettified) | 14,362 | 4,498 | 3.19× |
| Instruments Small (minified) | 15,464 | 3,410 | 4.54× |
| Instruments Small (prettified) | 16,003 | 3,767 | 4.25× |
| Marine IK Small (minified) | 2,568 | 806 | 3.19× |
| Marine IK Small (prettified) | 8,795 | 3,555 | 2.47× |
| Mesh Small (minified) | 1,793 | 775 | 2.32× |
| Mesh Small (prettified) | 3,326 | 1,505 | 2.21× |
| Semantic Scholar Small (minified) | 15,793 | 5,118 | 3.09× |
| Semantic Scholar Small (prettified) | 16,346 | 4,437 | 3.68× |
| Twitter Small (minified) | 12,000 | 4,968 | 2.42× |
| Twitter Small (prettified) | 10,018 | 3,810 | 2.63× |
| Update Center Small (minified) | 18,077 | 5,797 | 3.12× |
| Update Center Small (prettified) | 18,492 | 4,800 | 3.85× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,853 | 2,741 | 22,588 | 1.14× |
| Prettify | 5,805 | 3,554 | 2,670 | 1.63× |

### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,989 | 25 | 270 | 7.36× |
| Double | 448 | 68 | 365 | 1.23× |
| Int64 | 1,090 | 29 | 251 | 4.35× |
| String | 1,438 | 1,315 | 1,147 (n/c) | 1.09× |
| Uint64 | 1,105 | 252 | 265 | 4.17× |
| Apache Builds (minified) | 25,143 | 5,933 | 16,880 | 1.49× |
| Apache Builds (prettified) | 22,261 | 5,945 | 597 | 3.74× |
| Canada (minified) | 1,522 | 1,279 | 1,179 | 1.19× |
| Canada (prettified) | 4,297 | 3,065 | 429 | 1.40× |
| CitmCatalog (minified) | 9,283 | 3,676 | 9,381 | 0.99× |
| CitmCatalog (prettified) | 14,205 | 4,981 | 604 | 2.85× |
| Discord (minified) | 15,854 | 5,402 | 13,716 | 1.16× |
| Discord (prettified) | 17,614 | 5,248 | 555 | 3.36× |
| Github Events (minified) | 16,614 | 6,439 | 12,411 | 1.34× |
| Github Events (prettified) | 14,615 | 5,142 | 682 | 2.84× |
| Google Maps Response (minified) | 14,436 | 3,778 | 12,301 | 1.17× |
| Google Maps Response (prettified) | 19,588 | 5,419 | 568 | 3.61× |
| Instruments (minified) | 15,989 | 2,387 | 15,276 | 1.05× |
| Instruments (prettified) | 19,195 | 3,752 | 501 | 5.12× |
| Marine IK (minified) | 1,878 | 896 | 1,063 | 1.77× |
| Marine IK (prettified) | 7,178 | 3,124 | 411 | 2.30× |
| Mesh (minified) | 1,616 | 1,265 | 1,406 | 1.15× |
| Mesh (prettified) | 2,950 | 2,237 | 339 | 1.32× |
| Semantic Scholar (minified) | 9,792 | 3,558 | 1,918 (n/c) | 2.75× |
| Semantic Scholar (prettified) | 4,289 | 3,407 | 203 (n/c) | 1.26× |
| Twitter (minified) | 16,219 | 5,793 | 11,916 | 1.36× |
| Twitter (prettified) | 7,502 | 4,181 | 603 | 1.79× |
| Update Center (minified) | 13,506 | 4,347 | 10,615 | 1.27× |
| Update Center (prettified) | 6,248 | 4,223 | 483 | 1.48× |
| Apache Builds Small (minified) | 14,733 | 4,363 | 10,734 | 1.37× |
| Apache Builds Small (prettified) | 9,419 | 4,478 | 566 | 2.10× |
| Canada Small (minified) | 1,660 | 1,368 | 1,274 | 1.21× |
| Canada Small (prettified) | 4,685 | 3,258 | 478 | 1.44× |
| CitmCatalog Small (minified) | 9,383 | 2,399 | 8,013 | 1.17× |
| CitmCatalog Small (prettified) | 10,783 | 3,704 | 532 | 2.91× |
| Discord Small (minified) | 9,369 | 3,783 | 7,190 | 1.30× |
| Discord Small (prettified) | 10,610 | 4,048 | 534 | 2.62× |
| Github Events Small (minified) | 13,605 | 5,935 | 10,693 | 1.27× |
| Github Events Small (prettified) | 15,786 | 4,454 | 607 | 3.54× |
| Google Maps Response Small (minified) | 13,435 | 3,428 | 11,677 | 1.15× |
| Google Maps Response Small (prettified) | 20,530 | 4,921 | 536 | 4.17× |
| Instruments Small (minified) | 15,962 | 1,962 | 10,636 | 1.50× |
| Instruments Small (prettified) | 12,409 | 3,241 | 532 | 3.83× |
| Marine IK Small (minified) | 2,631 | 1,020 | 1,487 | 1.77× |
| Marine IK Small (prettified) | 8,021 | 3,672 | 541 | 2.18× |
| Mesh Small (minified) | 1,720 | 1,101 | 1,332 | 1.29× |
| Mesh Small (prettified) | 3,270 | 1,714 | 313 | 1.91× |
| Semantic Scholar Small (minified) | 16,027 | 6,123 | 16,398 | 0.98× |
| Semantic Scholar Small (prettified) | 15,296 | 5,043 | 613 | 3.03× |
| Twitter Small (minified) | 10,439 | 5,091 | 10,798 | 0.97× |
| Twitter Small (prettified) | 9,375 | 3,851 | 604 | 2.43× |
| Update Center Small (minified) | 22,253 | 6,584 | 18,280 | 1.22× |
| Update Center Small (prettified) | 20,063 | 4,933 | 741 | 4.07× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,525 | 2,562 | 17,008 | 1.50× |
| Prettify | 5,021 | 3,240 | 2,710 | 1.55× |

### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 263 | 38 (n/c) | 6.86× |
| Double | 174 | 86 (n/c) | 2.03× |
| Int64 | 173 | 45 | 3.87× |
| String | 436 | 344 | 1.27× |
| Uint64 | 180 | 33 | 5.50× |
| Apache Builds (minified) | 6,972 | 2,353 | 2.96× |
| Apache Builds (prettified) | 6,454 | 2,673 | 2.41× |
| Canada (minified) | 677 | 465 | 1.46× |
| Canada (prettified) | 1,365 | 739 (n/c) | 1.85× |
| CitmCatalog (minified) | 5,659 | 2,438 | 2.32× |
| CitmCatalog (prettified) | 2,028 | 1,005 | 2.02× |
| Discord (minified) | 6,262 | 2,396 | 2.61× |
| Discord (prettified) | 6,321 | 2,348 | 2.69× |
| Github Events (minified) | 6,295 | 2,838 | 2.22× |
| Github Events (prettified) | 5,229 | 1,971 | 2.65× |
| Google Maps Response (minified) | 5,657 | 2,090 | 2.71× |
| Google Maps Response (prettified) | 7,466 | 3,161 | 2.36× |
| Instruments (minified) | 7,602 | 2,306 | 3.30× |
| Instruments (prettified) | 7,877 | 2,152 | 3.66× |
| Marine IK (minified) | 829 | 307 | 2.70× |
| Marine IK (prettified) | 1,612 | 657 | 2.45× |
| Mesh (minified) | 773 | 465 | 1.66× |
| Mesh (prettified) | 1,101 | 780 | 1.41× |
| Semantic Scholar (minified) | 1,979 | 778 | 2.54× |
| Semantic Scholar (prettified) | 1,274 | 792 (n/c) | 1.61× |
| Twitter (minified) | 8,510 | 2,594 | 3.28× |
| Twitter (prettified) | 3,802 | 948 | 4.01× |
| Update Center (minified) | 1,772 | 875 | 2.03× |
| Update Center (prettified) | 1,787 | 626 | 2.85× |
| Apache Builds Small (minified) | 5,080 | 2,081 | 2.44× |
| Apache Builds Small (prettified) | 5,327 | 1,901 | 2.80× |
| Canada Small (minified) | 962 | 656 | 1.47× |
| Canada Small (prettified) | 2,511 | 1,692 | 1.48× |
| CitmCatalog Small (minified) | 3,842 | 1,693 | 2.27× |
| CitmCatalog Small (prettified) | 4,076 | 2,435 | 1.67× |
| Discord Small (minified) | 5,388 | 1,971 | 2.73× |
| Discord Small (prettified) | 3,707 | 2,044 | 1.81× |
| Github Events Small (minified) | 5,446 | 2,483 | 2.19× |
| Github Events Small (prettified) | 5,248 | 2,218 | 2.37× |
| Google Maps Response Small (minified) | 5,352 | 1,892 | 2.83× |
| Google Maps Response Small (prettified) | 6,569 | 2,717 | 2.42× |
| Instruments Small (minified) | 6,878 | 2,078 | 3.31× |
| Instruments Small (prettified) | 6,019 | 1,505 | 4.00× |
| Marine IK Small (minified) | 1,316 | 526 | 2.50× |
| Marine IK Small (prettified) | 3,937 | 1,703 | 2.31× |
| Mesh Small (minified) | 1,019 | 540 | 1.89× |
| Mesh Small (prettified) | 1,520 | 912 | 1.67× |
| Semantic Scholar Small (minified) | 6,938 | 2,849 | 2.43× |
| Semantic Scholar Small (prettified) | 5,210 | 2,798 | 1.86× |
| Twitter Small (minified) | 5,808 | 2,626 | 2.21× |
| Twitter Small (prettified) | 3,232 | 1,901 | 1.70× |
| Update Center Small (minified) | 6,491 | 2,709 | 2.40× |
| Update Center Small (prettified) | 5,484 | 2,808 | 1.95× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 9,832 | 1,022 | 9,077 | 1.08× |
| Prettify | 1,366 | 1,362 | 520 | 1.00× |

### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,332 | 32 | 41.83× |
| Double | 351 | 81 | 4.35× |
| Int64 | 600 | 38 | 15.94× |
| String | 1,552 | 1,152 | 1.35× |
| Uint64 | 600 | 129 | 4.66× |
| Apache Builds (minified) | 14,517 | 4,060 | 3.58× |
| Apache Builds (prettified) | 15,861 | 4,122 | 3.85× |
| Canada (minified) | 1,324 | 672 | 1.97× |
| Canada (prettified) | 3,340 | 2,073 | 1.61× |
| CitmCatalog (minified) | 7,397 | 3,140 | 2.36× |
| CitmCatalog (prettified) | 9,864 | 3,450 | 2.86× |
| Discord (minified) | 11,259 | 3,595 | 3.13× |
| Discord (prettified) | 13,404 | 2,935 | 4.57× |
| Github Events (minified) | 12,576 | 3,526 | 3.57× |
| Github Events (prettified) | 12,960 | 2,915 | 4.45× |
| Google Maps Response (minified) | 7,176 | 2,525 | 2.84× |
| Google Maps Response (prettified) | 12,298 | 3,817 | 3.22× |
| Instruments (minified) | 13,118 | 2,527 | 5.19× |
| Instruments (prettified) | 14,930 | 3,129 | 4.77× |
| Marine IK (minified) | 1,539 | 444 | 3.47× |
| Marine IK (prettified) | 5,147 | 2,029 | 2.54× |
| Mesh (minified) | 1,433 | 657 | 2.18× |
| Mesh (prettified) | 2,493 | 1,138 | 2.19× |
| Semantic Scholar (minified) | 7,576 | 2,727 | 2.78× |
| Semantic Scholar (prettified) | 3,136 | 2,759 | 1.14× |
| Twitter (minified) | 14,673 | 4,193 | 3.50× |
| Twitter (prettified) | 7,428 | 2,858 | 2.60× |
| Update Center (minified) | 8,786 | 1,967 | 4.47× |
| Update Center (prettified) | 3,176 | 997 | 3.19× |
| Apache Builds Small (minified) | 5,055 | 2,071 | 2.44× |
| Apache Builds Small (prettified) | 5,811 | 2,279 | 2.55× |
| Canada Small (minified) | 1,226 | 691 | 1.77× |
| Canada Small (prettified) | 3,817 | 2,077 | 1.84× |
| CitmCatalog Small (minified) | 4,016 | 1,810 | 2.22× |
| CitmCatalog Small (prettified) | 5,804 | 2,041 | 2.84× |
| Discord Small (minified) | 5,909 | 2,050 | 2.88× |
| Discord Small (prettified) | 6,572 | 1,735 | 3.79× |
| Github Events Small (minified) | 3,935 | 2,090 | 1.88× |
| Github Events Small (prettified) | 4,554 | 1,937 | 2.35× |
| Google Maps Response Small (minified) | 5,690 | 2,244 | 2.54× |
| Google Maps Response Small (prettified) | 9,657 | 3,036 | 3.18× |
| Instruments Small (minified) | 6,439 | 1,439 | 4.47× |
| Instruments Small (prettified) | 8,173 | 1,805 | 4.53× |
| Marine IK Small (minified) | 1,721 | 554 | 3.11× |
| Marine IK Small (prettified) | 5,670 | 2,119 | 2.68× |
| Mesh Small (minified) | 1,136 | 515 | 2.21× |
| Mesh Small (prettified) | 2,053 | 957 | 2.14× |
| Semantic Scholar Small (minified) | 6,560 | 2,449 | 2.68× |
| Semantic Scholar Small (prettified) | 6,862 | 2,076 | 3.31× |
| Twitter Small (minified) | 4,434 | 2,468 | 1.80× |
| Twitter Small (prettified) | 5,334 | 1,843 | 2.89× |
| Update Center Small (minified) | 8,004 | 3,526 | 2.27× |
| Update Center Small (prettified) | 8,044 | 3,108 | 2.59× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,902 | 1,919 | 17,522 | 1.08× |
| Prettify | 4,018 | 2,760 | 1,866 | 1.46× |

### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,530 | 33 | 190 | 8.04× |
| Double | 361 | 74 (n/c) | 323 | 1.12× |
| Int64 | 786 | 32 | 196 | 4.01× |
| String | 1,597 | 1,403 | 1,356 | 1.14× |
| Uint64 | 817 | 154 | 206 | 3.97× |
| Apache Builds (minified) | 18,095 | 4,440 | 11,243 | 1.61× |
| Apache Builds (prettified) | 17,073 | 4,465 | 443 | 3.82× |
| Canada (minified) | 1,234 | 1,082 | 1,104 | 1.12× |
| Canada (prettified) | 3,271 | 2,332 | 324 | 1.40× |
| CitmCatalog (minified) | 8,421 | 3,468 | 8,485 | 0.99× |
| CitmCatalog (prettified) | 10,538 | 3,673 | 401 | 2.87× |
| Discord (minified) | 10,731 | 4,306 | 10,628 | 1.01× |
| Discord (prettified) | 12,306 | 4,248 | 388 | 2.90× |
| Github Events (minified) | 11,934 | 5,051 | 10,034 | 1.19× |
| Github Events (prettified) | 11,195 | 3,842 | 472 | 2.91× |
| Google Maps Response (minified) | 9,420 | 2,793 | 7,900 | 1.19× |
| Google Maps Response (prettified) | 14,700 | 4,309 | 377 | 3.41× |
| Instruments (minified) | 13,357 | 3,279 | 13,347 | 1.00× |
| Instruments (prettified) | 13,214 | 3,620 | 339 | 3.65× |
| Marine IK (minified) | 1,450 | 702 | 1,038 | 1.40× |
| Marine IK (prettified) | 4,973 | 2,201 | 359 | 2.26× |
| Mesh (minified) | 1,344 | 1,126 | 1,319 | 1.02× |
| Mesh (prettified) | 2,333 | 1,811 | 245 | 1.29× |
| Semantic Scholar (minified) | 7,952 | 3,040 | 2,405 | 2.62× |
| Semantic Scholar (prettified) | 3,284 | 2,926 | 249 | 1.12× |
| Twitter (minified) | 14,271 | 4,950 | 11,604 | 1.23× |
| Twitter (prettified) | 6,879 | 3,105 | 376 | 2.22× |
| Update Center (minified) | 8,745 | 2,187 | 5,972 | 1.46× |
| Update Center (prettified) | 3,353 | 1,020 | 354 | 3.29× |
| Apache Builds Small (minified) | 5,444 | 2,670 | 4,728 | 1.15× |
| Apache Builds Small (prettified) | 6,531 | 2,417 | 385 | 2.70× |
| Canada Small (minified) | 1,125 | 1,088 | 1,169 | 0.96× |
| Canada Small (prettified) | 3,398 | 2,507 | 339 | 1.36× |
| CitmCatalog Small (minified) | 4,207 | 2,169 | 4,138 | 1.02× |
| CitmCatalog Small (prettified) | 6,250 | 1,962 | 368 | 3.19× |
| Discord Small (minified) | 6,041 | 2,580 | 5,098 | 1.18× |
| Discord Small (prettified) | 6,738 | 2,198 | 351 | 3.07× |
| Github Events Small (minified) | 4,066 | 2,761 | 3,948 | 1.03× |
| Github Events Small (prettified) | 4,790 | 2,082 | 373 | 2.30× |
| Google Maps Response Small (minified) | 6,734 | 2,291 | 5,828 | 1.16× |
| Google Maps Response Small (prettified) | 11,042 | 3,747 | 389 | 2.95× |
| Instruments Small (minified) | 6,518 | 2,338 | 5,708 | 1.14× |
| Instruments Small (prettified) | 7,474 | 2,041 | 364 | 3.66× |
| Marine IK Small (minified) | 1,709 | 860 | 1,259 | 1.36× |
| Marine IK Small (prettified) | 5,380 | 2,478 | 397 | 2.17× |
| Mesh Small (minified) | 886 | 837 | 1,000 | 0.89× |
| Mesh Small (prettified) | 1,871 | 1,171 | 212 | 1.60× |
| Semantic Scholar Small (minified) | 6,385 | 3,051 | 5,981 | 1.07× |
| Semantic Scholar Small (prettified) | 6,429 | 2,551 | 429 | 2.52× |
| Twitter Small (minified) | 4,743 | 3,214 | 4,335 | 1.09× |
| Twitter Small (prettified) | 5,227 | 1,840 | 402 | 2.84× |
| Update Center Small (minified) | 9,002 | 3,864 | 7,628 | 1.18× |
| Update Center Small (prettified) | 7,730 | 3,059 | 504 | 2.53× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 16,882 | 1,829 | 13,421 | 1.26× |
| Prettify | 3,296 | 2,554 | 1,812 | 1.29× |

### Reused output strings

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 55 | 54 | 1 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 51 | 1 | 3 |
| **Total** | **330** | **322** | **2** | **6** |

#### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,934 | 475 | 4.07× |
| Double | 754 | 482 (n/c) | 1.57× |
| Int64 | 599 | 410 | 1.46× |
| String | 1,829 (n/c) | 935 (n/c) | 1.96× |
| Uint64 | 664 | 396 (n/c) | 1.68× |
| Apache Builds (minified) | 11,230 | 5,893 | 1.91× |
| Apache Builds (prettified) | 10,761 | 4,310 | 2.50× |
| Canada (minified) | 1,297 | 906 | 1.43× |
| Canada (prettified) | 3,740 | 2,502 | 1.50× |
| CitmCatalog (minified) | 8,031 | 3,258 | 2.46× |
| CitmCatalog (prettified) | 11,387 | 6,016 | 1.89× |
| Discord (minified) | 11,049 | 3,213 | 3.44× |
| Discord (prettified) | 10,869 | 3,428 | 3.17× |
| Github Events (minified) | 11,146 | 5,596 | 1.99× |
| Github Events (prettified) | 10,002 | 5,276 | 1.90× |
| Google Maps Response (minified) | 10,137 | 3,069 | 3.30× |
| Google Maps Response (prettified) | 12,114 | 4,340 | 2.79× |
| Instruments (minified) | 15,107 | 3,279 | 4.61× |
| Instruments (prettified) | 13,428 | 3,897 | 3.45× |
| Marine IK (minified) | 1,667 | 574 | 2.90× |
| Marine IK (prettified) | 6,313 | 2,591 (n/c) | 2.44× |
| Mesh (minified) | 1,485 | 874 | 1.70× |
| Mesh (prettified) | 2,378 | 1,588 | 1.50× |
| Semantic Scholar (minified) | 2,831 (n/c) | 1,762 (n/c) | 1.61× |
| Semantic Scholar (prettified) | 3,183 (n/c) | 1,939 | 1.64× |
| Twitter (minified) | 12,580 | 5,379 | 2.34× |
| Twitter (prettified) | 5,306 | 5,454 | 0.97× |
| Update Center (minified) | 9,814 | 3,645 | 2.69× |
| Update Center (prettified) | 4,173 | 4,010 | 1.04× |
| Apache Builds Small (minified) | 5,160 | 4,369 | 1.18× |
| Apache Builds Small (prettified) | 10,248 | 3,777 | 2.71× |
| Canada Small (minified) | 1,487 | 965 | 1.54× |
| Canada Small (prettified) | 4,114 | 2,626 | 1.57× |
| CitmCatalog Small (minified) | 8,861 | 2,921 | 3.03× |
| CitmCatalog Small (prettified) | 8,125 | 4,415 | 1.84× |
| Discord Small (minified) | 9,334 | 3,473 | 2.69× |
| Discord Small (prettified) | 7,755 | 3,442 | 2.25× |
| Github Events Small (minified) | 11,886 | 4,370 | 2.72× |
| Github Events Small (prettified) | 11,099 | 4,089 | 2.71× |
| Google Maps Response Small (minified) | 9,120 | 3,000 | 3.04× |
| Google Maps Response Small (prettified) | 12,033 | 4,174 | 2.88× |
| Instruments Small (minified) | 14,788 | 3,156 | 4.69× |
| Instruments Small (prettified) | 10,898 | 3,764 | 2.90× |
| Marine IK Small (minified) | 2,340 | 762 | 3.07× |
| Marine IK Small (prettified) | 7,357 | 3,151 | 2.34× |
| Mesh Small (minified) | 1,560 | 752 | 2.08× |
| Mesh Small (prettified) | 2,619 | 1,487 | 1.76× |
| Semantic Scholar Small (minified) | 15,221 | 5,125 | 2.97× |
| Semantic Scholar Small (prettified) | 12,244 | 5,037 | 2.43× |
| Twitter Small (minified) | 9,538 | 4,723 | 2.02× |
| Twitter Small (prettified) | 7,385 | 4,576 | 1.61× |
| Update Center Small (minified) | 17,340 | 6,505 | 2.67× |
| Update Center Small (prettified) | 10,334 | 5,916 | 1.75× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 23,792 | 1,840 | 22,702 | 1.05× |
| Prettify | 4,630 | 3,048 | 1,674 | 1.52× |

#### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 5,043 | 648 | 7.79× |
| Double | 805 | 805 | 1.00× |
| Int64 | 1,047 | 585 | 1.79× |
| String | 4,456 | 2,259 (n/c) | 1.97× |
| Uint64 | 1,085 | 554 | 1.96× |
| Apache Builds (minified) | 20,071 | 5,646 | 3.56× |
| Apache Builds (prettified) | 18,392 | 6,368 | 2.89× |
| Canada (minified) | 1,609 | 1,017 | 1.58× |
| Canada (prettified) | 4,568 | 3,328 | 1.37× |
| CitmCatalog (minified) | 8,977 | 4,110 | 2.18× |
| CitmCatalog (prettified) | 16,326 | 5,822 | 2.80× |
| Discord (minified) | 15,198 | 3,941 | 3.86× |
| Discord (prettified) | 17,904 | 3,521 | 5.08× |
| Github Events (minified) | 17,242 | 6,382 | 2.70× |
| Github Events (prettified) | 16,902 | 5,623 | 3.01× |
| Google Maps Response (minified) | 11,950 | 3,103 | 3.85× |
| Google Maps Response (prettified) | 17,872 | 5,527 | 3.23× |
| Instruments (minified) | 17,974 | 3,896 | 4.61× |
| Instruments (prettified) | 19,992 | 4,456 | 4.49× |
| Marine IK (minified) | 1,946 | 685 | 2.84× |
| Marine IK (prettified) | 7,784 | 3,943 | 1.97× |
| Mesh (minified) | 1,841 | 954 | 1.93× |
| Mesh (prettified) | 3,097 | 1,783 | 1.74× |
| Semantic Scholar (minified) | 9,251 | 4,475 | 2.07× |
| Semantic Scholar (prettified) | 9,129 | 4,435 (n/c) | 2.06× |
| Twitter (minified) | 16,422 | 6,122 | 2.68× |
| Twitter (prettified) | 8,405 | 5,085 | 1.65× |
| Update Center (minified) | 11,835 | 4,681 | 2.53× |
| Update Center (prettified) | 5,091 | 4,210 | 1.21× |
| Apache Builds Small (minified) | 13,647 | 4,129 | 3.30× |
| Apache Builds Small (prettified) | 13,866 | 4,675 | 2.97× |
| Canada Small (minified) | 1,758 | 1,045 | 1.68× |
| Canada Small (prettified) | 4,768 | 3,517 | 1.36× |
| CitmCatalog Small (minified) | 10,289 | 2,978 | 3.46× |
| CitmCatalog Small (prettified) | 11,004 | 4,206 | 2.62× |
| Discord Small (minified) | 13,863 | 4,061 | 3.41× |
| Discord Small (prettified) | 14,969 | 3,662 | 4.09× |
| Github Events Small (minified) | 14,776 | 4,976 | 2.97× |
| Github Events Small (prettified) | 15,537 | 4,838 | 3.21× |
| Google Maps Response Small (minified) | 11,278 | 2,933 | 3.84× |
| Google Maps Response Small (prettified) | 17,428 | 5,384 | 3.24× |
| Instruments Small (minified) | 16,445 | 3,988 | 4.12× |
| Instruments Small (prettified) | 18,386 | 3,896 | 4.72× |
| Marine IK Small (minified) | 2,759 | 830 | 3.32× |
| Marine IK Small (prettified) | 9,054 | 4,061 | 2.23× |
| Mesh Small (minified) | 1,789 | 779 | 2.30× |
| Mesh Small (prettified) | 3,459 | 1,596 | 2.17× |
| Semantic Scholar Small (minified) | 17,487 | 5,966 | 2.93× |
| Semantic Scholar Small (prettified) | 16,413 | 4,895 | 3.35× |
| Twitter Small (minified) | 13,334 | 5,529 | 2.41× |
| Twitter Small (prettified) | 12,714 | 4,354 | 2.92× |
| Update Center Small (minified) | 21,352 | 7,348 | 2.91× |
| Update Center Small (prettified) | 21,935 | 6,290 | 3.49× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 26,375 | 2,557 | 22,664 | 1.16× |
| Prettify | 5,827 | 3,512 | 2,698 | 1.66× |

#### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,087 | 970 | 1,654 | 1.26× |
| Double | 919 | 837 | 634 | 1.10× |
| Int64 | 1,312 | 752 | 1,039 | 1.26× |
| String | 4,606 (n/c) | 2,906 | 3,369 | 1.37× |
| Uint64 | 1,556 | 824 | 1,159 | 1.34× |
| Apache Builds (minified) | 26,014 | 6,735 | 17,110 | 1.52× |
| Apache Builds (prettified) | 22,215 | 6,759 | 607 | 3.29× |
| Canada (minified) | 1,531 | 1,331 | 1,185 | 1.15× |
| Canada (prettified) | 4,446 | 3,292 | 430 | 1.35× |
| CitmCatalog (minified) | 9,316 | 4,053 | 9,423 | 0.99× |
| CitmCatalog (prettified) | 17,328 | 6,408 | 592 | 2.70× |
| Discord (minified) | 16,924 | 6,264 | 14,429 | 1.17× |
| Discord (prettified) | 17,961 | 6,066 | 544 | 2.96× |
| Github Events (minified) | 17,136 | 7,454 | 12,525 | 1.37× |
| Github Events (prettified) | 15,018 | 5,972 | 671 | 2.51× |
| Google Maps Response (minified) | 15,461 | 4,177 | 12,976 | 1.19× |
| Google Maps Response (prettified) | 22,516 | 5,928 | 552 | 3.80× |
| Instruments (minified) | 16,433 | 2,531 | 15,762 | 1.04× |
| Instruments (prettified) | 19,292 | 3,993 | 493 | 4.83× |
| Marine IK (minified) | 1,863 | 910 | 1,049 | 1.78× |
| Marine IK (prettified) | 7,579 | 3,692 | 369 | 2.05× |
| Mesh (minified) | 1,616 | 1,289 | 1,416 | 1.14× |
| Mesh (prettified) | 2,896 | 2,394 | 338 | 1.21× |
| Semantic Scholar (minified) | 10,225 | 4,814 | 7,734 | 1.32× |
| Semantic Scholar (prettified) | 8,651 | 4,753 | 239 (n/c) | 1.82× |
| Twitter (minified) | 16,047 | 6,790 | 11,951 | 1.34× |
| Twitter (prettified) | 7,507 | 5,015 | 586 | 1.50× |
| Update Center (minified) | 13,380 | 5,547 | 11,036 | 1.21× |
| Update Center (prettified) | 5,941 | 4,880 | 493 | 1.22× |
| Apache Builds Small (minified) | 15,387 | 4,869 | 11,261 | 1.37× |
| Apache Builds Small (prettified) | 17,241 | 4,798 | 570 | 3.59× |
| Canada Small (minified) | 1,665 | 1,456 | 1,302 | 1.14× |
| Canada Small (prettified) | 4,742 | 3,574 | 473 | 1.33× |
| CitmCatalog Small (minified) | 10,749 | 2,909 | 9,636 | 1.12× |
| CitmCatalog Small (prettified) | 11,889 | 4,182 | 537 | 2.84× |
| Discord Small (minified) | 14,243 | 4,673 | 10,536 | 1.35× |
| Discord Small (prettified) | 13,476 | 4,542 | 537 | 2.97× |
| Github Events Small (minified) | 15,847 | 6,559 | 12,425 | 1.28× |
| Github Events Small (prettified) | 17,532 | 5,429 | 595 | 3.23× |
| Google Maps Response Small (minified) | 13,824 | 3,777 | 12,098 | 1.14× |
| Google Maps Response Small (prettified) | 22,280 | 5,840 | 548 | 3.82× |
| Instruments Small (minified) | 16,635 | 2,103 | 13,397 | 1.24× |
| Instruments Small (prettified) | 14,905 | 3,675 | 517 | 4.06× |
| Marine IK Small (minified) | 2,718 | 1,031 | 1,495 | 1.82× |
| Marine IK Small (prettified) | 8,233 | 4,106 | 543 | 2.01× |
| Mesh Small (minified) | 1,793 | 1,121 | 1,333 | 1.34× |
| Mesh Small (prettified) | 3,367 | 1,926 | 316 | 1.75× |
| Semantic Scholar Small (minified) | 19,620 | 7,292 | 17,967 | 1.09× |
| Semantic Scholar Small (prettified) | 17,704 | 5,802 | 611 | 3.05× |
| Twitter Small (minified) | 14,504 | 5,475 | 13,138 | 1.10× |
| Twitter Small (prettified) | 11,037 | 4,611 | 633 | 2.39× |
| Update Center Small (minified) | 24,682 | 8,933 | 21,285 | 1.16× |
| Update Center Small (prettified) | 25,358 | 7,397 | 742 | 3.43× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 26,496 | 2,532 | 15,110 | 1.75× |
| Prettify | 5,090 | 3,286 | 2,716 | 1.55× |

#### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,289 | 150 | 8.59× |
| Double | 485 | 260 (n/c) | 1.87× |
| Int64 | 382 | 113 | 3.38× |
| String | 2,494 | 1,049 (n/c) | 2.38× |
| Uint64 | 406 | 131 | 3.11× |
| Apache Builds (minified) | 7,148 | 2,687 | 2.66× |
| Apache Builds (prettified) | 7,105 | 2,978 | 2.39× |
| Canada (minified) | 898 | 656 | 1.37× |
| Canada (prettified) | 2,393 | 1,806 | 1.32× |
| CitmCatalog (minified) | 5,751 | 2,695 | 2.13× |
| CitmCatalog (prettified) | 6,928 | 4,198 | 1.65× |
| Discord (minified) | 6,464 | 2,728 | 2.37× |
| Discord (prettified) | 6,596 | 2,667 | 2.47× |
| Github Events (minified) | 6,689 | 3,454 | 1.94× |
| Github Events (prettified) | 5,508 | 2,237 | 2.46× |
| Google Maps Response (minified) | 6,419 | 2,460 | 2.61× |
| Google Maps Response (prettified) | 8,158 | 3,468 | 2.35× |
| Instruments (minified) | 8,064 | 2,709 | 2.98× |
| Instruments (prettified) | 8,208 | 2,510 | 3.27× |
| Marine IK (minified) | 1,104 (n/c) | 426 | 2.59× |
| Marine IK (prettified) | 3,635 | 1,861 | 1.95× |
| Mesh (minified) | 1,060 | 667 | 1.59× |
| Mesh (prettified) | 1,676 | 1,150 | 1.46× |
| Semantic Scholar (minified) | 4,878 | 2,600 | 1.88× |
| Semantic Scholar (prettified) | 4,273 | 2,688 | 1.59× |
| Twitter (minified) | 8,785 | 2,850 | 3.08× |
| Twitter (prettified) | 3,861 | 1,975 | 1.96× |
| Update Center (minified) | 6,366 | 1,890 | 3.37× |
| Update Center (prettified) | 1,897 | 2,160 | 0.88× |
| Apache Builds Small (minified) | 6,275 | 2,340 | 2.68× |
| Apache Builds Small (prettified) | 6,018 | 2,325 | 2.59× |
| Canada Small (minified) | 990 | 698 | 1.42× |
| Canada Small (prettified) | 2,637 | 1,961 | 1.35× |
| CitmCatalog Small (minified) | 5,128 | 2,316 | 2.21× |
| CitmCatalog Small (prettified) | 4,961 | 2,883 | 1.72× |
| Discord Small (minified) | 5,912 | 2,588 | 2.28× |
| Discord Small (prettified) | 4,560 | 1,783 | 2.56× |
| Github Events Small (minified) | 6,836 (n/c) | 2,845 | 2.40× |
| Github Events Small (prettified) | 5,902 | 2,923 | 2.02× |
| Google Maps Response Small (minified) | 5,966 | 2,233 | 2.67× |
| Google Maps Response Small (prettified) | 7,779 | 3,495 | 2.23× |
| Instruments Small (minified) | 7,885 | 1,556 | 5.07× |
| Instruments Small (prettified) | 6,518 | 1,706 | 3.82× |
| Marine IK Small (minified) | 1,001 | 551 | 1.82× |
| Marine IK Small (prettified) | 4,064 | 1,886 | 2.16× |
| Mesh Small (minified) | 1,076 | 565 | 1.90× |
| Mesh Small (prettified) | 1,673 | 1,036 | 1.61× |
| Semantic Scholar Small (minified) | 8,811 | 3,812 | 2.31× |
| Semantic Scholar Small (prettified) | 6,422 | 3,413 | 1.88× |
| Twitter Small (minified) | 6,799 | 3,220 | 2.11× |
| Twitter Small (prettified) | 4,129 | 2,766 | 1.49× |
| Update Center Small (minified) | 9,420 | 4,432 | 2.13× |
| Update Center Small (prettified) | 7,490 | 3,784 | 1.98× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,281 | 1,063 | 11,706 | 1.13× |
| Prettify | 2,377 | 1,468 | 598 | 1.62× |

#### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,916 | 369 | 7.90× |
| Double | 725 | 383 | 1.89× |
| Int64 | 893 | 338 | 2.65× |
| String | 4,032 | 2,412 | 1.67× |
| Uint64 | 928 | 342 | 2.72× |
| Apache Builds (minified) | 14,883 | 4,628 | 3.22× |
| Apache Builds (prettified) | 16,282 | 4,630 | 3.52× |
| Canada (minified) | 1,324 | 702 | 1.89× |
| Canada (prettified) | 3,401 | 2,523 | 1.35× |
| CitmCatalog (minified) | 7,479 | 3,986 | 1.88× |
| CitmCatalog (prettified) | 11,052 | 4,898 | 2.26× |
| Discord (minified) | 11,669 | 3,924 | 2.97× |
| Discord (prettified) | 13,694 | 3,272 | 4.19× |
| Github Events (minified) | 12,929 | 4,180 | 3.09× |
| Github Events (prettified) | 13,331 | 3,480 | 3.83× |
| Google Maps Response (minified) | 7,934 | 3,048 | 2.60× |
| Google Maps Response (prettified) | 13,550 | 4,357 | 3.11× |
| Instruments (minified) | 13,410 | 2,817 | 4.76× |
| Instruments (prettified) | 15,046 | 3,997 | 3.76× |
| Marine IK (minified) | 1,538 | 460 | 3.35× |
| Marine IK (prettified) | 5,173 | 2,686 | 1.93× |
| Mesh (minified) | 1,427 | 689 | 2.07× |
| Mesh (prettified) | 2,502 | 1,207 | 2.07× |
| Semantic Scholar (minified) | 7,568 | 3,876 | 1.95× |
| Semantic Scholar (prettified) | 6,537 | 3,778 | 1.73× |
| Twitter (minified) | 14,759 | 5,071 | 2.91× |
| Twitter (prettified) | 7,478 | 3,912 | 1.91× |
| Update Center (minified) | 8,831 | 2,672 | 3.30× |
| Update Center (prettified) | 3,175 | 2,887 | 1.10× |
| Apache Builds Small (minified) | 6,947 | 2,342 | 2.97× |
| Apache Builds Small (prettified) | 8,169 | 2,807 | 2.91× |
| Canada Small (minified) | 1,309 | 724 | 1.81× |
| Canada Small (prettified) | 3,909 | 2,583 | 1.51× |
| CitmCatalog Small (minified) | 5,164 | 2,114 | 2.44× |
| CitmCatalog Small (prettified) | 6,713 | 2,278 | 2.95× |
| Discord Small (minified) | 7,190 | 1,889 | 3.81× |
| Discord Small (prettified) | 7,998 | 1,776 | 4.50× |
| Github Events Small (minified) | 5,567 | 2,422 | 2.30× |
| Github Events Small (prettified) | 6,055 | 2,096 | 2.89× |
| Google Maps Response Small (minified) | 7,269 | 2,475 | 2.94× |
| Google Maps Response Small (prettified) | 11,289 | 3,675 | 3.07× |
| Instruments Small (minified) | 7,900 | 1,478 | 5.35× |
| Instruments Small (prettified) | 9,931 | 2,134 | 4.65× |
| Marine IK Small (minified) | 1,809 | 556 | 3.25× |
| Marine IK Small (prettified) | 5,990 | 2,584 | 2.32× |
| Mesh Small (minified) | 1,328 | 560 | 2.37× |
| Mesh Small (prettified) | 2,435 | 1,036 | 2.35× |
| Semantic Scholar Small (minified) | 8,913 | 2,937 | 3.04× |
| Semantic Scholar Small (prettified) | 9,358 | 2,601 | 3.60× |
| Twitter Small (minified) | 5,850 | 2,783 | 2.10× |
| Twitter Small (prettified) | 6,565 | 2,025 | 3.24× |
| Update Center Small (minified) | 10,800 | 4,293 | 2.52× |
| Update Center Small (prettified) | 10,575 | 3,650 | 2.90× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 19,161 | 1,942 | 17,660 | 1.09× |
| Prettify | 4,087 | 2,762 | 1,815 | 1.48× |

#### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 3,385 | 521 | 1,045 | 3.24× |
| Double | 758 | 647 | 601 | 1.17× |
| Int64 | 1,143 | 484 | 888 | 1.29× |
| String | 4,173 | 3,137 | 3,580 | 1.17× |
| Uint64 | 1,279 | 502 | 922 | 1.39× |
| Apache Builds (minified) | 18,780 | 5,218 | 11,893 | 1.58× |
| Apache Builds (prettified) | 17,518 | 5,045 | 444 | 3.47× |
| Canada (minified) | 1,232 | 1,147 | 1,106 | 1.07× |
| Canada (prettified) | 3,323 | 2,949 | 321 | 1.13× |
| CitmCatalog (minified) | 8,453 | 4,336 | 8,563 | 0.99× |
| CitmCatalog (prettified) | 11,748 | 5,335 | 398 | 2.20× |
| Discord (minified) | 11,512 | 5,024 | 10,991 | 1.05× |
| Discord (prettified) | 12,566 | 5,020 | 386 | 2.50× |
| Github Events (minified) | 12,303 | 6,040 | 10,399 | 1.18× |
| Github Events (prettified) | 11,525 | 4,673 | 469 | 2.47× |
| Google Maps Response (minified) | 10,428 | 3,014 | 8,714 | 1.20× |
| Google Maps Response (prettified) | 15,742 | 4,878 | 371 | 3.23× |
| Instruments (minified) | 13,768 | 3,611 | 13,601 | 1.01× |
| Instruments (prettified) | 13,328 | 4,113 | 337 | 3.24× |
| Marine IK (minified) | 1,453 | 747 | 1,041 | 1.40× |
| Marine IK (prettified) | 4,996 | 3,039 | 343 | 1.64× |
| Mesh (minified) | 1,344 | 1,194 | 1,318 | 1.02× |
| Mesh (prettified) | 2,345 | 1,922 | 245 | 1.22× |
| Semantic Scholar (minified) | 7,938 | 4,585 | 5,526 | 1.44× |
| Semantic Scholar (prettified) | 6,621 | 4,078 | 346 (n/c) | 1.62× |
| Twitter (minified) | 14,547 | 6,201 | 11,504 | 1.26× |
| Twitter (prettified) | 6,968 | 4,117 | 377 | 1.69× |
| Update Center (minified) | 8,907 | 3,075 | 6,112 | 1.46× |
| Update Center (prettified) | 3,368 | 3,124 | 353 | 1.08× |
| Apache Builds Small (minified) | 7,790 | 3,247 | 6,009 | 1.30× |
| Apache Builds Small (prettified) | 8,207 | 2,835 | 392 | 2.89× |
| Canada Small (minified) | 1,186 | 1,256 | 1,215 | 0.94× |
| Canada Small (prettified) | 3,545 | 2,778 | 335 | 1.28× |
| CitmCatalog Small (minified) | 5,097 | 2,629 | 5,146 | 0.99× |
| CitmCatalog Small (prettified) | 7,066 | 2,089 | 368 | 3.38× |
| Discord Small (minified) | 7,043 | 3,254 | 6,061 | 1.16× |
| Discord Small (prettified) | 7,509 | 2,501 | 350 | 3.00× |
| Github Events Small (minified) | 5,923 | 3,940 | 5,200 | 1.14× |
| Github Events Small (prettified) | 6,257 | 2,843 | 375 | 2.20× |
| Google Maps Response Small (minified) | 8,426 | 2,576 | 7,530 | 1.12× |
| Google Maps Response Small (prettified) | 12,838 | 4,552 | 393 | 2.82× |
| Instruments Small (minified) | 7,839 | 3,193 | 6,538 | 1.20× |
| Instruments Small (prettified) | 8,489 | 2,127 | 368 | 3.99× |
| Marine IK Small (minified) | 1,783 | 932 | 1,329 | 1.34× |
| Marine IK Small (prettified) | 5,534 | 2,741 | 389 | 2.02× |
| Mesh Small (minified) | 964 | 947 | 1,117 | 0.86× |
| Mesh Small (prettified) | 2,067 | 1,313 | 222 | 1.58× |
| Semantic Scholar Small (minified) | 8,841 | 4,703 | 7,776 | 1.14× |
| Semantic Scholar Small (prettified) | 8,366 | 2,938 | 425 | 2.85× |
| Twitter Small (minified) | 6,082 | 4,154 | 5,247 | 1.16× |
| Twitter Small (prettified) | 6,161 | 2,188 | 402 | 2.82× |
| Update Center Small (minified) | 12,080 | 5,862 | 9,782 | 1.23× |
| Update Center Small (prettified) | 10,079 | 3,901 | 506 | 2.58× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 16,934 | 1,841 | 14,560 | 1.16× |
| Prettify | 3,298 | 2,551 | 1,803 | 1.29× |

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
