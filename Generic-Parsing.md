# Schema-Free, On Demand: Generic JSON Parsing in Jsonifier

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

---

## Abstract

`jsonifier::generic` is a generic/schemaless API similar to On Demand in simdjson. Where it diverges is that it also allocates a field-index map for efficiently parsing out-of-order JSON keys, as well as offering a `minified` NTTP (non-type template parameter) for efficiently skipping whitespace handling, defined at compile time.

Across eleven builds, Jsonifier wins 4,178 of 4,290 single-document tests against simdjson, ties 41 and loses 71.

---

## 1. Background: why On Demand is hard to beat

One day we had shown someone our schema-aware parsing and serializing results against simdjson, and they caveated the results with: "Well, simdjson is primarily a generic/schemaless parser." So we said: "Is that right? Brb."

simdjson's On Demand API [1] does not build a DOM. It runs stage 1 over the document, and then parses each value when the caller asks for it. Values that nobody asks for are skipped. Its documentation tells you to consume each value only once, and to ask for keys in the order that they appear in, for better performance.

## 2. Design goals

We wanted it to parse JSON in a generic/schemaless context, where you did not know the keys in a "constexpr defined" fashion, the same as simdjson, but without the performance degradation associated with parsing keys in an out-of-order fashion that simdjson exhibits.

The API of `jsonifier::generic` [4] is shaped like On Demand's, but you can read a value more than once.

If you know that a document is minified, you can set `minified` to true at compile time, which skips the whitespace handling around keys and strings. It's a promise, so don't set it for a document that could have whitespace between its tokens.

## 3. Architecture

### 3.1 The tape

`jsonifier::generic` runs the stage 1 that is described in *Batched Drain, Fused Scan* [3]. It writes one `uint32_t` index per structural character, opening quote, and start of a number, `true`, `false` or `null`, and then the document's length, to mark the end. A document that is a single value skips the SIMD scan, and gets a tape with one entry. That includes a single string here.

### 3.2 A shared forward cursor

`jsonifier::generic` traverses over the indices of the detected structural characters, in order to facilitate rapidly skipping non-parsed members.

The whole document shares one cursor. If you go back to an object that you already read past, the cursor jumps back to where the object started, so you can read it again.

### 3.3 Finding fields

First, `findFieldUnordered(key)` checks the next key in the document. If that is not the key being searched for, it searches the rest of the object, returning to the start. If the key is not found, it looks once more, decoding any escaped keys.

Objects that are read out of order get faster lookups, which §5 covers. `findField(key)` is the ordered version, like simdjson's `find_field`. It only searches forward, and then looks once more for escaped keys. If the key is missing, the value that they return holds an error code.

### 3.4 Build-time CPU selection

During CMake config time, Jsonifier executes a single binary that detects the CPU architecture on the current system, or allows you to manually override this with CMake cache values, through our CMake library [voided-hw-detection](https://github.com/nihilai-collective/voided-hw-detection). We pick the instruction set at build time because it allows for easier force-inlining of the various functions. The trade-offs are in *Two Stages, On Demand* [2], §7.

## 4. Zero-copy strings

When you read a string as a `string_view`, it checks to ensure that the value can be pointed to directly, without any escape characters, then points the `string_view`'s pointer to the input buffer memory that would represent the string. Otherwise, if it detects escape characters, it decodes the string into a separate buffer, and points there instead.

The string is checked for valid UTF-8 when it is read.

## 5. The field index: making out-of-order reads cheap

Reading an object's keys in reverse is slow, because the search in §3.3 has to run to the end of the object's keys, then start over from the beginning.

### 5.1 The map

The field-index map uses a method inspired by [Abseil's `flat_hash_map`](https://abseil.io/about/design/swisstables), where you use SIMD instructions to identify the byte within a given bucket that matches that possible key's hashed lower 7 bits.

A bucket is 16 slots here. When a byte matches, the map compares the full hash, the object and the key itself, and then returns where that key is on the tape. It doesn't store a copy of the key. The object is part of the hash, so one map can serve the whole document.

### 5.2 The lesson: whole-document indexing lost

First, we tried instantiating a field-index map for the locations of the members represented by the keys which were keying the index map. Then we found that this ran more slowly on small objects, so we set up a cutoff to ensure we only instantiated it if it paid for itself.

The test that showed it was Marine IK read in reverse, which ran 2.1 to 2.4 times slower with the map than without it. Most of its objects only have 3 to 6 fields.

### 5.3 Waiting until an object earns an index

Each object counts how many keys have been skipped in it. Once that count reaches a threshold, *T*, its keys go into the map. This is the first A/B of that counter, with *T* = 16:

| Test | Compiler | No index | Whole-doc index | Index after 16 skipped keys | vs simdjson |
|---|---|---|---|---|---|
| Marine IK Reverse (min) | GCC 16 | 7.49 ms | 17.1 ms | 6.24 ms | +79% |
| Marine IK Reverse (pretty) | GCC 16 | 8.77 ms | 18.0 ms | 7.42 ms | +61% |
| Marine IK Reverse (min) | Clang 24 | 8.03 ms | 19.2 ms | 6.48 ms | +42% |
| Marine IK Reverse (pretty) | Clang 24 | 8.86 ms | 20.0 ms | 7.25 ms | +40% |

*The "no index" and "index after 16 skipped keys" columns come from one A/B run and the "whole-doc index" column from another; each value is the median of 3 rounds, built with the CI flags. The "vs simdjson" column compares the "index after 16 skipped keys" build against simdjson in that same run. This A/B and the sweep in §5.4 were run while the design was being worked out, on an earlier version of the suite whose documents included Random, which is not in the corpus of §6.*

### 5.4 Choosing the threshold: a parameter sweep

We ran a cartesian sweep, with *T* at 2, 4, 8 and 16, on four builds, before the changes in §5.5 and §5.6. The results did not surprise us. This is Jsonifier's margin over simdjson on the two reverse tests that were the most sensitive to *T*:

| Build | Test | *T* = 16 | *T* = 8 | *T* = 4 | *T* = 2 |
|---|---|---|---|---|---|
| Linux / GCC | Marine IK Reverse (min) | +74% | +82% | +11% | +39% |
| Linux / GCC | Random Reverse (min) | +29% | +37% | +42% | **−26%** |
| Linux / Clang | Marine IK Reverse (min) | +39% | +51% | **−14%** | +13% |
| Linux / Clang | Random Reverse (min) | +34% | +39% | +55% | **−25%** |
| macOS / Clang | Marine IK Reverse (min) | n/c | +55% | **−6%** | n/c |
| macOS / Clang | Random Reverse (min) | tie | n/c | +43% | **−27%** |
| macOS / GCC | Random Reverse (min) | +32% | +35% | n/c | **−38%** |

*"n/c" means the result did not converge in that run.*

At *T* = 2, Random loses on all four builds. At *T* = 4, Marine IK loses on two of them. Neither 8 nor 16 lost a reverse test that converged. These are the values that Jsonifier uses now:

| Build | *T* | Basis |
|---|---|---|
| Linux / GCC | 8 | swept |
| Linux / Clang | 8 | swept |
| macOS / GCC | 8 | swept |
| macOS / Clang | 16 | swept |
| Windows / MSVC | 8 | not swept |

On macOS/Clang, 16 did better on Twitter and Discord, and 8 did better on Google Maps and Instruments.

### 5.5 Requiring evidence of out-of-order access

If you only read a few keys from a large object, you skip a lot of keys, even when you read them in order. So the count of skipped keys isn't enough on its own. An object also has to send the search back to its start twice before it gets indexed. Then the next search indexes all of its keys at once.

### 5.6 Small objects: a key trail and a direction score

For objects with at most 16 keys, we just run a linear scan through them, given the small amount of overhead relative to building the entire hash map. The first search that has to go back to the start records where each key is (the key trail), so that later searches can check that list without skipping over any values.

Each document also keeps a score from 0 to 8, which goes up when a key is found behind the cursor, and down when one is found ahead of it. At 4 or more, it searches behind the cursor first.

## 6. Methodology

We wanted to test for both new and reused objects, because we wanted to ensure that we were as performant as possible in as many reasonably realistic parsing contexts as there are. The same goes for the small copies of each document. We added the sparse tests to match the "sparse parsing" nature of the `find_tweet` et al. benchmarks from simdjson's own harness, which only read a few fields and skip the rest.

- **Harness:** Json-Performance [5], branch `generic-parsing-main`.
- **Tests:** 5 POD tests, plus 12 documents (Apache Builds, Canada, CitmCatalog, Discord, Github Events, Google Maps, Instruments, Marine IK, Mesh, Semantic Scholar, Twitter and Update Center), minified and prettified, and "Small" copies of each (at most 5 KiB minified). That makes 390 results per build.
- **Reading order:** each document is read in full and sparsely, both in order and with every object's keys in reverse. The in-order tests use `findField` and `find_field`, and the reverse ones use `findFieldUnordered` and `find_field_unordered`.
- **Fresh and reused:** with new ("fresh") objects, the time includes allocating and freeing the memory. Reused objects are cleared off the clock and keep their capacity, so that only the parsing is timed. Of the POD types, only String has a reused test.
- **Minified input:** we set `minified` to true for the minified documents and the POD tests, because it is something that we offer as part of our public API. simdjson isn't told that a document is minified, and we have not measured how much it helps us. It is off for the streams and the prettified documents. On the prettified documents, Jsonifier went 928-11-21 in §7, and 1,118-10-24 in §9.
- **Correctness:** Jsonifier's stage-1 tape matches simdjson's at all 4,811,236 positions, across the 12 full-size documents in both forms and the 5 POD types. That was checked on CI, on the 5 AVX2 and NEON builds (Jsonifier `3fbc649`, December 30, 2026) and 3 AVX-512 builds (Jsonifier `d95b7fa`, December 29, 2026), against simdjson `347314131`.
- **Sampling:** a number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie.
- **Convergence:** the limits are an RSE of 5% and a mean shift of 2.5% on x86, and 10% and 5% on NEON. 92 of the 1,950 single-document results and 32 of the 170 streaming results did not converge. Those still count, and are marked (n/c) in the tables.
- **Builds:**

| Build | Stage-1 kernel | Converged, full size | Converged, small | Converged, total |
|---|---|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 183 / 198 | 192 / 192 | 375 / 390 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 185 / 198 | 191 / 192 | 376 / 390 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 142 / 198 | 185 / 192 | 327 / 390 |

Every build ran Jsonifier `d95b7fa`, simdjson `347314131` and BenchmarkSuite `58bec3d`, on December 29 and 30, 2026. The x86 builds ran on an Intel Core i9-14900KF, and the NEON builds on virtualized Apple M1 machines on CI.

## 7. Results

In the per-test tables, each cell gives the fresh result, then the reused result, as Jsonifier's throughput relative to simdjson On Demand's. Results marked (n/c) did not converge.

### 7.1 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / Clang | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / GCC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 196-0-1 |
| macOS / GCC | 5-0-0 | 24-0-0 | 24-0-0 | 22-0-2 | 23-1-0 | 24-0-0 | 24-0-0 | 22-2-0 | 24-0-0 | 192-3-2 |
| macOS / Clang | 5-0-0 | 22-0-2 | 24-0-0 | 20-1-3 | 22-2-0 | 22-0-2 | 24-0-0 | 21-1-2 | 22-0-2 | 182-4-11 |
| **All** | **25-0-0** | **118-0-2** | **120-0-0** | **114-1-5** | **117-3-0** | **117-0-3** | **120-0-0** | **115-3-2** | **118-0-2** | **964-7-14** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| Linux / Clang | 1-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 192-0-1 |
| Linux / GCC | 1-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 191-1-1 |
| macOS / GCC | 1-0-0 | 23-1-0 | 24-0-0 | 21-1-2 | 23-1-0 | 24-0-0 | 24-0-0 | 20-3-1 | 24-0-0 | 184-6-3 |
| macOS / Clang | 1-0-0 | 20-1-3 | 24-0-0 | 20-2-2 | 22-1-1 | 24-0-0 | 24-0-0 | 19-2-3 | 22-1-1 | 176-7-10 |
| **All** | **5-0-0** | **113-3-4** | **120-0-0** | **113-3-4** | **117-2-1** | **119-0-1** | **120-0-0** | **111-5-4** | **118-1-1** | **936-14-15** |


Each cell is wins-ties-losses.

Across all 1,950 single-document results, Jsonifier won 1,900, tied 21 and lost 29: 964-7-14 with fresh output objects and 936-14-15 with reused ones.

- **Reverse order:** Jsonifier won all 480 results, at both sizes.
- **By build:** Windows/MSVC won all 390. Linux/Clang went 389-0-1, Linux/GCC 387-1-2, macOS/GCC 376-9-5 and macOS/Clang 358-11-21.
- **Reused output objects:** reuse speeds up both libraries, by a median of 8.1% to 16.1% for Jsonifier and 6.9% to 12.5% for simdjson, depending on the build.

### 7.2 POD tests

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Bool | +42.1% | +9.2% | +25.8% | +18.8% | +34.0% |
| Double | +60.6% | +39.3% | +41.5% | +68.3% | +55.1% (n/c) |
| Int64 | +63.9% (n/c) | +46.6% | +58.7% | +67.6% | +88.3% (n/c) |
| String | +9.7% / +129.8% (n/c) | +11.2% / +47.0% | +13.1% / +57.3% | +40.8% / +157.9% | +47.5% (n/c) / +86.1% |
| Uint64 | +64.0% | +56.1% | +61.2% | +71.8% | +56.1% (n/c) |

### 7.3 Documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +20.0% / +27.4% | +21.4% / +31.6% | +13.6% / +35.2% | +45.9% / +96.6% | +25.7% / +35.0% |
| Apache Builds (pretty) | +19.1% / +30.7% | +10.6% / +29.2% | +19.8% / +29.3% | +70.0% / +57.7% | +22.8% / +20.6% |
| Canada (min) | +42.0% / +49.4% | +3.9% / +4.5% | +12.6% / +15.1% | +24.5% (n/c) / +32.6% (n/c) | +12.7% (n/c) / +36.3% (n/c) |
| Canada (pretty) | +47.2% / +50.6% | +3.0% / +26.2% | +13.8% / +17.9% | +36.3% / +33.3% | +33.6% (n/c) / +30.1% |
| CitmCatalog (min) | +20.9% / +15.6% | +18.4% / +19.3% | +15.5% / +16.2% | +11.1% / tie | +15.9% / +71.8% |
| CitmCatalog (pretty) | +13.0% / +13.5% | +13.6% / +14.1% | +12.3% / +12.5% | +9.1% (n/c) / +4.4% | +10.3% / +12.0% |
| Discord (min) | +21.6% / +36.0% | +38.4% / +52.3% | +35.4% / +46.1% | +29.0% / +49.4% | +47.8% / +67.7% |
| Discord (pretty) | +20.6% / +37.3% | +33.5% / +42.6% | +20.3% / +31.8% | +32.8% / +40.6% | +20.1% / +32.9% |
| Github Events (min) | +18.1% / +34.2% | +36.3% / +46.7% | +30.8% / +39.6% | +57.1% / +71.4% | +61.0% / +131.8% |
| Github Events (pretty) | +20.4% / +29.0% | +31.7% / +36.1% | +20.7% / +23.3% | +40.9% / +51.9% | +50.0% / +29.3% |
| Google Maps (min) | +24.5% / +36.9% | +33.3% / +35.8% | +28.6% / +31.0% | +23.4% / +37.8% | +18.1% / tie |
| Google Maps (pretty) | +25.2% / +27.1% | +27.0% / +30.1% | +19.5% / +19.1% | +34.2% / +40.0% | +21.4% / +15.4% |
| Instruments (min) | +32.4% / +37.1% | +32.6% / +38.2% | +23.1% / +26.9% | +28.0% / +32.6% | +38.8% / +62.4% (n/c) |
| Instruments (pretty) | +26.2% / +26.2% | +28.5% / +32.1% | +19.3% / +21.1% | +26.7% / +25.0% | +10.7% (n/c) / −11.1% (n/c) |
| Marine IK (min) | +18.1% (n/c) / +20.6% | +1.2% / −0.6% | +0.7% / tie | +10.0% / +5.6% | +9.5% / +21.8% (n/c) |
| Marine IK (pretty) | +17.8% / +20.0% | +1.5% / +3.4% | +4.8% / +3.5% | +12.1% / +13.8% | +44.1% (n/c) / −8.5% (n/c) |
| Mesh (min) | +31.5% / +26.7% | +19.2% / +18.0% | +19.8% / +16.9% | +36.2% / +34.2% | +33.6% / +27.7% |
| Mesh (pretty) | +28.9% / +21.4% | +19.5% / +17.4% | +17.4% / +14.7% | +30.4% / +29.8% | +65.9% (n/c) / +41.8% |
| Semantic Scholar (min) | +18.0% / +11.2% | +13.3% / +14.1% | +11.6% / +15.8% | +25.1% / +14.6% | +18.0% / +23.5% |
| Semantic Scholar (pretty) | +8.4% / +11.5% | +10.6% / +11.5% | +9.0% / +11.2% | +15.8% / +22.3% | +21.6% / +21.3% |
| Twitter (min) | +36.8% / +48.4% | +20.9% / +19.6% | +17.3% / +21.8% | +32.2% / +39.2% | +6.0% / +68.0% |
| Twitter (pretty) | +36.8% / +49.5% | +17.4% / +15.3% | +7.9% / +12.0% | +18.3% / +29.4% | −4.6% / −15.5% |
| Update Center (min) | +7.7% / +20.4% | +19.0% / +18.8% | +13.1% / +16.3% | +31.1% / +39.3% | +16.9% (n/c) / +49.2% (n/c) |
| Update Center (pretty) | +15.4% / +12.3% | +12.7% / +12.0% | +8.8% / +10.7% | +19.0% / +25.2% | −8.6% / +34.8% (n/c) |

### 7.4 Documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +39.4% / +53.7% | +50.8% / +81.0% | +59.5% / +78.3% | +78.6% / +88.1% (n/c) | +76.3% / +133.9% |
| Apache Builds (pretty) | +39.6% / +41.9% | +51.3% / +70.5% | +47.9% / +75.2% | +77.1% / +79.5% | +71.1% / +85.2% |
| Canada (min) | +40.0% / +53.0% | +5.2% / +7.2% | +20.4% / +18.7% | +43.5% / +43.8% | +33.5% / +48.5% |
| Canada (pretty) | +42.1% / +47.7% | +6.8% / +6.4% | +7.7% / +19.7% | +41.5% / +45.5% (n/c) | +39.9% / +47.4% |
| CitmCatalog (min) | +43.3% / +45.5% | +60.5% / +65.3% | +62.3% / +67.7% | +94.9% / +53.6% (n/c) | +115.7% / +74.8% |
| CitmCatalog (pretty) | +46.7% / +50.8% | +54.9% / +59.5% | +57.7% / +60.7% | +79.2% / +67.5% | +66.6% / +92.1% (n/c) |
| Discord (min) | +195.2% / +247.2% | +276.7% / +320.4% | +253.0% / +280.9% | +261.0% / +291.5% | +401.5% (n/c) / +357.8% |
| Discord (pretty) | +170.8% / +223.9% | +234.9% / +269.0% | +226.0% / +242.9% | +220.1% / +250.9% | +289.3% (n/c) / +306.6% |
| Github Events (min) | +85.8% / +107.0% | +112.9% / +131.2% | +94.5% / +111.1% | +99.9% / +119.5% | +328.8% (n/c) / +124.2% |
| Github Events (pretty) | +95.3% / +94.8% | +92.8% / +108.0% | +80.7% / +92.8% | +80.7% / +92.7% | +75.4% (n/c) / +107.4% (n/c) |
| Google Maps (min) | +9.6% / +14.0% | +16.4% / +19.3% | +7.8% / +9.2% | +28.3% / +30.0% | +25.6% / +31.1% |
| Google Maps (pretty) | +11.2% / +13.9% | +10.5% / +13.0% | +8.9% / +8.6% | +30.7% / +28.0% | +2.6% / +10.6% (n/c) |
| Instruments (min) | +174.5% / +185.1% | +199.4% / +204.2% | +145.7% / +150.7% | +136.1% / +152.4% | +301.1% / +265.2% |
| Instruments (pretty) | +156.2% / +176.6% (n/c) | +175.2% / +179.4% | +117.5% / +120.9% | +118.2% / +122.8% | +184.0% (n/c) / +310.7% (n/c) |
| Marine IK (min) | +56.5% (n/c) / +65.5% | +49.8% / +52.1% | +48.7% / +52.9% | +81.0% / +92.8% | +74.1% (n/c) / +89.5% (n/c) |
| Marine IK (pretty) | +62.9% / +65.8% | +49.1% / +57.4% | +50.3% / +54.9% | +64.8% / +80.3% | +82.3% (n/c) / +133.9% (n/c) |
| Mesh (min) | +62.8% / +58.9% | +57.0% / +57.0% | +59.0% / +58.0% | +81.2% / +87.2% | +92.1% (n/c) / +80.7% |
| Mesh (pretty) | +60.4% / +57.5% | +56.7% / +57.9% | +58.4% / +57.6% | +77.2% / +76.1% | +79.5% (n/c) / +50.1% |
| Semantic Scholar (min) | +39.4% (n/c) / +46.3% (n/c) | +37.7% / +41.4% | +32.8% / +37.0% | +42.1% (n/c) / +33.6% | +51.4% / +56.7% (n/c) |
| Semantic Scholar (pretty) | +16.9% (n/c) / +32.5% | +31.0% / +37.7% | +26.0% / +29.9% | +37.2% (n/c) / +22.9% (n/c) | +108.1% (n/c) / +73.9% (n/c) |
| Twitter (min) | +151.5% / +139.5% | +125.9% / +137.9% | +109.5% / +119.3% | +116.9% / +122.0% | +187.6% / +188.2% (n/c) |
| Twitter (pretty) | +121.0% / +128.1% (n/c) | +113.2% / +120.8% | +89.4% / +96.3% | +93.3% / +97.5% | +234.3% (n/c) / +203.1% |
| Update Center (min) | +72.8% / +86.5% | +79.0% / +90.3% | +67.5% / +81.6% | +82.2% / +99.3% | +124.5% (n/c) / +104.2% (n/c) |
| Update Center (pretty) | +73.5% / +64.2% (n/c) | +63.5% / +73.3% | +58.6% / +66.8% | +67.5% / +78.3% | +118.9% (n/c) / +144.7% |

### 7.5 Documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +28.3% / +36.2% | +25.4% / +38.2% | +39.3% / +53.8% | +53.8% (n/c) / +68.2% | +41.6% / +43.8% |
| Apache Builds (pretty) | +21.7% / +39.6% | +34.3% / +32.4% | +39.2% / +41.5% | +63.5% / +89.3% | +27.5% / +35.0% |
| Canada (min) | +23.7% / +24.0% | +12.9% / +15.2% | +22.5% / +21.4% | +22.7% / +32.8% | +26.5% / +22.2% |
| Canada (pretty) | +23.9% / +22.4% | +12.5% / +9.0% | +21.7% / +20.9% | +33.3% / +26.9% | +17.1% / +16.3% |
| CitmCatalog (min) | +7.6% / +11.9% | +14.2% / +12.9% | +5.7% / +3.6% | +10.4% / tie | +6.3% / +3.7% |
| CitmCatalog (pretty) | +16.0% / +13.3% | +8.5% / +6.1% | +12.9% / +12.5% | +19.2% / +16.2% | +5.8% / tie |
| Discord (min) | +21.2% / +23.0% | +14.5% / +18.1% | +11.3% / +14.9% | +31.8% / +38.5% | +34.8% (n/c) / tie (n/c) |
| Discord (pretty) | +22.4% / +22.8% | +11.0% / +13.2% | +9.2% / +14.1% | +30.1% / +38.2% | +16.3% / +17.3% |
| Github Events (min) | +23.9% / +24.9% | +21.3% / +25.1% | +20.0% / +23.8% | +39.0% / +45.0% | +30.8% (n/c) / +32.8% (n/c) |
| Github Events (pretty) | +18.6% / +23.8% | +17.5% / +19.5% | +14.0% / +14.5% | +27.7% / +35.5% | tie / +16.7% |
| Google Maps (min) | +21.7% / +23.6% | +13.7% / +12.5% | +4.0% / +6.6% | +7.0% / +3.5% | −7.1% / +3.0% |
| Google Maps (pretty) | +24.5% / +27.8% | +17.1% / +16.4% | +10.0% / +12.4% | +13.8% / +13.3% | −9.8% / −9.6% |
| Instruments (min) | +20.3% / +24.8% | +22.4% / +20.9% | +14.0% / +14.5% | +15.0% / +17.4% | +5.4% / +9.4% |
| Instruments (pretty) | +19.2% / +22.3% | +13.0% / +13.0% | +13.1% / +12.9% | +22.3% / +21.6% | −6.7% / −3.0% |
| Marine IK (min) | +6.9% / +5.1% | +17.1% / +18.4% | +10.2% / +10.5% | −6.0% / −3.6% | +17.0% / +3.7% |
| Marine IK (pretty) | +14.6% / +16.1% | +5.3% / +5.5% | +13.7% / +13.7% | +12.2% / +12.9% | +20.4% / +20.1% |
| Mesh (min) | +23.4% / +15.4% | +23.8% / +18.8% | +17.8% / +14.9% | +31.4% / +27.8% | +57.9% (n/c) / +30.6% |
| Mesh (pretty) | +24.2% / +15.3% | +20.8% / +15.8% | +16.5% / +11.5% | +27.0% / +22.4% | +31.0% / +8.0% |
| Semantic Scholar (min) | +13.9% / +13.3% (n/c) | +11.1% / +13.3% | +8.3% / +8.6% | +13.5% (n/c) / +10.4% | +16.6% (n/c) / +42.9% (n/c) |
| Semantic Scholar (pretty) | +15.0% (n/c) / +11.3% (n/c) | +4.8% / +5.8% | +6.4% / +6.1% | −17.3% (n/c) / −10.7% | +67.7% / +61.8% (n/c) |
| Twitter (min) | +73.4% / +70.4% | +20.5% / +21.7% | +18.5% / +19.4% | +49.9% / +37.2% | +26.7% / +27.2% |
| Twitter (pretty) | +54.7% / +59.1% | +11.4% / +11.3% | +11.8% / +11.7% | +17.2% / +30.2% | +37.7% / +32.8% |
| Update Center (min) | +23.5% / +29.6% | +12.0% / +16.7% | +15.6% / +19.7% | +28.3% / +26.8% | +31.4% / +24.2% |
| Update Center (pretty) | +17.8% / +21.5% | +5.9% / +10.4% | +6.6% / +14.0% | +14.8% / +13.9% | +25.2% / +19.6% (n/c) |

### 7.6 Documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +11.9% / +24.6% | +18.2% / +22.9% | +29.8% / +26.8% | +29.5% / +54.9% | +28.6% / +63.6% |
| Apache Builds (pretty) | +11.9% / +19.2% | +14.6% / +14.0% | +17.3% / +19.1% | +21.9% / +48.2% | +8.5% / +26.3% |
| Canada (min) | +8.9% / +5.0% | +12.4% / +9.7% | +15.6% / +16.1% | +28.6% / +28.6% | +20.3% / +63.3% |
| Canada (pretty) | +7.3% / +13.1% | +6.9% / +2.4% | +17.9% / +15.4% | tie / +18.4% | +18.1% / +8.4% |
| CitmCatalog (min) | +2.7% / +4.0% | +8.0% / +10.4% | +0.2% / +0.4% | +11.5% / +6.9% | +5.0% / +23.9% |
| CitmCatalog (pretty) | +9.8% / +6.0% | +2.5% / +1.1% | +6.9% / +3.9% | +2.3% / +23.5% | +29.9% (n/c) / −19.1% (n/c) |
| Discord (min) | +30.8% / +31.7% | +39.8% / +49.3% | +41.1% / +50.6% | +46.1% / +48.2% | +78.4% / +102.9% |
| Discord (pretty) | +30.2% / +31.0% | +32.0% / +39.1% | +34.8% / +40.9% | +33.7% / +41.2% | +63.0% / +83.4% |
| Github Events (min) | +37.0% / +43.3% | +42.4% / +45.4% | +35.1% / +37.4% | +55.9% / +77.0% | +59.0% (n/c) / +41.3% |
| Github Events (pretty) | +28.4% / +37.2% | +31.4% / +34.4% | +28.2% / +30.3% | +41.5% / +49.9% | tie / +30.4% (n/c) |
| Google Maps (min) | +13.0% / +16.8% | +9.1% / +9.5% | +2.7% / +2.5% | +3.7% / +5.0% | +12.5% / tie |
| Google Maps (pretty) | +10.0% / +14.5% | +11.4% / +7.8% | +6.2% / +9.3% | +15.2% / tie | tie / +43.9% |
| Instruments (min) | +39.0% / +35.0% | +49.0% / +47.9% | +27.5% / +28.6% | +28.9% / +26.7% | +32.6% / +40.1% |
| Instruments (pretty) | +23.3% / +27.0% | +31.9% / +34.5% | +23.4% / +25.4% | +30.6% / +33.9% | +27.0% / +30.1% |
| Marine IK (min) | +23.7% / +28.5% | +42.0% / +42.2% | +33.1% / +33.1% | +15.6% / +21.4% (n/c) | +50.2% / +44.2% |
| Marine IK (pretty) | +33.5% / +25.8% | +27.4% / +27.8% | +34.9% / +32.3% | +29.7% / +31.0% | +38.5% / +39.4% |
| Mesh (min) | +26.1% / +17.2% | +23.2% / +19.0% | +19.1% / +14.3% | +31.1% / +32.3% | +7.7% (n/c) / +15.9% (n/c) |
| Mesh (pretty) | +22.1% / +20.9% | +20.6% / +15.7% | +15.7% / +11.7% | +25.2% / +21.5% | +10.1% / +13.1% |
| Semantic Scholar (min) | +21.5% / +24.7% | +24.5% / +25.9% | +21.3% / +21.5% | +24.3% / +27.8% | +38.6% / +49.7% (n/c) |
| Semantic Scholar (pretty) | +25.9% / +19.6% | +16.6% / +19.1% | +22.1% / +21.1% | +17.8% / +22.3% | +71.2% / +70.8% |
| Twitter (min) | +53.3% / +53.1% | +35.6% / +35.6% | +29.5% / +29.8% | +35.4% / +50.2% | +45.9% / +55.1% |
| Twitter (pretty) | +39.5% / +52.7% (n/c) | +21.0% / +22.3% | +24.4% / +22.6% | +31.8% / +67.8% | +32.4% / +34.7% |
| Update Center (min) | +22.1% / +25.5% | +11.4% / +18.2% | +12.7% / +16.4% | +19.9% / +27.4% | +19.5% / +36.3% |
| Update Center (pretty) | +15.9% / +21.4% (n/c) | +9.8% / +15.6% | +4.9% / +9.1% | +13.3% / +18.9% | +31.0% / +17.5% |

### 7.7 Small documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +15.4% / +21.0% | +24.0% / +19.3% | +27.9% / +31.2% | +31.4% / +54.3% | +21.1% / +29.4% |
| Apache Builds (pretty) | +14.4% / +17.1% | +17.8% / +24.7% | +17.4% / +23.1% | +29.3% / +42.5% | +9.4% / +11.6% |
| Canada (min) | +39.3% / +37.8% | +8.6% / +9.3% | +21.8% / +24.0% | +16.9% / +38.7% | +43.4% / +27.5% |
| Canada (pretty) | +28.6% / +38.7% | +4.7% / +6.6% | +18.6% / +20.8% | +42.7% / +32.2% | +13.6% / +40.1% |
| CitmCatalog (min) | +9.5% / +18.7% | +9.0% / +12.7% | +12.1% / +13.2% | +18.9% / +21.2% | +18.3% / +14.5% |
| CitmCatalog (pretty) | +12.4% / +15.5% | +7.6% / +8.3% | +6.1% / +6.3% | +17.2% / +21.2% | +199.0% / +8.4% |
| Discord (min) | +18.9% / +37.9% | +17.9% / +31.7% | +18.1% / +29.5% | +28.6% / +72.6% | +41.2% / +62.7% (n/c) |
| Discord (pretty) | +14.0% / +28.0% | +12.8% / +21.6% | +7.5% / +14.4% | +26.9% / +69.1% | +11.2% / +25.3% |
| Github Events (min) | +20.0% / +23.7% | +16.4% / +19.4% | +17.3% / +14.5% | +23.9% / +26.2% | +45.5% / +56.7% |
| Github Events (pretty) | +14.3% / +17.9% | +12.3% / +15.3% | −1.2% / −4.1% | +21.8% / +20.8% | +10.3% / +38.4% |
| Google Maps (min) | +27.5% / +32.4% | +31.4% / +32.9% | +28.3% / +30.9% | +16.7% / +37.7% | +19.6% / +20.7% |
| Google Maps (pretty) | +24.7% / +31.6% | +25.3% / +29.1% | +15.7% / +16.2% | +33.5% / +37.2% | −47.9% (n/c) / +15.6% |
| Instruments (min) | +29.7% / +32.4% | +27.2% / +30.9% | +18.8% / +19.4% | +32.9% / +32.5% | +25.1% / +36.0% |
| Instruments (pretty) | +30.5% / +25.7% | +20.6% / +21.9% | +13.4% / +13.2% | +32.8% / +24.5% | +19.3% / +23.4% |
| Marine IK (min) | +34.1% / +41.5% | +24.8% / +24.3% | +20.5% / +26.6% | +29.5% / +41.3% | +21.6% / +46.7% |
| Marine IK (pretty) | +36.5% / +40.0% | +24.2% / +26.8% | +20.9% / +24.2% | +29.9% / +53.6% | +35.5% / +36.2% |
| Mesh (min) | +68.6% / +32.3% | +16.6% / +12.5% | +25.1% / +20.0% | +47.7% / +29.3% | +59.4% / +40.7% |
| Mesh (pretty) | +71.2% / +32.0% | +14.8% / +10.5% | +23.5% / +14.1% | +47.1% / +42.8% | +68.6% / +29.0% |
| Semantic Scholar (min) | +18.9% / +20.1% | +18.1% / +20.8% | +17.3% / +23.3% | +37.7% / +41.8% | +7.3% / +9.7% |
| Semantic Scholar (pretty) | +17.5% / +17.8% | +15.2% / +14.7% | +11.1% / +16.5% | +32.9% / +40.2% | +11.9% / +15.2% |
| Twitter (min) | +30.2% / +39.2% | +20.0% / +24.5% | +22.6% / +27.5% | +32.2% / +36.8% | +14.1% / +23.3% |
| Twitter (pretty) | +26.8% / +31.3% | +15.1% / +19.2% | +8.8% / +11.8% | +30.9% / +40.3% | +7.1% / +8.3% |
| Update Center (min) | +14.9% / +25.9% | +5.7% / +11.4% | +7.5% / +22.2% | +24.3% / +56.4% | +21.6% / +43.7% |
| Update Center (pretty) | +10.3% / +20.4% | +4.4% / +6.8% | +2.0% / +8.2% | +32.1% / +38.9% | −1.3% (n/c) / +25.1% |

### 7.8 Small documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +45.5% / +78.6% | +72.7% / +86.5% | +69.2% / +86.1% | +82.5% / +114.4% | +79.7% / +134.1% |
| Apache Builds (pretty) | +43.2% / +66.2% | +61.4% / +74.9% | +65.2% / +79.1% | +71.4% / +99.1% | +83.3% / +87.4% |
| Canada (min) | +34.2% / +42.3% | +6.9% / +6.4% | +19.8% / +22.0% | +35.1% / +39.5% | +32.1% / +35.5% |
| Canada (pretty) | +34.0% / +40.1% | +7.7% / +10.8% | +14.7% / +17.6% | +46.8% / +29.1% | +33.0% / +53.9% |
| CitmCatalog (min) | +38.7% / +45.4% | +56.8% / +61.4% | +59.9% / +64.5% | +63.0% / +86.2% | +80.4% / +101.5% |
| CitmCatalog (pretty) | +40.0% / +45.5% | +51.7% / +57.1% | +49.6% / +55.7% | +45.0% / +59.1% | +86.6% / +77.1% |
| Discord (min) | +175.3% / +234.0% | +242.6% / +288.1% | +210.6% / +246.5% | +241.8% / +277.3% | +360.3% / +442.0% |
| Discord (pretty) | +160.6% / +210.5% | +210.9% / +246.2% | +190.3% / +215.1% | +209.9% / +238.6% | +354.2% / +387.5% |
| Github Events (min) | +16.8% / +22.3% | +30.5% / +32.3% | +24.4% / +26.0% | +50.3% / +64.0% | +78.8% / +95.2% |
| Github Events (pretty) | +14.0% / +15.5% | +20.8% / +22.5% | +14.8% / +16.7% | +17.5% / +34.0% | +53.6% / +52.3% |
| Google Maps (min) | +13.9% / +12.3% | +16.8% / +17.9% | +7.8% / +8.5% | +24.3% / +28.7% | +17.3% / +22.5% |
| Google Maps (pretty) | +8.0% / +6.5% | +11.3% / +13.3% | +7.6% / +9.0% | +23.8% / +27.5% | +23.2% / +15.6% |
| Instruments (min) | +144.2% / +156.3% | +198.0% / +206.1% | +128.4% / +134.5% | +138.5% / +148.4% | +258.3% / +255.9% |
| Instruments (pretty) | +136.7% / +146.3% | +171.5% / +178.4% | +110.7% / +113.0% | +105.8% / +126.4% | +234.6% / +222.2% |
| Marine IK (min) | +58.1% / +56.5% | +61.9% / +67.2% | +59.0% / +64.0% | +75.0% / +107.3% | +92.9% / +126.5% |
| Marine IK (pretty) | +55.9% / +61.6% | +56.9% / +62.2% | +54.9% / +58.6% | +57.0% / +78.0% | +77.1% / +92.9% |
| Mesh (min) | +73.9% / +50.7% | +43.5% / +40.1% | +54.8% / +45.3% | +77.8% / +59.4% | +84.5% / +59.9% |
| Mesh (pretty) | +71.2% / +50.2% | +40.6% / +39.5% | +44.3% / +41.5% | +57.2% / +54.5% | +83.9% / +70.6% |
| Semantic Scholar (min) | +57.0% / +70.4% | +75.6% / +83.6% | +60.1% / +66.9% | +61.1% / +89.1% | +116.6% / +128.0% |
| Semantic Scholar (pretty) | +52.2% / +52.0% | +62.9% / +71.5% | +43.0% / +51.2% | +50.5% / +83.9% | +74.3% / +123.7% |
| Twitter (min) | +111.4% / +125.5% | +112.1% / +119.5% | +91.4% / +94.5% | +95.5% / +108.4% | +228.3% / +213.6% |
| Twitter (pretty) | +99.5% / +108.7% | +109.5% / +113.6% | +72.4% / +77.1% | +95.0% / +98.1% | +162.5% / +186.3% |
| Update Center (min) | +41.1% / +60.2% | +55.5% / +68.8% | +51.1% / +65.7% | +62.8% / +86.8% | +130.0% / +149.2% |
| Update Center (pretty) | +40.2% / +48.4% | +36.7% / +48.6% | +35.3% / +45.5% | +73.8% / +80.1% | +80.1% / +68.7% |

### 7.9 Small documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +33.5% / +48.8% | +26.7% / +24.4% | +31.6% / +34.0% | +38.9% / +51.9% | +18.1% / +32.5% |
| Apache Builds (pretty) | +26.4% / +38.3% | +26.7% / +24.3% | +27.3% / +31.1% | +51.5% / +44.9% | +4.4% / +10.5% |
| Canada (min) | +18.4% / +17.3% | +9.1% / +7.7% | +15.7% / +16.5% | +47.0% / +30.6% | +37.5% / +40.8% |
| Canada (pretty) | +17.0% / +14.9% | +13.2% / +13.3% | +16.5% / +16.7% | +22.2% / +23.0% | +184.3% / +13.1% |
| CitmCatalog (min) | +28.7% / +30.5% | +21.8% / +18.1% | +9.2% / +8.9% | +15.4% / +16.7% | +25.4% / +22.2% |
| CitmCatalog (pretty) | +24.5% / +28.0% | +9.4% / +12.1% | +10.8% / +7.6% | tie / +7.9% | tie / +2.8% |
| Discord (min) | +12.8% / +22.9% | +10.0% / +10.7% | +11.4% / +12.4% | +28.2% / +31.2% | +25.4% / +36.3% |
| Discord (pretty) | +11.3% / +13.3% | +8.7% / +5.5% | +6.4% / +7.3% | +18.5% / +27.9% | +32.7% / +17.3% |
| Github Events (min) | +31.4% / +36.8% | +11.0% / +16.0% | +11.3% / +9.5% | +25.3% / +17.1% | +14.8% / +40.1% |
| Github Events (pretty) | +18.7% / +23.1% | +14.2% / +16.5% | +12.7% / +13.0% | +12.2% / +8.3% | +164.9% / tie |
| Google Maps (min) | +20.3% / +25.5% | +9.0% / +10.8% | +5.8% / +6.0% | tie / +19.1% | +19.7% / −59.1% |
| Google Maps (pretty) | +27.0% / +30.1% | +15.4% / +16.1% | +8.5% / +8.3% | +11.2% / −2.1% | −10.1% / −2.2% |
| Instruments (min) | +12.5% / +23.2% | +10.0% / +14.0% | +9.3% / +9.2% | +11.8% / +16.5% | +26.0% / +30.0% |
| Instruments (pretty) | +12.1% / +12.4% | +9.0% / +10.5% | +7.1% / +7.8% | +10.1% / +13.0% | +14.6% / −2.3% |
| Marine IK (min) | +5.1% / +2.2% | +16.3% / +15.6% | +12.0% / +9.6% | +4.6% / +26.2% | +8.7% / +22.7% |
| Marine IK (pretty) | +11.6% / +13.1% | +23.7% / +24.6% | +20.6% / +22.8% | +41.5% / tie | +12.1% / +8.0% |
| Mesh (min) | +100.9% / +18.3% | +26.6% / +8.7% | +26.8% / +9.2% | +36.7% / tie | +41.9% / tie |
| Mesh (pretty) | +86.4% / +15.8% | +27.5% / +11.9% | +22.0% / +5.3% | +22.7% / tie | +48.8% / +18.6% |
| Semantic Scholar (min) | +28.3% / +33.6% | +8.1% / +10.8% | +8.3% / +9.6% | +19.5% / +39.2% | +23.4% / +57.2% |
| Semantic Scholar (pretty) | +19.5% / +24.9% | +4.0% / +5.2% | +1.0% / +2.3% | +17.6% / +17.1% | −4.1% / +17.4% |
| Twitter (min) | +39.2% / +39.2% | +8.7% / +7.8% | +9.9% / +7.2% | +23.3% / +22.9% | +28.7% / +25.8% |
| Twitter (pretty) | +24.4% / +27.9% | +4.6% / +4.4% | +5.1% / +5.8% | +25.0% / +24.8% | +17.3% / +16.3% |
| Update Center (min) | +25.9% / +34.5% | +8.6% / +10.1% | +12.2% / +16.4% | +29.8% / +40.1% | +43.0% / +35.5% |
| Update Center (pretty) | +14.3% / +15.1% | +3.6% / +5.7% | +9.5% / +9.8% | +19.6% / +27.4% | +11.4% / +15.6% |

### 7.10 Small documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +23.1% / +27.1% | +15.5% / +9.8% | +17.9% / +23.0% | +24.1% / +45.4% | +15.6% / +14.3% |
| Apache Builds (pretty) | +18.3% / +20.5% | +10.5% / +5.7% | +14.4% / +14.2% | +21.5% / +29.9% | +14.0% / +8.6% |
| Canada (min) | +19.4% / +20.9% | +1.7% / +1.0% | +10.4% / +10.5% | +26.0% / +17.1% | −4.4% / +9.2% |
| Canada (pretty) | +18.2% / +13.6% | +6.1% / +6.2% | +10.2% / +11.6% | +19.7% / +16.4% | +20.6% / +8.2% |
| CitmCatalog (min) | +14.9% / +17.1% | +13.8% / +10.7% | +7.7% / +9.3% | +15.2% / +14.4% | +36.8% (n/c) / +27.5% |
| CitmCatalog (pretty) | +14.4% / +13.9% | +2.3% / +2.9% | +7.9% / +4.5% | +14.7% / +21.0% | +10.0% / +6.4% |
| Discord (min) | +25.9% / +37.4% | +38.6% / +43.8% | +35.7% / +38.8% | +29.5% / +53.6% | +94.4% / +110.9% |
| Discord (pretty) | +23.1% / +22.4% | +26.0% / +28.0% | +26.9% / +31.6% | +34.5% / +41.9% | +65.6% / +85.9% |
| Github Events (min) | +17.5% / +29.2% | +23.0% / +25.7% | +13.7% / +15.6% | +39.0% / +46.3% | −51.0% / +48.1% |
| Github Events (pretty) | +18.7% / +22.1% | +18.2% / +21.9% | +15.1% / +16.4% | +33.6% / +29.2% (n/c) | +28.8% / +37.6% (n/c) |
| Google Maps (min) | +13.0% / +9.8% | +2.8% / +3.8% | +2.0% / +1.9% | +5.6% / +2.8% | +37.8% / −2.5% |
| Google Maps (pretty) | +12.2% / +12.4% | +6.8% / +6.6% | +5.4% / +9.2% | +10.7% / +12.2% | +7.9% / +9.7% |
| Instruments (min) | +20.4% / +30.4% | +46.9% / +42.4% | +21.3% / +23.9% | +37.4% / +33.6% | +69.7% / +55.0% |
| Instruments (pretty) | +16.2% / +21.7% | +35.5% / +38.9% | +16.1% / +17.1% | +44.4% / +19.2% | +37.9% / +18.5% |
| Marine IK (min) | +18.1% / +22.5% | +30.7% / +30.5% | +51.4% / +51.5% | +29.0% / +38.0% | +40.9% / +44.8% |
| Marine IK (pretty) | +28.4% / +30.2% | +33.7% / +34.0% | +43.6% / +44.6% | +34.3% / +23.3% | +26.6% / +27.2% |
| Mesh (min) | +86.3% / +10.9% | +20.5% / +9.3% | +29.1% / +7.1% | +44.5% / +10.4% | +37.2% / +14.6% |
| Mesh (pretty) | +75.5% / +10.6% | +25.1% / +8.2% | +25.5% / +5.7% | +25.4% / +15.6% | +29.2% / +10.3% |
| Semantic Scholar (min) | +33.7% / +43.0% | +23.8% / +25.9% | +8.8% / +13.3% | +36.0% / +33.3% | +39.5% / +44.4% |
| Semantic Scholar (pretty) | +31.9% / +35.6% | +16.2% / +18.2% | +8.6% / +7.9% | +34.7% / +35.0% | +273.2% / +74.7% |
| Twitter (min) | +29.5% / +41.1% | +21.6% / +19.0% | +25.7% / +23.3% | +30.8% / +31.7% | +13.5% / +291.6% |
| Twitter (pretty) | +18.6% / +23.2% | +14.7% / +13.6% | +15.7% / +15.3% | +20.2% / +12.0% | +11.1% (n/c) / +18.9% (n/c) |
| Update Center (min) | +21.2% / +27.7% | +7.1% / +8.5% | +11.9% / +13.5% | +18.9% / +30.8% | +17.2% / tie |
| Update Center (pretty) | +14.2% / +12.3% | +1.9% / +2.6% | +7.1% / +7.7% | +11.4% / +21.1% | +7.8% / +7.7% |

### 7.11 What the results show

- **Reverse order:** Jsonifier wins by the most on Discord, Twitter and Instruments, whose objects have many fields: +89.4% to +401.5% at full size, and +72.4% to +442.0% on the small copies. On Canada and Google Maps, whose objects are small, it wins by +2.6% to +53.0% at full size.
- **Losses:** 19 of the 29 are sparse reads, all on macOS. The other ten are full reads in order, seven of them on macOS/Clang.
- **The largest losses** are all on small documents on macOS/Clang: minified Google Maps read sparse (reused, −59.1%), minified Github Events read sparse in reverse (fresh, −51.0%), and prettified Google Maps read in order (fresh, −47.9%, not converged). We have not found the cause.

## 8. Streams: many documents in one buffer

We wanted to cover the "streaming JSON" interface offered by simdjson, `iterate_many`, which reads many documents out of one buffer. Ours is `parser::iterateMany`. Every document that it gives you works the same way as any other `jsonifier::generic` document.

### 8.1 Design

```cpp
for (jsonifier::generic::generic_document<false> doc : parser.iterateMany(buffer)) { ... }
auto stream = parser.iterateMany<parse_options{ .newLineDelimited = false }>(buffer, batchSize);
```

`newLineDelimited` picks between documents separated by whitespace, such as NDJSON, and documents separated by commas. Stage 1 runs over one window at a time, of 1 MiB by default. A document that doesn't fit in what is left of a window is read from the next one, and a document that is larger than a whole window returns an error, as in simdjson.

### 8.2 Finding where documents end

With whitespace, you don't have to search for the end, given that once you've read a document, the cursor is already at the end of it. If you only read part of it, the rest is skipped from where you stopped. With commas, given that they could be commas within the inside of an array, you have to walk through to the end of the document first.

On the three AVX2 builds, Jsonifier reads the in-order corpus streams 2.8% to 15.3% slower with commas than with whitespace.

### 8.3 Method

The streaming benchmarks are part of the same run as §6. Both libraries use a 1 MiB batch, and simdjson runs on a single thread. There are 34 tests per build, in two groups:

- **Amazon Cellphones and Stream Formats.** These follow simdjson's streaming benchmarks. *Amazon Cellphones* is the `amazon_cellphones.ndjson` file from the simdjson repository, and *Large Amazon Cellphones* repeats it to 10 MiB. *Stream Formats* uses documents with 16-byte (Small) and 4096-byte (Large) payloads, repeated to 16 MB, where simdjson generates 128 MB of them.
- **Corpus streams.** The main array of records in seven of the documents from §6 is split into one document per record, minified, and repeated to at least 4 MiB. These are Apache Builds, CitmCatalog, Google Maps, Instruments, Semantic Scholar, Twitter and Update Center. Each one is read in order and in reverse, separated by whitespace and by commas.

| Build | Stage-1 kernel | Converged |
|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 30 / 34 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 34 / 34 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 34 / 34 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 22 / 34 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 18 / 34 |

The commits, hosts and convergence limits are the same as in §6. Each document is read into a new output object.

### 8.4 Results

As in §7, the percentages are Jsonifier's throughput relative to simdjson On Demand.

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| Linux / Clang | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| Linux / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| macOS / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| macOS / Clang | 5-1-0 | 14-0-0 | 14-0-0 | 33-1-0 |
| **All** | **29-1-0** | **70-0-0** | **70-0-0** | **169-1-0** |

**Amazon Cellphones and Stream Formats:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | +0.9% | +7.7% | +28.4% | +12.9% | +32.5% |
| Large Amazon Cellphones (NDJSON) | +1.6% | +5.5% | +16.6% | +11.1% | tie (n/c) |
| Stream Formats Small (NDJSON) | +19.8% | +14.3% | +2.3% | +15.8% | +44.8% (n/c) |
| Stream Formats Small (comma) | +67.6% | +85.4% | +101.0% | +97.7% | +77.0% (n/c) |
| Stream Formats Large (NDJSON) | +7.5% | +1.0% | +4.1% | +24.5% | +22.0% (n/c) |
| Stream Formats Large (comma) | +17.7% | +9.9% | +13.9% | +28.8% | +7.6% |

**Corpus record streams, in order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +22.7% | +30.9% | +30.3% | +58.2% | +17.5% |
| Apache Builds (comma) | +33.4% | +41.8% | +48.4% | +81.4% (n/c) | +43.4% |
| CitmCatalog (NDJSON) | +14.5% | +16.6% | +21.5% | +9.7% | +13.9% (n/c) |
| CitmCatalog (comma) | +20.7% | +35.1% | +45.4% | +35.1% | +29.3% (n/c) |
| Google Maps (NDJSON) | +35.1% | +31.4% | +19.6% | +22.8% | +21.0% |
| Google Maps (comma) | +46.9% | +42.8% | +40.1% | +45.1% (n/c) | +20.7% (n/c) |
| Instruments (NDJSON) | +41.6% (n/c) | +46.3% | +24.3% | +24.3% | +21.0% |
| Instruments (comma) | +53.0% | +64.6% | +70.7% | +52.5% (n/c) | +41.6% (n/c) |
| Semantic Scholar (NDJSON) | +16.9% | +10.0% | +8.2% | +25.7% (n/c) | +18.3% |
| Semantic Scholar (comma) | +11.6% (n/c) | +18.5% | +20.0% | +27.6% | +19.5% (n/c) |
| Twitter (NDJSON) | +42.0% | +13.4% | +9.7% | +19.2% | +21.0% |
| Twitter (comma) | +38.2% | +27.0% | +36.3% | +41.1% | +32.6% (n/c) |
| Update Center (NDJSON) | +18.1% | +15.5% | +15.2% | +33.3% | +32.7% (n/c) |
| Update Center (comma) | +21.8% | +25.6% | +28.7% | +38.9% | +37.4% (n/c) |

**Corpus record streams, keys in reverse order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +10.1% | +21.0% | +21.3% | +25.2% (n/c) | +25.6% (n/c) |
| Apache Builds (comma) | +21.1% | +34.4% | +41.7% | +52.2% | +36.6% |
| CitmCatalog (NDJSON) | +26.0% | +26.5% | +30.0% | +51.2% (n/c) | +50.7% (n/c) |
| CitmCatalog (comma) | +36.5% | +45.1% | +51.4% | +40.4% (n/c) | +58.6% |
| Google Maps (NDJSON) | +16.3% | +9.6% | +7.1% | +18.0% (n/c) | +12.0% |
| Google Maps (comma) | +15.0% | +17.2% | +21.8% | +26.1% | +23.5% |
| Instruments (NDJSON) | +65.1% | +39.9% | +34.5% | +21.0% | +57.7% |
| Instruments (comma) | +75.9% | +59.5% | +72.1% | +54.2% | +69.4% |
| Semantic Scholar (NDJSON) | +65.2% (n/c) | +83.7% | +73.2% | +75.2% | +107.4% |
| Semantic Scholar (comma) | +70.8% | +93.3% | +85.9% | +82.7% (n/c) | +176.6% (n/c) |
| Twitter (NDJSON) | +155.9% | +137.0% | +116.0% | +126.7% (n/c) | +213.6% |
| Twitter (comma) | +162.8% | +152.5% | +132.8% | +123.8% | +229.4% |
| Update Center (NDJSON) | +73.8% | +84.5% | +80.1% | +115.2% (n/c) | +138.6% |
| Update Center (comma) | +78.1% (n/c) | +95.5% | +90.2% | +61.7% (n/c) | +138.3% (n/c) |

### 8.5 What the results show

- **Amazon Cellphones and Stream Formats.** Jsonifier won 29 of the 30 results in that group. The other one is a tie, on Large Amazon Cellphones under macOS/Clang, which did not converge.
- **Corpus streams.** Jsonifier won all 140, in order and in reverse.

## 9. AVX-512 builds

We also ran the whole suite on six AVX-512 builds, against simdjson's own AVX-512 kernel (`icelake`).

### 9.1 Method

The tests, commits and x86 convergence limits are the same as in §6 and §8.3, on the branches `generic-parsing-avx512-amd-main` and `generic-parsing-avx512-intel-main`. All six builds ran on December 29, 2026, on shared CI machines, not the ones from §7:

- **AMD:** EPYC 9V45 (Zen 5), on Linux `7.0.0-1024-azure` and Windows 10.0.26100.
- **Intel:** Xeon 6975P-C on Linux `7.0.0-1021-aws`, and Xeon Platinum 8573C on Windows 10.0.26100.
- **Compilers:** Clang 24.0, GCC 16.2.0 and MSVC 19.52.

| Build | Stage-1 kernel | Converged, single documents | Converged, streams |
|---|---|---|---|
| AMD Windows / MSVC | AVX-512 | 376 / 390 | 27 / 34 |
| AMD Linux / Clang | AVX-512 | 385 / 390 | 31 / 34 |
| AMD Linux / GCC | AVX-512 | 386 / 390 | 32 / 34 |
| Intel Windows / MSVC | AVX-512 | 368 / 390 | 19 / 34 |
| Intel Linux / Clang | AVX-512 | 390 / 390 | 34 / 34 |
| Intel Linux / GCC | AVX-512 | 389 / 390 | 34 / 34 |

### 9.2 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 195-1-1 |
| AMD Linux / Clang | 5-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 195-0-2 |
| AMD Linux / GCC | 5-0-0 | 22-2-0 | 24-0-0 | 24-0-0 | 23-1-0 | 15-3-6 | 24-0-0 | 24-0-0 | 22-1-1 | 183-7-7 |
| Intel Windows / MSVC | 4-1-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 22-0-2 | 24-0-0 | 193-1-3 |
| Intel Linux / Clang | 4-0-1 | 22-0-2 | 24-0-0 | 23-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 22-1-1 | 190-2-5 |
| Intel Linux / GCC | 4-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 22-0-2 | 24-0-0 | 24-0-0 | 23-0-1 | 192-0-5 |
| **All** | **26-1-3** | **139-2-3** | **144-0-0** | **142-0-2** | **140-3-1** | **132-3-9** | **144-0-0** | **142-0-2** | **139-2-3** | **1148-11-23** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 1-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 192-1-0 |
| AMD Linux / Clang | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| AMD Linux / GCC | 1-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 19-2-3 | 24-0-0 | 23-0-1 | 22-1-1 | 184-3-6 |
| Intel Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 23-1-0 | 23-0-1 | 23-0-1 | 21-0-3 | 23-0-1 | 185-1-7 |
| Intel Linux / Clang | 1-0-0 | 22-0-2 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 190-0-3 |
| Intel Linux / GCC | 1-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 21-2-1 | 22-1-1 | 186-4-3 |
| **All** | **6-0-0** | **139-2-3** | **144-0-0** | **142-0-2** | **142-1-1** | **138-2-4** | **143-0-1** | **137-2-5** | **139-2-3** | **1130-9-19** |

**Streams:**

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-2 | 14-0-0 | 14-0-0 | 32-0-2 |
| AMD Linux / Clang | 5-0-1 | 12-2-0 | 14-0-0 | 31-2-1 |
| AMD Linux / GCC | 6-0-0 | 12-1-1 | 12-1-1 | 30-2-2 |
| Intel Windows / MSVC | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| **All** | **30-1-5** | **80-3-1** | **82-1-1** | **192-5-7** |

Each cell is wins-ties-losses.

Across the 2,340 single-document results (46 of them did not converge), Jsonifier won 2,278, tied 20 and lost 42: 1,148-11-23 with fresh output objects and 1,130-9-19 with reused ones. The AMD builds went 1,142-12-16 and the Intel builds 1,136-8-26. Across the 204 streaming results (27 of them did not converge) it won 192, tied 5 and lost 7.

### 9.3 POD tests

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Bool | +36.0% (n/c) | +17.7% | +28.4% | +64.9% | +16.7% | +23.5% |
| Double | +60.9% | +40.8% | +60.7% | +47.6% | +35.8% | +38.3% |
| Int64 | +48.7% | +47.0% | +73.5% | +47.8% | +65.1% | +75.1% |
| String | −13.3% / +123.5% (n/c) | +3.7% / +31.3% | +11.7% / +47.6% | tie (n/c) / +80.6% | −5.8% / +19.6% | −6.9% / +12.4% |
| Uint64 | +45.4% | +64.1% | +77.2% | +48.3% (n/c) | +68.0% | +70.1% |

### 9.4 Documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +3.7% / +7.8% | +19.0% / +24.9% | +5.4% / +8.6% | +19.5% / +33.8% | +11.2% / +33.2% | +10.0% / +28.9% |
| Apache Builds (pretty) | +6.0% / +10.2% | +17.9% / +22.3% | +4.2% / +10.0% | +17.9% / +31.8% | +20.8% / +27.6% | +16.7% / +24.8% |
| Canada (min) | +182.3% / +212.1% | +5.5% / +9.8% | +9.0% / +9.5% | +42.4% / +51.3% (n/c) | +4.1% / +4.6% | +12.1% / +14.8% |
| Canada (pretty) | +164.4% / +208.7% | +2.7% / +5.4% | +9.6% / +13.4% | +34.3% (n/c) / +50.2% | +3.4% / +4.3% | +12.0% / +14.4% |
| CitmCatalog (min) | +10.4% / +11.7% | +6.1% / +3.3% | +9.8% / +9.1% | +19.0% / +16.5% | +11.6% / +12.5% | +11.6% / +13.1% |
| CitmCatalog (pretty) | +14.3% / +17.2% | +7.0% / +8.3% | +6.0% / +8.4% | +15.6% / +20.3% | +8.6% / +9.6% | +10.7% / +10.8% |
| Discord (min) | +21.4% / +36.0% | +27.3% / +37.9% | +4.0% / +4.1% | +27.2% / +42.2% | +27.4% / +40.5% | +10.6% / +15.8% |
| Discord (pretty) | +14.0% / +23.2% | +22.0% / +28.7% | +5.3% / +8.6% | +20.7% / +31.9% | +20.3% / +31.0% | +1.7% / +3.2% |
| Github Events (min) | +33.2% / +50.1% | +47.8% / +56.7% | +28.4% / +38.5% | +28.6% / +42.7% | +39.6% / +71.7% | +30.7% / +36.1% |
| Github Events (pretty) | +30.6% / +39.1% | +30.7% / +36.4% | +22.1% / +28.2% | +20.4% (n/c) / +37.4% | +34.1% / +41.5% | +24.7% / +27.8% |
| Google Maps (min) | +16.8% / +17.5% | +30.3% / +28.8% | +4.6% / +2.7% | +32.7% / +33.4% | +26.8% / +31.1% | +18.6% / +22.6% |
| Google Maps (pretty) | +14.9% / +19.7% | +20.7% / +29.0% | tie / +4.9% | +25.7% / +30.0% | +21.0% / +23.2% | +14.6% / +16.0% |
| Instruments (min) | +18.8% / +22.4% | +26.4% / +26.7% | +12.6% / +11.6% | +32.8% / +38.1% | +29.7% / +31.7% | +4.4% / +5.7% |
| Instruments (pretty) | +18.8% / +22.4% | +23.8% / +30.7% | +5.2% / +7.9% | +28.0% / +33.5% | +22.7% / +25.3% | +1.6% / +1.3% |
| Marine IK (min) | +67.1% (n/c) / +80.4% | +0.6% / +3.3% | +4.4% / +3.7% | +16.9% / +18.7% | −7.2% / −7.3% | +0.5% / tie |
| Marine IK (pretty) | +72.1% / +83.2% | +7.7% / +5.5% | +10.2% / +4.1% | +19.3% / +36.2% | −2.2% / −2.2% | +2.2% / +2.1% |
| Mesh (min) | +97.5% / +105.8% | +22.9% / +20.6% | +22.8% / +19.4% | +31.2% / +25.6% | +21.7% / +17.7% | +16.4% / +10.7% |
| Mesh (pretty) | +98.2% / +98.7% | +26.6% / +20.8% | +18.3% / +19.5% | +31.3% / +24.2% | +20.1% / +18.4% | +15.9% / +11.0% |
| Semantic Scholar (min) | +12.2% (n/c) / tie (n/c) | −7.2% (n/c) / +2.5% (n/c) | tie (n/c) / +5.5% | +12.6% (n/c) / +21.1% (n/c) | +10.0% / +14.7% | +10.6% / +14.0% |
| Semantic Scholar (pretty) | +8.4% (n/c) / +8.4% | +8.5% / +13.2% | +4.0% (n/c) / +1.9% | +11.3% (n/c) / +17.4% | +6.9% / +10.2% | +7.3% / +5.8% |
| Twitter (min) | +20.5% / +26.6% | +13.6% / +19.3% | +3.3% / +5.4% | +23.5% / +30.0% | +19.7% / +25.0% | +13.2% / +17.4% |
| Twitter (pretty) | +18.0% / +22.7% | +16.1% / +23.9% | +2.6% / +7.2% | +16.3% / +21.5% | +21.0% / +22.8% | +8.9% / +10.5% |
| Update Center (min) | +12.5% / +17.9% | +21.0% / +15.5% | +1.2% / +8.4% | +22.2% / +24.1% | +18.1% / +22.3% | +10.3% / +13.1% |
| Update Center (pretty) | +6.8% / +6.4% | +8.0% / +8.7% | +5.6% / −0.7% | +18.4% / +20.4% | +11.6% / +12.5% | +2.2% / +2.2% |

### 9.5 Documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +47.3% / +71.2% | +69.8% / +89.6% | +63.4% / +80.4% | +42.8% / +65.7% | +57.4% / +72.9% | +52.5% / +82.3% |
| Apache Builds (pretty) | +53.7% / +69.0% | +60.6% / +82.2% | +64.3% / +86.0% | +43.5% / +62.0% | +50.5% / +74.2% | +56.6% / +56.7% |
| Canada (min) | +166.7% (n/c) / +191.3% | +6.2% / +8.7% | +13.3% / +14.2% | +39.9% (n/c) / +48.9% (n/c) | +6.8% / +8.1% | +15.6% / +20.1% |
| Canada (pretty) | +148.6% / +190.1% | +9.3% / +6.1% | +16.3% / +17.2% | +38.0% / +43.8% (n/c) | +9.5% / +11.3% | +17.4% / +20.6% |
| CitmCatalog (min) | +60.4% / +57.5% | +84.1% / +95.2% | +91.0% / +96.1% | +64.4% / +62.7% | +57.6% / +60.8% | +63.6% / +67.4% |
| CitmCatalog (pretty) | +59.3% / +62.9% | +85.1% / +82.4% | +89.6% / +93.4% | +56.4% (n/c) / +59.5% | +56.5% / +59.7% | +63.2% / +66.9% |
| Discord (min) | +319.3% / +345.5% | +344.0% / +365.1% | +332.2% / +344.7% | +201.8% / +243.4% | +253.6% / +281.8% | +226.5% / +250.2% |
| Discord (pretty) | +263.6% / +345.5% | +327.4% / +365.7% | +288.7% / +320.1% | +178.8% / +214.6% | +218.7% / +241.2% | +213.7% / +233.0% |
| Github Events (min) | +87.3% / +101.2% | +94.1% / +107.6% | +64.4% / +71.4% | +83.0% / +108.5% | +101.1% / +118.8% | +90.0% / +103.6% |
| Github Events (pretty) | +76.4% / +99.1% | +83.6% / +80.5% | +63.2% / +67.3% | +74.9% / +90.9% | +88.7% / +104.6% | +77.3% / +89.6% |
| Google Maps (min) | +13.6% / +18.0% | +18.7% / +25.5% | +10.5% / +11.3% | +19.0% / +20.4% | +9.2% / +10.2% | +10.7% / +11.8% |
| Google Maps (pretty) | +11.7% / +12.4% | +17.6% / +19.2% | +9.9% / +8.7% | +12.9% / +17.0% | +7.8% / +8.4% | +5.2% / +4.7% |
| Instruments (min) | +186.4% / +201.3% | +191.4% / +185.8% | +138.5% / +146.7% | +176.2% / +185.5% | +172.1% / +179.3% | +150.2% / +157.8% |
| Instruments (pretty) | +177.2% / +188.5% | +143.4% / +162.2% | +122.2% / +130.3% | +146.1% / +157.2% | +152.3% / +156.3% | +140.4% / +142.2% |
| Marine IK (min) | +135.3% / +155.5% (n/c) | +87.7% / +91.4% | +86.8% / +86.9% | +76.5% (n/c) / +76.9% | +58.6% / +62.4% | +68.6% / +71.2% |
| Marine IK (pretty) | +134.1% / +150.8% | +82.8% / +86.6% | +74.7% / +75.6% | +82.9% (n/c) / +89.6% | +64.6% / +67.8% | +67.6% / +67.3% |
| Mesh (min) | +136.1% / +155.4% | +101.0% / +95.5% | +74.6% / +73.6% | +79.7% / +80.8% | +66.0% / +65.2% | +58.9% / +56.6% |
| Mesh (pretty) | +120.8% / +144.8% | +95.2% / +94.6% | +74.3% / +79.2% | +78.0% (n/c) / +77.0% | +71.4% / +68.0% | +64.2% / +57.0% |
| Semantic Scholar (min) | +36.6% (n/c) / +50.2% (n/c) | +15.9% (n/c) / +26.7% | +3.8% (n/c) / +8.9% | +32.7% / +40.5% (n/c) | +29.2% / +36.4% | +27.3% / +33.5% |
| Semantic Scholar (pretty) | +39.0% / +48.6% (n/c) | +21.5% (n/c) / +30.0% (n/c) | +3.0% (n/c) / +3.4% | +23.3% (n/c) / +30.4% (n/c) | +24.3% / +30.2% | +15.2% / +24.8% |
| Twitter (min) | +173.5% / +184.1% | +130.4% / +126.7% | +109.8% / +111.5% | +142.3% / +167.1% | +115.7% / +122.4% | +109.8% / +115.9% |
| Twitter (pretty) | +161.0% / +179.1% | +133.3% / +128.2% | +85.1% / +89.0% | +129.5% / +147.6% | +102.4% / +110.8% | +96.5% / +102.8% |
| Update Center (min) | +93.5% / +89.8% | +78.2% / +102.4% | +65.0% / +80.1% | +78.2% / +94.1% | +77.1% / +90.3% | +70.1% / +80.8% |
| Update Center (pretty) | +71.2% / +89.1% (n/c) | +73.3% / +75.7% | +47.3% / +52.0% | +63.0% / +71.2% | +63.1% / +74.4% | +60.2% / +68.1% |

### 9.6 Documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +12.1% / +16.2% | +24.7% / +30.5% | +19.9% / +22.7% | +27.6% / +41.9% | +33.8% / +40.9% | +35.9% / +42.2% |
| Apache Builds (pretty) | +15.5% / +20.9% | +29.9% / +37.7% | +14.4% / +16.2% | +29.6% / +39.2% | +33.1% / +41.6% | +23.8% / +31.2% |
| Canada (min) | +18.4% / +26.7% | +35.5% / +33.4% | +8.9% / +11.4% | +24.8% / +24.6% | +14.0% / +13.4% | +12.1% / +12.1% |
| Canada (pretty) | +38.9% / +35.4% | +30.9% / +22.4% | +17.6% / +19.3% | +24.9% (n/c) / +15.0% | +11.9% / +11.5% | +12.1% / +11.7% |
| CitmCatalog (min) | +5.2% / +5.0% | +23.0% / +26.6% | +35.5% / +31.1% | +3.9% / +3.0% | +14.4% / +14.2% | +12.3% / +12.4% |
| CitmCatalog (pretty) | +26.1% / +34.8% | +21.2% / +29.3% | +29.3% / +29.2% | +3.7% / +6.1% | +12.1% / +13.1% | +13.2% / +13.6% |
| Discord (min) | +5.0% / +7.0% | +15.4% / +17.2% | +3.2% / +3.1% | +12.7% / +20.1% | +10.0% / +15.1% | +8.6% / +12.2% |
| Discord (pretty) | +6.6% / +10.7% | +19.3% / +18.2% | +1.7% / +2.4% | +15.0% / +21.1% | +10.1% / +14.2% | +5.1% / +9.0% |
| Github Events (min) | +28.6% / +32.5% | +14.7% / +14.9% | +17.7% / +23.2% | +21.5% / +28.9% | +22.7% / +24.9% | +22.9% / +26.4% |
| Github Events (pretty) | +37.9% / +33.0% | +24.1% / +27.9% | +16.5% / +20.1% | +24.1% / +25.6% | +17.1% / +20.1% | +17.5% / +18.5% |
| Google Maps (min) | +26.0% / +26.6% | +13.6% / +8.9% | +6.8% / +7.3% | +19.2% / +19.0% | +12.3% / +12.2% | +10.9% / +14.4% |
| Google Maps (pretty) | +1.8% / +10.6% | +24.9% / +31.7% | +3.5% / +3.8% | +15.4% / +22.3% | +17.4% / +19.8% | +10.9% / +10.3% |
| Instruments (min) | +24.4% / +34.4% | +26.5% / +27.4% | +15.5% / +12.2% | +39.9% / +37.3% | +17.2% / +19.8% | +14.4% / +16.2% |
| Instruments (pretty) | +33.2% / +34.9% | +27.3% / +25.8% | +15.7% / +10.5% | +35.4% / +36.0% | +14.5% / +17.3% | +10.8% / +10.6% |
| Marine IK (min) | +17.4% / +11.1% | +30.9% / +28.7% | +47.4% / +44.5% | −5.7% / −6.1% | −4.1% / −4.0% | +9.4% / +10.2% |
| Marine IK (pretty) | +23.1% / +20.7% | +32.9% / +29.8% | +34.5% / +39.1% | +14.7% / +17.3% | +9.7% / +9.5% | +10.8% / +11.1% |
| Mesh (min) | +41.0% / +35.9% | +25.6% / +22.6% | +22.4% / +17.3% | +30.8% / +16.9% | +25.0% / +17.1% | +13.3% / +5.5% |
| Mesh (pretty) | +40.3% / +35.6% | +21.6% / +19.6% | +23.3% / +20.7% | +31.0% / +17.5% | +24.0% / +13.4% | +12.7% / +4.4% |
| Semantic Scholar (min) | +23.7% / +23.6% | +15.7% / +15.9% | +11.4% / +8.2% | +14.9% / +16.4% | +17.2% / +18.6% | +10.6% / +12.7% |
| Semantic Scholar (pretty) | +23.6% / +24.8% | +14.2% / +14.6% | +30.6% / +14.8% | +11.3% / +9.8% | +12.4% / +13.1% | +5.7% / +6.2% |
| Twitter (min) | +30.2% / +34.9% | +22.1% / +22.3% | +19.5% / +17.1% | +22.0% / +26.2% | +23.0% / +24.7% | +16.3% / +17.5% |
| Twitter (pretty) | +35.7% / +35.5% | +16.4% / +16.9% | +20.7% / +17.5% | +12.2% / +11.5% | +16.1% / +15.8% | +14.8% / +14.7% |
| Update Center (min) | +27.5% / +34.8% | +21.9% / +36.9% | +18.9% / +29.5% | +24.3% / +30.0% | +26.1% / +26.5% | +15.9% / +19.2% |
| Update Center (pretty) | +23.6% / +37.6% | +20.9% / +36.8% | +4.3% / +23.4% | +20.2% / +25.5% | +17.0% / +18.9% | +12.2% / +14.1% |

### 9.7 Documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +4.3% / +10.5% | +15.7% / +16.4% | +8.9% / +13.1% | +19.7% / +19.6% | +17.1% / +20.3% | +16.4% / +18.3% |
| Apache Builds (pretty) | +4.4% / +3.7% | +15.7% / +14.3% | +2.7% / +3.4% | +15.7% / +16.8% | +13.9% / +14.9% | +7.7% / +7.3% |
| Canada (min) | +39.4% / +32.4% | +23.4% / +24.4% | +7.0% / +4.3% | +25.5% / +24.9% | +11.3% / +11.8% | +7.0% / +7.0% |
| Canada (pretty) | +32.6% / +32.5% | +20.9% / +23.8% | +13.8% / +16.4% | +10.1% (n/c) / +10.0% | +8.4% / +8.6% | +8.6% / +8.7% |
| CitmCatalog (min) | +18.9% / +25.3% | +13.4% / +17.1% | +7.9% / +11.0% | +1.1% / tie | +0.6% / +0.4% | +5.1% / +5.1% |
| CitmCatalog (pretty) | +18.6% / +19.7% | +15.7% / +18.3% | +15.0% / +22.9% | +2.0% / +2.6% | tie / +1.5% | +4.9% / +3.4% |
| Discord (min) | +40.8% / +52.2% | +38.1% / +43.6% | +25.0% / +29.7% | +30.8% / +44.0% | +45.2% / +56.1% | +24.7% / +31.5% |
| Discord (pretty) | +36.5% / +47.5% | +32.8% / +44.2% | +19.0% / +25.1% | +26.4% / +36.1% | +37.3% / +46.3% | +22.2% / +26.3% |
| Github Events (min) | +61.4% / +73.3% | +58.6% / +52.2% | +49.6% / +49.3% | +34.1% / +48.1% | +37.6% / +40.5% | +42.8% / +44.7% |
| Github Events (pretty) | +67.2% / +79.6% | +49.6% / +57.5% | +42.9% / +46.1% | +32.5% / +44.3% (n/c) | +31.7% / +34.7% | +32.5% / +34.8% |
| Google Maps (min) | +17.0% / +18.7% | +10.6% / +11.3% | +5.4% / +5.1% | +15.7% / +18.1% | +3.6% / +6.7% | +3.1% / +1.6% |
| Google Maps (pretty) | tie / +47.8% | +10.2% / +19.3% | tie / +2.0% | +14.1% / +21.1% | +7.2% / +7.9% | −5.3% / −5.2% |
| Instruments (min) | +50.5% / +53.5% | +73.6% / +63.0% | +38.0% / +42.5% | +58.5% / +66.0% | +38.4% / +42.5% | +32.1% / +33.1% |
| Instruments (pretty) | +49.2% / +53.3% | +51.0% / +52.9% | +38.0% / +35.3% | +36.9% / +42.4% | +29.5% / +31.6% | +16.1% / +17.3% |
| Marine IK (min) | +55.0% / +53.0% | +73.3% / +65.6% | +71.2% / +74.9% | +46.3% / +44.9% | +42.6% / +42.0% | +54.1% / +53.1% |
| Marine IK (pretty) | +57.3% / +51.6% | +54.5% / +53.6% | +65.5% / +64.4% | +37.8% / +37.8% | +38.6% / +38.4% | +40.4% / +40.0% |
| Mesh (min) | +42.7% / +34.9% | +32.4% / +29.5% | +19.1% / +13.8% | +32.9% / +21.2% | +21.3% / +13.5% | +14.5% / +5.6% |
| Mesh (pretty) | +31.4% (n/c) / +32.2% | +32.4% / +23.9% | +23.1% / +16.3% | +27.0% / +17.8% | +19.6% / +11.8% | +11.7% / +3.6% |
| Semantic Scholar (min) | +66.0% / +75.3% | +32.8% / +36.8% | +21.5% / +32.9% | +31.8% (n/c) / +37.2% | +30.6% / +34.1% | +28.1% / +30.4% |
| Semantic Scholar (pretty) | +69.0% / +70.8% | +28.8% / +39.6% | +23.7% / +34.1% | +27.1% / +31.1% | +24.2% / +26.7% | +17.9% / +20.0% |
| Twitter (min) | +61.3% / +55.2% (n/c) | +35.7% / +34.1% | +20.1% / +28.1% | +36.2% / +38.5% | +30.2% / +29.9% | +33.9% / +34.1% |
| Twitter (pretty) | +50.4% / +56.9% | +40.1% / +37.2% | +28.8% / +32.2% | +22.8% / +22.4% | +24.4% / +24.4% | +25.8% / +26.7% |
| Update Center (min) | +37.5% / +51.1% | +25.1% / +28.4% | +13.2% / +10.3% | +19.6% / +24.2% | +22.3% / +29.2% | +9.7% / +10.9% |
| Update Center (pretty) | +39.5% / +41.2% | +18.4% / +16.0% | +15.9% / +12.2% | +13.8% / +13.7% | +16.5% / +21.7% | +1.8% / +3.9% |

### 9.8 Small documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +16.6% / +21.3% | +26.9% / +27.0% | −0.8% / tie | +14.6% / +33.8% | +20.7% / +27.2% | +21.9% / +29.2% |
| Apache Builds (pretty) | +12.9% / +22.7% | +19.6% / +19.1% | +3.0% / −0.4% | +22.3% / +32.6% | +17.5% / +23.7% | +13.2% / +23.1% |
| Canada (min) | +148.2% / +154.1% | +4.5% / +4.2% | +15.7% / +12.3% | +30.9% / +39.8% | +9.5% / +11.1% | +16.2% / +20.8% |
| Canada (pretty) | +135.8% / +154.2% | +5.8% / +6.6% | +13.9% / +14.6% | +31.9% / +37.7% | +7.6% / +8.1% | +20.5% / +22.4% |
| CitmCatalog (min) | +29.0% / +30.8% | +3.9% / +2.5% | +6.8% / +12.4% | +7.5% / +18.2% | +12.6% / +12.3% | +19.8% / +13.9% |
| CitmCatalog (pretty) | +23.9% / +32.0% | +6.5% / +6.2% | +8.3% / +9.7% | +5.2% / +11.6% | +5.4% / +6.0% | +10.4% / +14.9% |
| Discord (min) | +16.8% / +41.5% | +16.0% / +27.9% | tie / +3.1% | +18.0% / +37.1% | +17.2% / +27.2% | +1.2% / +15.7% |
| Discord (pretty) | +12.0% / +28.2% | +10.9% / +19.6% | −4.1% / +3.8% | +12.7% / +33.8% | +11.7% / +24.1% | −3.2% / +10.1% |
| Github Events (min) | +18.2% / +23.9% | +11.2% / +20.5% | −2.4% / +2.3% | +13.4% / +22.4% | +22.7% / +29.5% | +4.3% / +9.7% |
| Github Events (pretty) | +21.7% / +19.3% | +15.1% / +12.5% | −15.4% / −7.4% | +15.1% / +23.0% | +15.2% / +13.9% | +12.8% / +12.6% |
| Google Maps (min) | +24.1% / +22.7% | +29.2% / +27.6% | +9.3% / +6.7% | +28.6% / +36.0% | +24.4% / +29.9% | +17.1% / +18.6% |
| Google Maps (pretty) | +17.3% / +23.3% | +22.2% / +27.6% | +3.3% / +1.2% | +27.4% / +25.1% | +20.3% / +22.5% | +14.0% / +13.0% |
| Instruments (min) | +18.7% / +19.2% | +34.8% / +30.9% | +11.9% / +12.6% | +32.4% / +36.0% | +20.0% / +22.9% | +5.2% / +7.2% |
| Instruments (pretty) | +19.5% / +22.4% | +29.5% / +39.7% | +5.0% / +9.2% | +26.3% / +31.6% | +14.9% / +18.3% | +4.0% / +1.9% |
| Marine IK (min) | +115.0% / +135.4% | +18.2% / +17.9% | +17.4% / +23.5% | +33.8% / +51.3% | +18.7% / +21.2% | +24.7% / +27.6% |
| Marine IK (pretty) | +113.9% / +138.0% | +22.5% / +31.0% | +18.5% / +22.6% | +34.0% / +41.7% | +17.7% / +19.7% | +19.6% / +24.8% |
| Mesh (min) | +167.6% / +155.3% | +23.7% / +8.3% | +25.9% / +29.6% | +73.5% / +31.2% | +17.3% / +13.6% | +20.1% / +19.4% |
| Mesh (pretty) | +167.8% / +151.9% | +23.0% / +15.7% | +20.3% / +23.6% | +55.8% / +30.3% | +13.9% / +10.3% | +16.3% / +13.8% |
| Semantic Scholar (min) | +13.9% / +21.0% | +17.0% / +12.7% | +6.9% / +6.2% | +14.7% / +17.8% | +15.4% / +16.8% | +15.2% / +19.3% |
| Semantic Scholar (pretty) | +9.9% / +13.4% | +7.3% / +6.2% | +4.9% / tie | +13.7% / +15.4% | +17.5% / +13.9% | +12.4% / +16.1% |
| Twitter (min) | +24.0% / +32.9% | +21.0% / +16.5% | tie / +3.9% | +17.8% / +30.4% | +16.2% / +20.2% | +10.7% / +7.0% (n/c) |
| Twitter (pretty) | +16.4% / +24.6% | +9.0% / +11.6% | −0.9% / +3.6% | +17.3% / +26.8% | +10.9% / +15.0% | +5.3% / +13.3% |
| Update Center (min) | +22.5% / +42.1% | +5.9% / +24.3% | tie / +8.2% | +14.8% / −32.6% | +8.0% / +17.5% | +7.7% / +14.0% |
| Update Center (pretty) | +17.8% / +37.5% | −1.3% / +10.1% | −9.9% / −3.2% | +13.4% / +23.1% | +4.6% / +15.5% | −2.3% / +3.8% |

### 9.9 Small documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +79.4% / +112.6% | +103.3% / +137.2% | +93.5% / +103.1% | +59.3% / +86.3% | +65.6% / +72.6% | +68.0% / +82.9% |
| Apache Builds (pretty) | +71.7% / +101.6% | +82.3% / +100.9% | +78.6% / +93.3% | +44.1% / −1.6% | +56.9% / +64.5% | +60.8% / +73.0% |
| Canada (min) | +130.9% / +147.6% | +14.1% / +13.2% | +21.4% / +22.9% | +37.3% / +43.2% | +12.2% / +15.8% | +20.7% / +21.7% |
| Canada (pretty) | +127.9% / +142.3% | +9.7% / +12.1% | +16.5% / +20.8% | +36.0% / +42.6% | +9.3% / +11.2% | +22.3% / +23.5% |
| CitmCatalog (min) | +71.8% / +86.6% | +84.0% / +89.1% | +91.0% / +92.7% | +46.4% / +58.3% | +55.5% / +59.1% | +59.8% / +63.4% |
| CitmCatalog (pretty) | +67.9% / +81.8% | +69.3% / +81.4% | +77.9% / +82.7% | +41.1% / +53.3% | +45.3% / +49.1% | +53.5% / +57.5% |
| Discord (min) | +256.2% / +350.4% | +303.5% / +355.4% | +253.2% / +284.1% | +184.9% / +261.9% | +207.0% / +235.4% | +187.2% / +213.0% |
| Discord (pretty) | +245.6% / +318.6% | +276.3% / +312.5% | +234.7% / +261.0% | +165.7% / +242.6% | +182.4% / +206.6% | +180.8% / +194.5% |
| Github Events (min) | +33.5% / +37.6% | +31.1% / +29.2% | +15.3% / +20.1% | +18.7% / +28.0% | +26.2% / +33.8% | +22.6% / +19.7% |
| Github Events (pretty) | +24.8% / +27.3% | +21.4% / +23.6% | +9.9% / +5.2% | +19.9% / +21.4% | +21.9% / +24.1% | +13.2% / +18.8% |
| Google Maps (min) | +17.8% / +22.0% | +14.0% / +17.3% | +11.3% / +14.4% | +16.4% / +18.0% | +8.3% / +8.8% | +10.1% / +10.3% |
| Google Maps (pretty) | +8.8% / +12.1% | +21.0% / +16.0% | +8.3% / +8.4% | +9.8% / +15.4% | +8.0% / +8.1% | +3.8% / +3.6% |
| Instruments (min) | +184.1% / +199.7% | +182.7% / +193.9% | +145.2% / +152.4% | +148.2% / +154.1% | +157.2% / +171.4% | +147.3% / +156.1% |
| Instruments (pretty) | +173.4% / +183.6% | +159.5% / +165.7% | +122.6% / +125.6% | +134.7% / +137.0% | +148.4% / +147.2% | +136.2% / +140.0% |
| Marine IK (min) | +133.3% / +141.8% | +91.9% / +98.3% | +76.2% / +77.7% | +64.0% / +71.8% | +54.7% / +62.7% | +59.8% / +67.4% |
| Marine IK (pretty) | +132.0% / +136.4% | +83.3% / +87.5% | +78.0% / +78.7% | +64.8% / +73.0% | +49.8% / +56.9% | +52.8% / +57.1% |
| Mesh (min) | +168.0% / +166.1% | +77.2% / +75.7% | +62.7% / +74.3% | +88.3% / +70.3% | +43.2% / +40.5% | +47.7% / +49.5% |
| Mesh (pretty) | +168.2% / +155.7% | +61.6% / +61.0% | +53.6% / +60.5% | +67.4% / +53.4% | +38.4% / +22.5% | +42.4% / +33.9% |
| Semantic Scholar (min) | +89.8% / +110.1% | +84.9% / +95.6% | +34.4% / +44.5% | +68.7% / +83.6% | +67.0% / +75.4% | +69.1% / +71.0% |
| Semantic Scholar (pretty) | +86.9% / +106.4% | +75.4% / +89.3% | +32.4% / +33.0% | +62.7% / +64.3% | +59.9% / +64.0% | +49.5% / +54.0% |
| Twitter (min) | +169.5% / +179.8% | +124.5% / +116.9% | +73.5% / +83.2% | +123.7% / +126.5% | +98.7% / +108.5% | +91.9% / +92.3% |
| Twitter (pretty) | +162.4% / +174.9% | +116.3% / +106.9% | +59.4% / +64.9% | +17.9% / +104.8% | +93.8% / +97.0% | +70.2% / +74.5% |
| Update Center (min) | +79.2% / +116.3% | +51.0% / +66.2% | +48.1% / +57.3% | +49.6% / +67.2% | +38.4% / +51.3% | +43.2% / +50.6% |
| Update Center (pretty) | +70.3% / +98.3% | +44.4% / +67.2% | +25.7% / +35.1% | +34.0% / +52.6% | +31.4% / +37.9% | +31.9% / +40.8% |

### 9.10 Small documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +32.4% / +41.7% | +33.5% / +16.3% | +19.1% / +16.9% | +29.3% / +39.1% | +28.5% / +30.6% | +28.8% / +38.0% |
| Apache Builds (pretty) | +30.2% / +40.4% | +41.3% / +38.4% | +16.1% / +11.3% | +143.1% / +28.1% | +20.5% / +26.0% | +24.7% / +24.6% |
| Canada (min) | +19.6% / +29.2% | +26.7% / +32.4% | +22.0% / +11.8% | +18.0% / +21.1% | +15.9% / +90.0% | +26.0% / +17.9% |
| Canada (pretty) | +37.5% / +38.0% | +37.8% / +28.6% | +26.1% / +26.6% | +10.2% / +10.1% | +12.6% / +58.1% | +21.8% / +16.3% |
| CitmCatalog (min) | +25.6% / +27.0% | +24.0% / +30.9% | +16.1% / +26.2% | +15.5% / +13.1% | +9.8% / +18.5% | +23.7% / +23.0% |
| CitmCatalog (pretty) | +35.7% / +38.5% | +22.9% / +30.1% | +22.1% / +20.8% | +1.8% / +9.4% | +10.7% / +13.9% | +20.9% / +17.7% |
| Discord (min) | +26.8% / +38.4% | +10.1% / +21.6% | +11.7% / +12.5% | +15.6% / +32.2% | +13.7% / +15.8% | +6.0% / +7.6% |
| Discord (pretty) | +30.3% / +36.5% | +8.0% / +17.4% | +3.6% / +9.1% | +19.1% / +18.2% | +10.8% / +13.9% | +12.0% / +10.6% |
| Github Events (min) | +27.2% / +31.2% | +12.3% / +11.5% | +10.6% / +13.3% | +28.8% / −34.0% | +29.8% / +35.3% | +38.2% / +41.5% |
| Github Events (pretty) | +134.1% / +42.0% | +23.4% / +24.3% | +7.2% / +7.1% | +26.6% / +31.1% | +15.8% / +20.9% | +18.3% / +42.5% |
| Google Maps (min) | +21.9% / +21.9% | +11.9% / +14.4% | +6.1% / +6.7% | +24.8% / +20.2% | +5.7% / +5.7% | +13.7% / +13.1% |
| Google Maps (pretty) | +8.2% / +8.7% | +32.6% / +29.8% | +7.3% / +4.9% | +22.9% / +31.7% | +13.9% / +12.7% | +5.8% / +8.0% |
| Instruments (min) | +37.8% / +56.6% | +37.3% / +39.1% | +13.9% / +13.4% | +38.6% / +38.5% | +5.8% / +13.2% | +14.7% / +17.0% |
| Instruments (pretty) | +38.1% / +44.8% | +36.1% / +39.9% | +10.7% / −10.0% | +33.0% / +19.2% | +9.8% / +12.1% | +5.1% / +7.1% |
| Marine IK (min) | +15.6% / +14.7% | +27.5% / +20.4% | +22.4% / +27.0% | −2.9% / −8.2% | +13.9% / +12.2% | +7.7% / +22.5% |
| Marine IK (pretty) | +28.4% / +28.7% | +24.2% / +27.6% | +34.1% / +31.7% | +14.8% / +15.1% | +12.2% / +13.6% | +11.8% / +7.1% |
| Mesh (min) | +174.2% / +40.8% | +38.3% / +23.8% | +31.2% / +19.0% | +110.1% / +6.3% | +20.3% / +9.8% | +28.8% / +11.0% |
| Mesh (pretty) | +166.3% / +42.9% | +34.3% / +23.8% | +29.4% / +23.7% | +91.9% / +13.6% | +18.2% / +8.0% | +23.0% / tie |
| Semantic Scholar (min) | +34.3% / +45.6% | +9.2% / +24.4% | +12.8% / +13.1% | +19.1% / +10.7% | +2.9% / +6.3% | +5.9% / +5.6% |
| Semantic Scholar (pretty) | +33.7% / +43.5% | +22.1% / +17.1% | +5.8% / +3.9% | +2.6% / −53.9% | +5.1% / +4.4% | +2.8% / tie |
| Twitter (min) | +40.3% / +42.5% | +21.2% / +15.8% | +6.8% / +3.8% | +14.3% / +20.2% | +4.1% / +5.5% | +5.4% / +2.7% |
| Twitter (pretty) | +31.6% / +33.6% | +17.5% / +11.7% | +5.7% / +2.4% | −50.4% / +6.3% | +2.0% / +5.2% | +1.4% / −3.0% |
| Update Center (min) | +48.7% / +58.9% | +34.6% / +31.0% | +25.4% / +23.9% | +33.9% / +42.5% | +13.8% / +17.6% | +21.6% / +27.4% |
| Update Center (pretty) | +44.3% / +57.5% | +21.7% / +25.1% | +21.7% / +17.4% | +9.7% / +22.5% | +11.5% / +12.9% | +17.8% / +23.2% |

### 9.11 Small documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +23.2% / +24.9% | +19.8% / +16.9% | +10.7% / +5.8% | +6.7% / −30.2% | +14.3% / +10.2% | +16.5% / +20.2% |
| Apache Builds (pretty) | +18.8% / +20.9% | +9.6% / +15.4% | +0.3% / tie | +15.2% / +23.4% | +10.1% / +5.9% | +14.1% / +15.5% |
| Canada (min) | +26.6% / +28.4% | +14.7% / +25.3% | +8.2% / +4.0% | +28.3% / +14.5% | +10.3% / +12.8% | +21.5% / +15.1% |
| Canada (pretty) | +36.9% / +38.0% | +22.8% / +21.9% | +15.3% / +21.4% | +11.0% / +10.9% | +8.6% / +10.5% | +7.4% / +21.3% |
| CitmCatalog (min) | +46.8% / +48.6% | +18.5% / +22.2% | +12.4% / +15.8% | +7.5% / +1.5% | +6.7% / +8.9% | +11.9% / +13.6% |
| CitmCatalog (pretty) | +43.3% / +48.4% | +13.2% / +13.2% | +12.7% / +12.2% | +5.7% / +8.3% | −1.1% / +1.8% | +10.3% / +9.1% |
| Discord (min) | +62.3% / +102.6% | +52.5% / +67.7% | +45.5% / +49.3% | +44.7% / +59.5% | +42.9% / +49.0% | +31.6% / +37.5% |
| Discord (pretty) | +64.1% / +83.7% | +56.4% / +52.4% | +40.2% / +38.9% | +35.7% / +47.7% | +35.1% / +42.1% | +25.7% / +31.2% |
| Github Events (min) | +57.7% / +71.4% | +49.8% / +42.5% | +30.3% / +26.4% | +19.1% / +33.1% | +34.2% / +44.6% | +27.0% / +27.5% |
| Github Events (pretty) | +53.6% / +69.0% | +28.5% / +31.5% | +24.9% / +31.1% | +23.6% / +25.4% | +22.3% / +27.3% | +24.4% / +25.1% |
| Google Maps (min) | +18.0% / +72.4% | +11.4% / +14.2% | −1.7% / +9.4% | +10.6% / +12.2% | tie / +2.4% | +3.2% / +2.8% |
| Google Maps (pretty) | +18.6% / +6.8% | +9.9% / +16.5% | tie / −1.9% | +13.0% / +16.2% | +5.6% / +8.1% | −1.0% / tie |
| Instruments (min) | +69.9% / +76.3% | +74.2% / +75.3% | +44.5% / +43.9% | +58.6% / +69.4% | +28.1% / +34.8% | +37.7% / +38.4% |
| Instruments (pretty) | +67.8% / +68.9% | +57.0% / +65.8% | +29.5% / +37.3% | +30.3% / +32.1% | +19.5% / +24.0% | +21.5% / +20.6% |
| Marine IK (min) | +51.6% / +52.4% | +62.7% / +58.4% | +57.5% / +61.1% | +42.1% / +33.0% | +19.2% / +27.9% | +32.7% / +38.5% |
| Marine IK (pretty) | +49.5% / +49.5% | +45.5% / +42.6% | +40.3% / +52.8% | +17.2% / +23.2% | +25.0% / +25.6% | +31.2% / +41.1% |
| Mesh (min) | +183.6% / +46.8% | +47.5% / +26.4% | +36.5% / +14.9% | +86.4% / +16.8% | +15.4% / +6.0% | +13.7% / +11.6% |
| Mesh (pretty) | +171.0% / +58.5% | +38.3% / +26.5% | +33.3% / +19.0% | +86.5% / +11.6% | +11.0% / +4.1% | +9.4% / −11.0% |
| Semantic Scholar (min) | +88.2% / +115.9% | +47.7% / +59.7% | +24.9% / +30.6% | +43.9% / +52.7% | +17.3% / +21.9% | +19.3% / +17.5% |
| Semantic Scholar (pretty) | +81.5% / +86.2% | +38.3% / +31.1% | +19.1% / +24.5% | +25.6% / +33.0% | +11.6% / +14.8% | +11.6% / +13.0% |
| Twitter (min) | +59.4% / +55.2% | +32.8% / +35.0% | +3.1% / +7.1% | +31.9% / +17.1% | +11.8% / +10.3% | +21.0% / +11.5% |
| Twitter (pretty) | +47.2% / +49.0% | +16.5% / +28.8% | +11.2% / +13.7% | +12.8% / +10.3% | +9.1% / +6.6% | +6.9% / +8.9% |
| Update Center (min) | +64.8% / +73.3% | +32.6% / +28.4% | +19.3% / +19.3% | +137.3% / +36.3% | +14.4% / +17.5% | +15.3% / +20.3% |
| Update Center (pretty) | +54.9% / +65.5% | +21.0% / +20.5% | +13.5% / +18.2% | +16.2% / +8.6% | +12.0% / +13.3% | +14.4% / +16.3% |

### 9.12 Streams

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-2 | 14-0-0 | 14-0-0 | 32-0-2 |
| AMD Linux / Clang | 5-0-1 | 12-2-0 | 14-0-0 | 31-2-1 |
| AMD Linux / GCC | 6-0-0 | 12-1-1 | 12-1-1 | 30-2-2 |
| Intel Windows / MSVC | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| **All** | **30-1-5** | **80-3-1** | **82-1-1** | **192-5-7** |

**Amazon Cellphones and Stream Formats:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | −1.9% | +14.6% | +21.0% | +4.3% | +16.5% | +35.9% |
| Large Amazon Cellphones (NDJSON) | −3.3% | +10.1% | +11.6% | +2.2% | +20.9% | +40.3% |
| Stream Formats Small (NDJSON) | +5.0% | +7.8% | +1.0% | +28.1% | +8.5% | +5.6% |
| Stream Formats Small (comma) | +49.8% | +93.2% | +90.4% | +80.1% (n/c) | +112.0% | +112.9% |
| Stream Formats Large (NDJSON) | +17.8% | −1.3% | +25.0% | −1.9% | −2.5% | +6.1% |
| Stream Formats Large (comma) | +25.2% | +2.7% | +33.4% | tie (n/c) | +8.4% | +19.0% |

**Corpus record streams, in order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +10.8% | +25.8% | +4.6% | +30.9% | +29.3% | +21.5% |
| Apache Builds (comma) | +14.7% (n/c) | +30.5% | +20.2% | +31.1% | +41.8% | +38.6% |
| CitmCatalog (NDJSON) | +9.1% (n/c) | tie | +5.7% (n/c) | +17.3% | +8.4% | +12.8% |
| CitmCatalog (comma) | +4.9% | +24.7% | +30.9% | +25.1% | +26.6% | +36.6% |
| Google Maps (NDJSON) | +27.0% (n/c) | +23.9% (n/c) | +1.2% | +36.1% | +20.4% | +13.4% |
| Google Maps (comma) | +24.5% | +43.5% | +12.3% | +43.6% | +29.3% | +30.5% |
| Instruments (NDJSON) | +29.9% | +45.8% | +4.7% | +45.3% (n/c) | +35.8% | +12.6% |
| Instruments (comma) | +40.9% | +61.7% (n/c) | +43.2% | +69.6% | +61.8% | +54.0% |
| Semantic Scholar (NDJSON) | +2.9% (n/c) | tie | +2.5% | +17.4% (n/c) | +8.0% | +7.6% |
| Semantic Scholar (comma) | +11.8% | +7.9% | +8.4% | +24.6% (n/c) | +17.1% | +19.0% |
| Twitter (NDJSON) | +19.1% | +13.8% | −1.6% | +26.9% | +14.2% | +5.0% |
| Twitter (comma) | +27.9% | +16.1% | +18.3% | +35.8% | +33.8% | +33.5% |
| Update Center (NDJSON) | +9.8% | +11.3% | tie | +22.8% (n/c) | +11.1% | +4.9% |
| Update Center (comma) | +15.7% | +23.4% | +11.5% | +32.7% (n/c) | +22.0% | +20.6% |

**Corpus record streams, keys in reverse order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +16.0% (n/c) | +14.9% | tie | +15.4% (n/c) | +20.9% | +11.7% |
| Apache Builds (comma) | +21.4% | +30.9% | +23.1% | +40.1% (n/c) | +36.0% | +12.3% |
| CitmCatalog (NDJSON) | +34.8% | +59.0% | +48.6% | +24.4% (n/c) | +21.7% | +32.4% |
| CitmCatalog (comma) | +35.2% | +63.3% | +69.0% | +38.4% (n/c) | +42.4% | +58.3% |
| Google Maps (NDJSON) | +7.8% | +1.8% | −6.8% | +16.2% | +3.1% | +1.7% |
| Google Maps (comma) | +5.2% (n/c) | +16.6% (n/c) | +7.4% | +17.5% (n/c) | +10.0% | +13.5% |
| Instruments (NDJSON) | +71.9% | +51.0% | +15.2% | +42.4% | +33.9% | +21.6% |
| Instruments (comma) | +97.3% | +78.2% | +39.9% | +65.4% | +57.1% | +59.7% |
| Semantic Scholar (NDJSON) | +93.2% | +88.6% | +54.2% | +82.5% (n/c) | +81.1% | +73.4% |
| Semantic Scholar (comma) | +106.4% (n/c) | +92.9% | +59.9% | +87.4% (n/c) | +89.8% | +86.4% |
| Twitter (NDJSON) | +192.8% | +132.1% | +102.4% (n/c) | +177.6% | +127.1% | +118.9% |
| Twitter (comma) | +202.9% | +142.2% | +108.7% | +176.4% | +139.5% | +134.0% |
| Update Center (NDJSON) | +86.4% | +99.0% | +59.0% | +84.1% | +86.4% | +75.9% |
| Update Center (comma) | +106.3% | +111.2% | +74.3% | +95.8% (n/c) | +98.1% | +92.1% |

### 9.13 What the results show

- **Reverse order:** the one loss is prettified Apache Builds Small on Intel Windows/MSVC (reused, −1.6%).
- **Losses by build:** AMD Linux/GCC has 13 of the 42, Intel Windows/MSVC has 10, Intel Linux/Clang and Intel Linux/GCC have 8 each, AMD Linux/Clang has 2 and AMD Windows/MSVC has 1.
- **The largest losses** are all on small documents on Intel Windows/MSVC: prettified Semantic Scholar (−53.9%), prettified Twitter (−50.4%) and minified Github Events (−34.0%), all read sparse, minified Update Center read in order (−32.6%), and minified Apache Builds read sparse in reverse (−30.2%).
- **Streams:** five of the seven losses are on Amazon Cellphones and Stream Formats, by −1.3% to −3.3%. The other two are on AMD Linux/GCC: Twitter read in order (−1.6%) and Google Maps read in reverse (−6.8%).

## 10. Limitations

- **Losses:** 26 of the 29 single-document losses in §7 are on macOS. Google Maps has 9 of them, and Marine IK has 10 of the 42 losses in §9.
- **Tuning:** the cutoffs in §5 were tuned on these same documents, and *T* is the only one that we swept, on an earlier version of the design. It was not swept on MSVC.
- **Threads:** simdjson can run stage 1 for the next batch of a stream on a second thread, and Jsonifier can't.
- **Missing keys:** in an object with more than 16 keys, looking for a key that doesn't exist can scan the whole object a second time, to check for escaped keys.

## 11. Conclusion

If you want maximum performance on select documents and know that you are going to parse in forward order, use simdjson. 25 of the 29 tests that Jsonifier loses in §7 are read in forward order, though it still wins 920 of the 960 forward-order tests there.

Across all eleven builds, Jsonifier wins 4,178 of 4,290 single-document tests, and 1,055 of the 1,056 that read a whole document with its keys in reverse.

## 12. Dedication

This paper is dedicated to the author's Little Buddy.

## References

1. simdjson. https://github.com/simdjson/simdjson
2. Nihilai Collective Corp. "Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier." Nihilai Collective Corp, 2026.
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
