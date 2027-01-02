# Schema-Free, On Demand: Generic JSON Parsing in Jsonifier

*[Nihilai Collective](https://nihilai-collective.net)*  
*Jsonifier, January 2027*  

---

## Abstract

`jsonifier::generic` is a generic/schemaless API similar to On Demand in simdjson. Where it diverges is that it also allocates a field-index map for efficiently parsing out-of-order JSON keys, as well as offering a `minified` NTTP (non-type template parameter) for efficiently skipping whitespace handling, defined at compile time.

Across eleven builds, Jsonifier wins 4,177 of 4,290 single-document tests against simdjson, ties 55 and loses 58.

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

- **Harness:** Json-Performance [5], branches `generic-parsing-avx2-main` and `generic-parsing-neon-main`.
- **Tests:** 5 POD tests, plus 12 documents (Apache Builds, Canada, CitmCatalog, Discord, Github Events, Google Maps, Instruments, Marine IK, Mesh, Semantic Scholar, Twitter and Update Center), minified and prettified, and "Small" copies of each (at most 5 KiB minified). That makes 390 results per build.
- **Reading order:** each document is read in full and sparsely, both in order and with every object's keys in reverse. The in-order tests use `findField` and `find_field`, and the reverse ones use `findFieldUnordered` and `find_field_unordered`.
- **Fresh and reused:** with new ("fresh") objects, the time includes allocating and freeing the memory. Reused objects are cleared off the clock and keep their capacity, so that only the parsing is timed. Of the POD types, only String has a reused test.
- **Minified input:** we set `minified` to true for the minified documents and the POD tests, because it is something that we offer as part of our public API. simdjson isn't told that a document is minified, and we have not measured how much it helps us. It is off for the streams and the prettified documents. On the prettified documents, Jsonifier went 926-20-14 in §7, and 1,114-16-22 in §9.
- **Correctness:** Jsonifier's stage-1 tape matches simdjson's at all 4,811,236 positions, across the 12 full-size documents in both forms and the 5 POD types. That was checked on CI, on the 5 AVX2 and NEON builds (Jsonifier `951e1d3`, January 1, 2027) and 3 AVX-512 builds (Jsonifier `951e1d3`, January 1, 2027), against simdjson `e14847559`.
- **Sampling:** a number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie.
- **Convergence:** the limits are an RSE of 5% and a mean shift of 2.5% on x86, and 10% and 5% on NEON. 92 of the 1,950 single-document results and 33 of the 170 streaming results did not converge. Those still count, and are marked (n/c) in the tables.
- **Builds:**

| Build | Stage-1 kernel | Converged, full size | Converged, small | Converged, total |
|---|---|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 157 / 198 | 180 / 192 | 337 / 390 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 159 / 198 | 192 / 192 | 351 / 390 |

Every build ran Jsonifier `951e1d3`, simdjson `e14847559` and BenchmarkSuite `55f39cf`, on January 1, 2027. The x86 builds ran on an Intel Core i9-14900KF, and the NEON builds on virtualized Apple M1 machines on CI.

## 7. Results

In the per-test tables, each cell gives the fresh result, then the reused result, as Jsonifier's throughput relative to simdjson On Demand's. Results marked (n/c) did not converge.

### 7.1 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / Clang | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / GCC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| macOS / GCC | 5-0-0 | 22-2-0 | 24-0-0 | 19-5-0 | 21-1-2 | 22-2-0 | 24-0-0 | 19-4-1 | 19-3-2 | 175-17-5 |
| macOS / Clang | 5-0-0 | 21-0-3 | 24-0-0 | 21-1-2 | 23-0-1 | 23-0-1 | 23-1-0 | 24-0-0 | 23-0-1 | 187-2-8 |
| **All** | **25-0-0** | **115-2-3** | **120-0-0** | **112-6-2** | **116-1-3** | **117-2-1** | **119-1-0** | **115-4-1** | **114-3-3** | **953-19-13** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| Linux / Clang | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| Linux / GCC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| macOS / GCC | 1-0-0 | 22-2-0 | 23-1-0 | 22-2-0 | 23-0-1 | 24-0-0 | 24-0-0 | 19-4-1 | 22-1-1 | 180-10-3 |
| macOS / Clang | 1-0-0 | 23-1-0 | 23-1-0 | 20-3-1 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 186-5-2 |
| **All** | **5-0-0** | **117-3-0** | **118-2-0** | **114-5-1** | **118-0-2** | **120-0-0** | **120-0-0** | **115-4-1** | **118-1-1** | **945-15-5** |


Each cell is wins-ties-losses.

Across all 1,950 single-document results, Jsonifier won 1,898, tied 34 and lost 18: 953-19-13 with fresh output objects and 945-15-5 with reused ones.

- **By build:** Windows/MSVC won all 390. Linux/Clang went 390-0-0, Linux/GCC 390-0-0, macOS/GCC 355-27-8 and macOS/Clang 373-7-10.
- **Reused output objects:** reuse speeds up both libraries, by a median of 8.5% to 17.1% for Jsonifier and 6.8% to 13.6% for simdjson, depending on the build.

### 7.2 POD tests

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Bool | +47.5% | +9.4% | +27.2% | +20.3% | +25.2% |
| Double | +50.7% | +26.2% | +41.8% | +53.6% | +63.9% |
| Int64 | +61.5% | +45.5% | +59.2% | +68.3% | +44.6% |
| String | +21.0% / +134.6% | +8.6% / +50.5% | +17.0% / +63.9% | +41.1% / +155.1% | +60.9% / +146.1% (n/c) |
| Uint64 | +58.0% | +51.7% | +61.7% | +71.5% | +51.3% |

### 7.3 Documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +16.8% / +25.9% | +23.2% / +31.8% | +22.8% / +34.9% | +50.8% / +76.1% | +11.5% / +31.4% |
| Apache Builds (pretty) | +17.5% / +26.4% | +20.2% / +37.2% | +17.8% / +27.9% | +47.0% / +68.9% | +8.3% / +35.8% |
| Canada (min) | +43.4% / +54.3% | +4.2% / +5.1% | +11.5% / +17.7% | +35.3% / +42.4% | +44.7% (n/c) / +61.9% |
| Canada (pretty) | +42.0% / +50.0% | +4.1% / +4.9% | +13.1% / +9.8% | +33.9% / +38.2% | +19.8% (n/c) / +18.2% |
| CitmCatalog (min) | +15.1% / +19.5% | +17.7% / +18.9% | +14.9% / +16.5% | +8.0% / +5.6% | +19.4% / tie |
| CitmCatalog (pretty) | +15.9% / +18.7% | +12.7% / +14.2% | +12.0% / +12.7% | +13.3% / +15.5% | +11.2% / +23.3% |
| Discord (min) | +25.0% / +39.0% | +35.3% / +50.7% | +28.7% / +41.5% | +41.8% / +51.5% | +52.5% / +24.9% |
| Discord (pretty) | +22.7% / +32.7% | +30.5% / +35.3% | +20.3% / +31.5% | +36.7% / +46.7% | +15.9% / +44.0% |
| Github Events (min) | +25.9% / +35.3% | +37.1% / +46.4% | +31.1% / +40.4% | +51.6% / tie (n/c) | +43.0% / +72.3% |
| Github Events (pretty) | +19.1% / +27.3% | +30.0% / +38.2% | +24.0% / +31.1% | +45.0% / +87.0% | +46.3% / +56.8% |
| Google Maps (min) | +28.6% / +31.5% | +31.9% / +36.6% | +26.9% / +26.3% | tie / +61.8% | −28.1% (n/c) / +83.0% (n/c) |
| Google Maps (pretty) | +24.6% / +30.1% | +26.2% / +28.8% | +17.9% / +19.3% | +56.0% / +24.1% | −15.3% (n/c) / +13.5% |
| Instruments (min) | +32.2% / +38.3% | +36.8% / +41.4% | +23.4% / +27.7% | +7.5% / +6.8% | +43.6% (n/c) / +54.5% (n/c) |
| Instruments (pretty) | +26.6% / +30.4% | +30.5% / +33.4% | +18.9% / +20.0% | +7.3% / +23.2% | +47.4% / +17.2% |
| Marine IK (min) | +12.6% / +14.0% | +3.4% / +3.3% | +2.0% / +2.2% | +12.7% / +2.0% | +19.5% (n/c) / +73.7% (n/c) |
| Marine IK (pretty) | +16.3% / +21.4% | +2.5% / +3.1% | +5.3% / +5.6% | +11.9% / +22.5% (n/c) | +22.2% (n/c) / +25.5% (n/c) |
| Mesh (min) | +25.6% / +21.6% | +20.9% / +17.6% | +21.2% / +17.9% | tie (n/c) / +28.0% (n/c) | +33.2% / +36.2% |
| Mesh (pretty) | +22.1% / +19.3% | +18.4% / +15.4% | +18.6% / +16.1% | +14.5% / +45.4% | +24.6% / +26.7% |
| Semantic Scholar (min) | +10.1% / +17.5% | +2.6% / +10.4% | +12.5% / +16.3% | +24.2% / +21.6% (n/c) | +17.3% / +25.3% |
| Semantic Scholar (pretty) | +10.5% / +9.9% | +6.1% / +9.3% | +9.8% / +12.7% | +11.5% (n/c) / +31.0% (n/c) | −15.4% (n/c) / +29.1% |
| Twitter (min) | +36.6% / +40.9% | +16.8% / +23.3% | +14.4% / +19.4% | +35.4% / +31.4% | +23.4% / +30.8% |
| Twitter (pretty) | +28.7% / +35.1% | +7.5% / +17.1% | +8.9% / +17.3% | +46.0% (n/c) / +12.6% | +15.2% / +17.7% |
| Update Center (min) | +15.8% / +19.4% | +15.7% / +19.3% | +13.7% / +16.2% | +7.8% (n/c) / tie | +18.6% (n/c) / +21.9% |
| Update Center (pretty) | +8.7% / +8.5% | +8.0% / +9.5% | +8.9% / +12.5% | +13.1% (n/c) / +15.0% (n/c) | +21.6% / +48.2% (n/c) |

### 7.4 Documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +36.7% / +53.0% | +48.2% / +76.9% | +49.3% / +78.3% | +78.2% / +110.1% | +62.3% / +97.4% |
| Apache Builds (pretty) | +35.8% / +48.3% | +40.2% / +60.6% | +53.8% / +73.3% | +77.0% / +99.2% | +60.4% / +86.3% |
| Canada (min) | +47.2% / +50.2% | +7.4% / +8.4% | +16.1% / +18.0% | +37.0% / +54.7% | +45.2% / +67.8% |
| Canada (pretty) | +39.6% / +49.9% | +7.1% / +8.6% | +16.6% / +20.1% | +40.3% / +42.6% | +14.6% / tie |
| CitmCatalog (min) | +48.8% / +46.9% | +59.7% / +63.3% | +61.4% / +63.5% | +86.8% / +76.0% (n/c) | +62.5% (n/c) / +72.5% (n/c) |
| CitmCatalog (pretty) | +48.4% / +47.6% | +54.7% / +58.2% | +58.8% / +62.3% | +71.0% / +73.0% | +70.6% / +81.9% |
| Discord (min) | +192.2% / +227.4% | +275.6% / +307.9% | +246.8% / +279.9% | +282.1% / +385.5% | +384.4% (n/c) / +464.2% (n/c) |
| Discord (pretty) | +169.6% / +199.1% | +232.9% / +258.8% | +227.5% / +252.0% | +183.1% (n/c) / +273.1% (n/c) | +303.2% / +383.7% |
| Github Events (min) | +89.5% / +104.1% | +115.8% / +133.8% | +99.1% / +113.8% | +93.2% / +140.9% | +197.8% / +303.9% (n/c) |
| Github Events (pretty) | +68.5% / +91.8% | +93.1% / +106.8% | +81.4% / +95.4% | +100.8% / +108.5% | +106.2% / +163.1% |
| Google Maps (min) | +10.1% / +11.8% | +12.2% / +14.7% | +13.3% / +12.9% | +21.7% (n/c) / +20.9% | +17.7% / +21.8% (n/c) |
| Google Maps (pretty) | +9.6% / +11.4% | +13.1% / +14.4% | +14.3% / +11.8% | +16.4% / +39.7% | +84.8% (n/c) / +8.9% (n/c) |
| Instruments (min) | +166.9% / +189.3% | +196.1% / +199.6% | +151.5% / +154.7% | +219.5% / +176.6% | +215.8% / +241.0% |
| Instruments (pretty) | +145.2% / +164.4% | +164.6% / +168.4% | +123.3% / +123.0% | +62.5% / +105.0% | +250.0% / +266.5% |
| Marine IK (min) | +55.8% / +55.7% | +53.0% / +57.0% | +49.6% / +53.7% | +80.8% (n/c) / +69.9% | +87.9% (n/c) / +98.7% (n/c) |
| Marine IK (pretty) | +57.8% / +62.1% | +46.4% / +52.1% | +54.3% / +53.9% | +52.1% (n/c) / +77.8% (n/c) | +78.0% / +103.7% (n/c) |
| Mesh (min) | +61.0% / +53.7% | +61.0% / +61.0% | +60.7% / +61.1% | +159.6% (n/c) / +16.0% (n/c) | +90.1% / +69.2% (n/c) |
| Mesh (pretty) | +55.5% / +51.0% | +58.3% / +57.6% | +59.0% / +61.6% | +62.6% / +80.8% (n/c) | +81.0% (n/c) / +91.2% |
| Semantic Scholar (min) | +30.1% / +38.5% | +38.2% / +45.1% | +33.5% / +37.2% | +21.7% (n/c) / +55.2% | +72.0% (n/c) / +58.6% (n/c) |
| Semantic Scholar (pretty) | +23.2% / +29.8% | +29.3% / +36.3% | +26.8% / +31.1% | +29.2% (n/c) / tie | +63.1% (n/c) / +54.9% |
| Twitter (min) | +135.9% / +152.4% | +135.2% / +145.7% | +110.0% / +118.9% | +118.9% (n/c) / +161.9% | +204.5% / +227.1% |
| Twitter (pretty) | +118.5% / +134.6% | +115.6% / +123.7% | +89.2% / +96.2% | +93.9% (n/c) / +95.7% (n/c) | +137.5% / +196.7% |
| Update Center (min) | +72.2% / +83.7% | +74.4% / +87.6% | +66.0% / +79.5% | +68.3% / +174.5% (n/c) | +109.1% / +142.2% |
| Update Center (pretty) | +59.8% / +68.8% | +59.1% / +67.6% | +59.0% / +69.5% | +39.1% / +72.7% | +86.9% / +100.8% |

### 7.5 Documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +25.2% / +39.3% | +34.4% / +39.1% | +41.3% / +51.9% | +50.3% / +76.4% | +25.9% / +30.0% |
| Apache Builds (pretty) | +24.7% / +35.7% | +32.4% / +37.7% | +31.9% / +41.5% | +50.7% / +70.2% | +30.4% / +34.9% |
| Canada (min) | +17.4% / +18.0% | +21.1% / +21.5% | +22.7% / +23.8% | +25.5% / +30.8% | +22.7% / +34.1% |
| Canada (pretty) | +24.5% / +22.7% | +14.6% / +13.1% | +23.2% / +23.6% | +24.4% / +23.4% | +4.1% / tie |
| CitmCatalog (min) | +9.3% / +7.3% | +15.3% / +15.5% | +4.3% / +4.2% | +10.8% / +8.0% | +5.0% / tie (n/c) |
| CitmCatalog (pretty) | +12.9% / +12.7% | +9.0% / +8.4% | +11.8% / +12.3% | +17.9% / +15.1% | tie / +29.5% |
| Discord (min) | +8.8% / +16.5% | +11.7% / +17.3% | +13.2% / +14.8% | +38.1% / +18.3% | +29.5% / +28.8% |
| Discord (pretty) | +11.5% / +17.6% | +9.3% / +14.3% | +11.2% / +14.9% | +51.7% / +45.3% | +18.3% / +23.7% |
| Github Events (min) | +22.1% / +33.6% | +21.6% / +25.9% | +18.7% / +22.8% | +53.7% / +46.5% | +79.1% / +25.8% |
| Github Events (pretty) | +15.6% / +21.7% | +17.8% / +18.9% | +14.2% / +15.1% | +33.8% (n/c) / +27.3% | +14.8% (n/c) / +11.7% |
| Google Maps (min) | +12.3% / +15.3% | +17.8% / +17.3% | +7.5% / +8.0% | +197.4% / +1.9% | +14.6% / +36.4% |
| Google Maps (pretty) | +18.7% / +19.7% | +17.3% / +16.2% | +9.2% / +13.3% | +22.4% / +30.8% | +17.9% / −19.7% |
| Instruments (min) | +21.7% / +28.0% | +19.6% / +18.7% | +14.2% / +14.5% | +14.9% / +11.1% | +5.9% (n/c) / +19.2% |
| Instruments (pretty) | +17.1% / +20.6% | +12.2% / +11.0% | +13.6% / +13.1% | +32.2% / +21.4% | −8.8% / tie |
| Marine IK (min) | +5.8% / +5.7% | +17.8% / +17.4% | +10.0% / +9.9% | tie / tie | +24.3% / +22.3% |
| Marine IK (pretty) | +15.4% / +14.2% | +7.4% / +8.0% | +13.8% / +12.5% | tie / +27.4% | +32.1% / +19.4% |
| Mesh (min) | +31.0% / +16.4% | +24.9% / +19.3% | +22.5% / +17.7% | +19.7% / +29.0% | +26.6% / +18.6% (n/c) |
| Mesh (pretty) | +24.6% / +16.2% | +19.1% / +13.9% | +19.5% / +13.6% | +40.9% / +40.4% | +10.0% / +13.6% |
| Semantic Scholar (min) | +15.4% / +12.7% | +8.3% / +8.5% | +7.5% / +7.8% | +19.0% / +13.2% | +42.3% / +38.1% |
| Semantic Scholar (pretty) | +9.0% / +10.6% | +2.2% / +1.4% | +7.0% / +7.7% | tie (n/c) / tie | +30.4% / +38.3% |
| Twitter (min) | +62.3% / +67.8% | +21.2% / +22.6% | +18.0% / +17.3% | +37.2% / +68.0% (n/c) | +34.4% / +35.6% |
| Twitter (pretty) | +54.2% / +57.6% | +13.0% / +12.8% | +12.2% / +12.0% | tie / +9.7% | −9.0% / +19.1% |
| Update Center (min) | +19.7% / +25.2% | +18.3% / +17.2% | +14.7% / +16.8% | +17.2% (n/c) / +23.1% (n/c) | +35.6% / +50.9% |
| Update Center (pretty) | +16.6% / +19.2% | +9.0% / +9.7% | +12.2% / +10.6% | tie / +26.6% | +30.4% / +33.9% |

### 7.6 Documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +14.5% / +19.2% | +15.6% / +19.3% | +22.8% / +27.5% | +44.3% / +54.4% | +24.6% / +29.2% |
| Apache Builds (pretty) | +12.2% / +13.3% | +8.5% / +9.6% | +18.7% / +20.9% | +35.5% / +46.2% | +29.8% / +19.9% |
| Canada (min) | +9.4% / +9.0% | +14.8% / +15.5% | +16.4% / +15.5% | +27.1% / +25.5% | +54.3% / +37.3% |
| Canada (pretty) | +13.1% / +15.8% | +9.1% / +7.2% | +16.8% / +15.6% | +21.9% / +21.2% | −12.0% / +15.7% |
| CitmCatalog (min) | +1.0% / +0.8% | +9.3% / +9.6% | +2.1% / +0.5% | +7.3% / +11.9% | +19.6% / +35.6% |
| CitmCatalog (pretty) | +5.0% / +6.0% | +3.5% / +3.9% | +5.4% / +6.3% | +14.1% / +11.8% | +30.3% / +8.8% |
| Discord (min) | +28.3% / +38.4% | +39.5% / +50.4% | +40.5% / +51.5% | +73.2% / +64.5% | +86.0% / +96.9% |
| Discord (pretty) | +29.7% / +29.8% | +30.4% / +37.3% | +37.2% / +44.5% | +36.1% / +68.9% (n/c) | +67.7% / +76.1% |
| Github Events (min) | +30.7% / +34.8% | +42.0% / +44.7% | +33.1% / +39.2% | +49.7% / +76.1% | +55.5% / +45.1% |
| Github Events (pretty) | +26.6% / +30.6% | +33.3% / +36.0% | +27.6% / +30.3% | −22.6% (n/c) / +56.3% | +43.5% (n/c) / +64.0% |
| Google Maps (min) | +10.2% / +12.4% | +14.4% / +15.9% | +0.9% / +2.1% | tie / +15.7% (n/c) | +14.8% / +137.6% (n/c) |
| Google Maps (pretty) | +9.6% / +12.9% | +13.8% / +12.5% | +5.2% / +7.4% | +12.1% / +20.0% (n/c) | +7.4% / −7.1% (n/c) |
| Instruments (min) | +29.1% / +28.8% | +44.6% / +47.7% | +26.8% / +28.3% | +65.4% / +97.2% | +26.2% / +41.0% |
| Instruments (pretty) | +25.5% / +28.4% | +32.6% / +38.4% | +22.5% / +24.7% | +5.3% (n/c) / +18.2% | +29.8% (n/c) / +34.6% |
| Marine IK (min) | +25.9% / +25.2% | +50.0% / +49.8% | +33.0% / +33.8% | +22.7% / +16.4% | +51.4% / +83.6% |
| Marine IK (pretty) | +30.8% / +30.1% | +34.8% / +34.5% | +35.4% / +36.0% | +63.3% / +30.9% | +38.2% / +40.4% |
| Mesh (min) | +24.8% / +17.0% | +24.8% / +19.8% | +20.4% / +16.4% | +43.9% (n/c) / +40.7% (n/c) | +19.6% / +15.7% |
| Mesh (pretty) | +22.8% / +12.5% | +19.1% / +14.0% | +18.8% / +13.8% | +58.8% / +11.6% | +20.3% / +14.3% |
| Semantic Scholar (min) | +23.4% / +30.9% | +20.9% / +22.6% | +17.4% / +19.0% | +19.1% / +26.2% (n/c) | +64.3% / +70.7% |
| Semantic Scholar (pretty) | +23.9% / +21.8% | +13.6% / +13.3% | +20.3% / +22.7% | +7.7% (n/c) / +28.6% | +52.0% / +35.4% |
| Twitter (min) | +54.8% / +61.1% | +34.5% / +34.3% | +30.4% / +30.1% | +90.0% / +83.2% | +48.4% / +52.9% |
| Twitter (pretty) | +50.3% / +53.9% | +25.2% / +25.5% | +25.1% / +25.6% | +82.2% / +75.0% | +36.5% / +46.6% |
| Update Center (min) | +17.6% / +20.6% | +13.5% / +16.4% | +14.8% / +16.3% | +6.5% / −27.5% | +39.2% / +43.4% |
| Update Center (pretty) | +9.8% / +12.7% | +7.2% / +7.3% | +10.7% / +11.7% | −5.0% / +9.6% | +28.5% / +55.9% |

### 7.7 Small documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +14.0% / +23.0% | +21.7% / +31.9% | +23.2% / +34.4% | +33.6% / +46.5% | +22.8% / +23.9% |
| Apache Builds (pretty) | +13.5% / +27.2% | +18.4% / +25.5% | +14.8% / +22.8% | +31.0% / +48.1% | +22.5% / +12.0% |
| Canada (min) | +32.2% / +44.2% | +5.1% / +6.5% | +16.4% / +19.2% | +11.2% / +13.0% | +34.1% / +40.0% |
| Canada (pretty) | +32.6% / +38.4% | +8.2% / +9.9% | +18.9% / +19.9% | +12.9% / +42.3% | +16.0% / +37.6% |
| CitmCatalog (min) | +15.6% / +21.4% | +11.3% / +11.7% | +12.7% / +18.9% | +17.4% / +29.6% | +21.3% / +28.6% |
| CitmCatalog (pretty) | +14.4% / +19.9% | +7.3% / +11.3% | +6.8% / +9.6% | tie / +24.4% | +13.4% / +17.8% |
| Discord (min) | +15.1% / +40.2% | +18.2% / +34.5% | +16.2% / +27.3% | +32.3% / +68.4% | +32.1% / +47.7% |
| Discord (pretty) | +9.5% / +32.0% | +11.9% / +23.4% | +7.1% / +13.8% | +65.1% / +64.0% | +18.8% / +26.3% |
| Github Events (min) | +6.8% / +8.6% | +17.1% / +20.3% | +12.5% / +11.6% | +32.6% / +45.8% | +39.7% / +47.8% |
| Github Events (pretty) | +11.4% / +19.9% | +12.8% / +13.2% | +5.5% / +7.5% | tie / +10.2% | +41.1% / +36.3% |
| Google Maps (min) | +20.5% / +29.1% | +31.7% / +34.4% | +24.9% / +27.8% | +32.6% / +26.0% (n/c) | +23.3% / +23.7% |
| Google Maps (pretty) | +22.2% / +29.1% | +24.7% / +29.1% | +14.7% / +13.8% | +16.6% / +62.1% (n/c) | +11.4% / +16.8% |
| Instruments (min) | +26.1% / +33.7% | +36.9% / +39.2% | +19.6% / +21.4% | +18.1% / +20.5% | +43.1% / +27.7% |
| Instruments (pretty) | +23.8% / +27.0% | +25.7% / +26.4% | +12.5% / +12.4% | +14.8% / +25.9% | +16.4% / +15.7% |
| Marine IK (min) | +26.9% / +34.5% | +26.7% / +28.2% | +22.2% / +24.7% | +30.0% / +38.8% | +57.5% / +35.9% |
| Marine IK (pretty) | +32.2% / +34.4% | +22.6% / +25.9% | +21.5% / +21.3% | +51.8% / +70.6% | +31.5% / +35.5% |
| Mesh (min) | +108.6% / +27.7% | +17.0% / +9.8% | +29.4% / +20.6% | +46.1% / +24.4% | +17.0% / +10.5% |
| Mesh (pretty) | +105.3% / +22.5% | +15.5% / +8.5% | +22.6% / +14.0% | +57.7% / +37.2% | +47.2% / +19.6% |
| Semantic Scholar (min) | +18.2% / +22.4% | +11.8% / +15.0% | +18.2% / +22.9% | +39.5% / +31.4% | +25.0% / +18.2% |
| Semantic Scholar (pretty) | +18.3% / +16.5% | +9.6% / +12.7% | +11.5% / +15.2% | +24.9% / +32.2% | +9.8% / +11.3% |
| Twitter (min) | +24.0% / +30.7% | +20.8% / +25.4% | +18.3% / +25.1% | +24.0% / +40.5% | +26.3% / +21.5% |
| Twitter (pretty) | +20.6% / +28.1% | +13.0% / +16.8% | +9.2% / +9.7% | +16.5% / +39.2% | +14.0% / +24.3% |
| Update Center (min) | +9.9% / +24.5% | +7.3% / +16.4% | +10.9% / +23.8% | +34.4% / +33.1% | +22.9% / +36.6% |
| Update Center (pretty) | +9.1% / +20.4% | +1.2% / +8.5% | +0.7% / +7.9% | +15.7% / +18.9% | −13.0% / +16.3% |

### 7.8 Small documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +41.5% / +81.0% | +71.6% / +85.5% | +73.2% / +87.6% | +104.8% / +79.7% | +73.8% / +117.2% |
| Apache Builds (pretty) | +37.8% / +66.2% | +60.0% / +77.4% | +63.6% / +76.1% | +98.7% / +107.7% | +71.0% / +99.3% |
| Canada (min) | +29.3% / +34.1% | +13.1% / +12.1% | +15.1% / +22.5% | +13.7% / +21.0% | +36.0% / +42.6% |
| Canada (pretty) | +30.3% / +35.7% | +9.7% / +12.3% | +17.1% / +22.1% | +11.9% / +17.2% | tie / +17.8% |
| CitmCatalog (min) | +36.6% / +42.9% | +55.6% / +61.1% | +59.2% / +62.5% | +78.7% / +86.3% | +85.3% / +105.2% |
| CitmCatalog (pretty) | +34.7% / +40.5% | +50.0% / +56.5% | +50.2% / +54.2% | +60.4% / +27.3% | +73.8% / +89.2% |
| Discord (min) | +161.8% / +236.5% | +239.3% / +285.8% | +216.1% / +246.4% | +308.0% / +280.7% | +362.6% / +421.8% |
| Discord (pretty) | +150.3% / +215.5% | +207.8% / +245.2% | +192.8% / +221.4% | +230.1% / +299.6% | +321.6% / +373.8% |
| Github Events (min) | +15.9% / +20.0% | +30.4% / +36.2% | +19.8% / +21.8% | +32.9% / +49.7% | +76.8% / +71.3% |
| Github Events (pretty) | +9.0% / +11.3% | +21.7% / +25.8% | +14.9% / +16.5% | +39.0% / +29.1% | +45.2% / +57.7% |
| Google Maps (min) | +10.4% / +10.0% | +13.3% / +14.2% | +8.3% / +10.3% | +39.6% / +49.7% | +16.9% / +18.5% |
| Google Maps (pretty) | +8.8% / +10.5% | +11.8% / +13.2% | +11.1% / +8.9% | +51.8% (n/c) / +40.7% | +24.7% / +10.4% |
| Instruments (min) | +132.1% / +145.7% | +191.3% / +197.5% | +130.1% / +132.2% | +130.9% / +157.0% | +245.3% / +257.8% |
| Instruments (pretty) | +126.6% / +135.2% | +168.3% / +174.3% | +112.9% / +113.7% | +155.6% (n/c) / +125.6% | +219.2% / +234.9% |
| Marine IK (min) | +48.4% / +53.7% | +56.3% / +61.3% | +58.1% / +62.6% | +73.7% / +105.4% | +89.6% / +96.7% |
| Marine IK (pretty) | +46.8% / +53.8% | +51.3% / +55.0% | +52.2% / +56.6% | +65.7% / +137.5% | +79.7% / +88.1% |
| Mesh (min) | +108.9% / +36.6% | +44.0% / +45.8% | +54.8% / +51.6% | +52.3% / +63.8% | +68.7% / +69.6% |
| Mesh (pretty) | +106.5% / +37.3% | +42.4% / +38.8% | +46.8% / +40.4% | +55.1% / +41.2% | +70.9% / +62.2% |
| Semantic Scholar (min) | +54.1% / +64.0% | +72.1% / +85.0% | +54.7% / +60.8% | +68.7% / +59.6% | +90.4% / +105.4% |
| Semantic Scholar (pretty) | +45.7% / +54.4% | +57.7% / +64.6% | +43.6% / +50.8% | +57.3% / +57.1% | +79.3% / +95.0% |
| Twitter (min) | +104.3% / +112.8% | +120.6% / +122.1% | +87.1% / +93.8% | +108.2% / +127.9% | +207.9% / +220.0% |
| Twitter (pretty) | +84.6% / +109.7% | +109.3% / +111.5% | +72.4% / +74.3% | +95.4% / +86.2% | +190.2% / +227.9% |
| Update Center (min) | +41.2% / +57.3% | +48.3% / +59.2% | +51.6% / +65.6% | +75.7% / +73.1% | +87.7% / +123.6% |
| Update Center (pretty) | +34.1% / +46.2% | +36.0% / +45.6% | +37.7% / +47.2% | +22.0% / +87.2% | +79.3% / +121.0% |

### 7.9 Small documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +23.9% / +45.6% | +22.5% / +27.3% | +26.6% / +30.2% | +29.7% / +48.3% | +35.5% / +29.3% |
| Apache Builds (pretty) | +23.1% / +26.8% | +23.4% / +25.2% | +20.5% / +23.1% | +214.3% / +47.4% | +19.6% / +21.0% |
| Canada (min) | +18.7% / +17.7% | +21.8% / +23.7% | +14.2% / +14.1% | +45.8% / +14.1% | +15.9% / +14.5% |
| Canada (pretty) | +20.9% / +22.5% | +15.4% / +15.7% | +17.1% / +18.5% | −58.7% / +22.2% | +12.4% / +16.8% |
| CitmCatalog (min) | +35.2% / +28.7% | +16.9% / +18.3% | +9.2% / +7.2% | tie / +19.1% | +21.0% / +21.0% |
| CitmCatalog (pretty) | +32.8% / +29.4% | +13.3% / +12.1% | +7.8% / +6.1% | +33.4% / tie | +5.7% / +5.5% |
| Discord (min) | +7.4% / +8.9% | +8.7% / +10.4% | +9.6% / +11.7% | +26.6% / +36.4% | +31.9% / +41.6% |
| Discord (pretty) | +7.5% / +9.5% | +9.7% / +7.3% | +4.2% / +6.0% | +39.0% / +32.7% | +16.6% / +22.3% |
| Github Events (min) | +17.9% / +24.0% | +10.0% / +13.5% | +11.3% / +9.5% | +20.9% / +21.0% | +9.9% / +40.0% |
| Github Events (pretty) | +14.0% / +19.1% | +15.9% / +18.8% | +13.2% / +12.6% | +29.8% / +17.6% | +1.4% / +7.6% |
| Google Maps (min) | +11.0% / +13.7% | +11.7% / +11.2% | +4.3% / +6.2% | tie / +23.9% | +25.2% / +26.6% |
| Google Maps (pretty) | +14.8% / +17.4% | +13.3% / +15.9% | +9.4% / +9.8% | +10.8% / +24.7% | +7.0% / +9.2% |
| Instruments (min) | +11.9% / +16.9% | +10.0% / +11.3% | +9.6% / +9.8% | +14.6% / tie | +27.6% / +26.1% |
| Instruments (pretty) | +7.1% / +14.0% | +3.4% / +5.8% | +7.0% / +8.6% | +30.7% / +11.8% | +14.6% / +15.8% |
| Marine IK (min) | +1.1% / +6.3% | +9.8% / +10.7% | +9.1% / +9.0% | +28.4% / tie | +31.6% / +24.7% |
| Marine IK (pretty) | +8.7% / +13.4% | +19.7% / +21.8% | +20.3% / +21.2% | +55.9% / +7.5% | +8.2% / +4.3% |
| Mesh (min) | +177.9% / +22.0% | +25.2% / +1.8% | +34.3% / +17.2% | +25.6% (n/c) / +19.1% | +38.4% / +12.2% |
| Mesh (pretty) | +165.0% / +21.0% | +27.8% / +6.6% | +20.5% / +7.1% | +41.7% / −8.4% | +29.8% / +6.6% |
| Semantic Scholar (min) | +22.4% / +32.9% | +8.8% / +10.6% | +7.1% / +8.0% | +37.7% / +32.9% | +26.2% / +24.9% |
| Semantic Scholar (pretty) | +16.1% / +22.5% | +2.8% / +4.6% | +1.4% / +1.5% | tie (n/c) / +13.5% | +14.6% / +11.6% |
| Twitter (min) | +24.0% / +36.7% | +8.1% / +8.7% | +6.1% / +5.4% | +31.6% / +23.0% | +33.8% / +6.2% |
| Twitter (pretty) | +22.9% / +27.5% | +1.2% / +4.3% | +2.4% / +1.1% | tie / +13.7% | +11.3% / +16.0% |
| Update Center (min) | +26.9% / +33.0% | +9.3% / +11.4% | +15.3% / +16.9% | +54.6% / +34.4% | +27.8% / +35.1% |
| Update Center (pretty) | +17.3% / +19.1% | +6.8% / +4.5% | +7.7% / +9.7% | +25.6% / tie | +10.5% / +13.5% |

### 7.10 Small documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +9.9% / +17.6% | +10.4% / +9.5% | +17.3% / +22.0% | +36.3% (n/c) / +36.9% (n/c) | +14.7% / +15.8% |
| Apache Builds (pretty) | +5.6% / +11.6% | +8.6% / +3.5% | +12.7% / +12.3% | tie / +18.5% | +5.4% / +7.3% |
| Canada (min) | +7.8% / +10.4% | +13.5% / +14.7% | +10.0% / +11.5% | +18.4% / +23.6% | +14.4% / +13.6% |
| Canada (pretty) | +13.1% / +12.6% | +8.3% / +9.8% | +12.3% / +12.9% | +22.2% / tie | +22.8% / +0.9% |
| CitmCatalog (min) | +14.3% / +9.5% | +10.2% / +8.3% | +9.1% / +6.2% | tie / +17.5% | +24.0% / +22.9% |
| CitmCatalog (pretty) | +8.1% / +9.2% | +7.9% / +3.7% | +3.7% / +4.8% | +20.1% / +16.8% | +18.7% / +34.9% |
| Discord (min) | +23.6% / +37.3% | +42.0% / +52.6% | +33.7% / +40.4% | +49.3% / +54.4% | +80.0% / +90.9% |
| Discord (pretty) | +21.7% / +27.2% | +34.7% / +38.0% | +25.2% / +31.4% | +51.7% / +46.0% | +87.6% / +68.1% |
| Github Events (min) | +13.6% / +24.9% | +22.0% / +31.2% | +14.0% / +14.7% | +56.2% / +65.1% (n/c) | +45.3% / +48.1% |
| Github Events (pretty) | +14.2% / +18.3% | +25.9% / +26.1% | +26.9% / +15.4% | +34.6% / +29.9% | +35.9% / +37.5% |
| Google Maps (min) | +7.2% / +7.7% | +4.1% / +6.2% | +2.4% / +2.1% | −4.1% / +20.2% | +13.3% / +13.0% |
| Google Maps (pretty) | +8.6% / +9.9% | +9.8% / +8.3% | +2.0% / +3.0% | +28.1% / +13.0% | −8.0% / +7.7% |
| Instruments (min) | +15.8% / +22.2% | +44.2% / +40.8% | +21.7% / +23.8% | +41.8% / +21.4% | +54.5% / +55.6% |
| Instruments (pretty) | +11.1% / +21.6% | +31.2% / +32.3% | +15.4% / +18.8% | +8.3% / +11.7% | +17.3% / +36.6% |
| Marine IK (min) | +13.2% / +18.0% | +56.9% / +59.3% | +37.7% / +49.5% | +29.3% / +34.5% | +43.0% / +43.6% |
| Marine IK (pretty) | +19.5% / +20.2% | +40.4% / +40.2% | +41.8% / +36.4% | +22.1% (n/c) / +45.0% | +27.4% / +27.4% |
| Mesh (min) | +153.7% / +8.1% | +25.3% / +10.7% | +31.2% / +10.9% | +38.2% / +7.4% | +42.1% / +7.6% |
| Mesh (pretty) | +139.0% / +30.2% | +22.7% / +7.2% | +18.0% / +6.6% | +32.5% (n/c) / +27.6% | +35.8% / +6.4% |
| Semantic Scholar (min) | +36.6% / +49.1% | +22.0% / +27.0% | +9.0% / +10.2% | −52.2% (n/c) / +64.5% | +54.8% / +54.8% |
| Semantic Scholar (pretty) | +24.8% / +34.8% | +15.5% / +13.6% | +4.4% / +8.6% | +39.0% / +32.3% | +28.8% / +31.3% |
| Twitter (min) | +20.9% / +36.4% | +22.2% / +22.5% | +18.5% / +22.9% | +57.9% / +9.4% | +41.4% / +41.9% |
| Twitter (pretty) | +17.3% / +13.9% | +10.5% / +12.8% | +17.5% / +15.7% | +24.4% / +33.6% | +26.7% / +39.2% |
| Update Center (min) | +17.1% / +20.5% | +12.7% / +6.5% | +6.7% / +10.1% | +31.3% / +27.7% | +37.7% / +19.6% |
| Update Center (pretty) | +10.7% / +11.1% | +3.0% / +1.6% | +4.7% / +3.9% | tie / −8.5% | +12.0% / +14.7% |

### 7.11 What the results show

- **Reverse order:** Jsonifier wins by the most on Discord, Twitter and Instruments, whose objects have many fields: +62.5% to +464.2% at full size, and +72.4% to +421.8% on the small copies. On Canada and Google Maps, whose objects are small, it wins by +7.1% to +84.8% at full size.
- **Losses:** all 18 are on macOS. We have not found the cause.

### 7.12 SVE2 on a Pixel 10

The same tests, and the streams from §8, also ran on two SVE2 builds. They are not part of the totals in the other sections.

**SVE2 results:**

| Build | Test group | Wins | Ties | Losses | Converged |
|---|---|---|---|---|---|
| Pixel 10 / Clang | Single documents, fresh | 181 | 1 | 15 | 195 / 197 |
| Pixel 10 / Clang | Single documents, reused | 176 | 2 | 15 | 191 / 193 |
| Pixel 10 / Clang | Streams | 28 | 2 | 4 | 34 / 34 |
| Pixel 10 / GCC | Single documents, fresh | 181 | 4 | 12 | 196 / 197 |
| Pixel 10 / GCC | Single documents, reused | 179 | 1 | 13 | 192 / 193 |
| Pixel 10 / GCC | Streams | 29 | 1 | 4 | 34 / 34 |

- **Single documents:** 717-8-55 across both builds, and 57-3-8 on the streams.
- **Reverse order:** 96-0-0 at full size and 95-1-0 on the small copies.
- **Losses:** 63 in total, 13 of them on Update Center. The largest is minified Apache Builds Small read in order (fresh, Clang), at −18.0%.

The setup:

- **Device:** a Google Pixel 10 (Tensor G5) with Android 16, pinned to its one Cortex-X4 core. Jsonifier runs its 128-bit SVE2 kernel and simdjson its arm64 kernel.
- **Commits:** Jsonifier `951e1d3`, simdjson `e14847559` and BenchmarkSuite `32342cd`. The runs are from December 31, 2026.
- **Compilers:** Clang 23.1.6 with Android NDK r28c, and GCC 16.2.0. Android's NDK has no GCC, so the GCC build is a static binary with glibc and libstdc++, where the Clang one uses Android's own C library and libc++. Only compare results within one build, since comparing the two also compares those.
- **Limits:** the x86 convergence limits from §6.
- **Correctness:** the tape check from §6 also ran on both builds. All 4,811,236 positions match simdjson's on each one.
- **Data:** the Json-Performance branch [`generic-parsing-sve2-main`](https://github.com/nihilai-collective/Json-Performance/tree/generic-parsing-sve2-main), which also lists the build steps.

**SVE2 POD tests:**

| Test | Pixel 10 Clang | Pixel 10 GCC |
|---|---|---|
| Bool | +17.5% | +13.6% (n/c) |
| Double | +36.0% | +47.9% |
| Int64 | +44.9% | +63.4% |
| String | +4.2% / +113.8% | +14.5% / +100.8% |
| Uint64 | +48.2% | +60.1% |

**SVE2 full-size documents, Pixel 10 Clang:**

| Test | In order | Reverse | Sparse | Sparse reverse |
|---|---|---|---|---|
| Apache Builds (min) | −1.9% / −6.6% | +33.5% / +53.9% | −1.5% / +2.4% | −3.6% / −2.2% |
| Apache Builds (pretty) | tie / −3.4% | +35.6% / +50.3% | +0.7% / +2.4% | −4.3% / −3.8% |
| Canada (min) | +48.3% (n/c) / +58.3% | +57.1% / +59.9% (n/c) | +28.5% / +28.5% | +27.0% / +29.1% |
| Canada (pretty) | +42.5% / +59.9% | +37.1% / +57.6% | +32.1% / +31.8% | +31.0% / +30.2% |
| CitmCatalog (min) | +12.4% / +12.1% | +64.6% / +68.6% | +21.5% / +21.4% | +26.2% / +26.0% |
| CitmCatalog (pretty) | +8.2% / +7.4% | +63.4% / +68.4% | +22.8% / +22.8% | +21.4% / +21.5% |
| Discord (min) | +21.9% / +27.5% | +337.7% / +361.7% | +2.3% / −0.8% | +50.3% / +56.4% |
| Discord (pretty) | +12.7% / +17.2% | +307.4% / +328.8% | +5.4% / +11.6% | +44.4% / +49.1% |
| Github Events (min) | +17.6% / +33.4% | +61.7% / +106.0% | +24.7% / +23.1% | +45.1% / +50.1% |
| Github Events (pretty) | +12.0% / +26.7% | +54.3% / +96.0% | +25.4% / +21.5% | +38.5% / +46.4% |
| Google Maps (min) | +1.3% / +7.8% | +7.2% / +1.5% | +4.1% / +5.1% | +10.3% / −0.9% |
| Google Maps (pretty) | +17.2% / +10.8% | +3.2% / +4.2% | +7.4% / +11.0% | −5.8% / +2.2% |
| Instruments (min) | +35.5% / +37.7% | +189.9% / +197.5% | +28.1% / +28.3% | +50.8% / +52.8% |
| Instruments (pretty) | +23.2% / +25.8% | +181.4% / +189.6% | +24.1% / +23.8% | +42.1% / +44.9% |
| Marine IK (min) | +36.6% / +39.7% | +88.3% / +100.0% | +13.9% / +13.8% | +47.6% / +46.9% |
| Marine IK (pretty) | +41.5% / +41.8% (n/c) | +93.2% / +100.2% | +25.4% / +25.8% | +44.2% / +65.7% |
| Mesh (min) | +54.5% / +56.0% | +91.8% / +102.8% | +52.1% / +35.5% | +59.8% / +37.0% |
| Mesh (pretty) | +47.9% / +52.7% | +82.2% / +116.1% | +50.9% / +34.1% | +55.4% / +33.6% |
| Semantic Scholar (min) | +9.1% / +5.8% | +19.4% / +23.0% | +25.1% / +31.4% | +36.4% / +45.5% |
| Semantic Scholar (pretty) | +2.6% / +1.3% | +18.0% / +21.7% | +15.9% / +29.2% | +33.0% / +39.6% |
| Twitter (min) | +11.1% / +17.8% | +141.2% / +164.5% | +36.7% / +37.5% | +52.7% / +54.2% |
| Twitter (pretty) | +13.8% / +11.7% | +128.1% / +153.1% | +30.1% / +31.3% | +43.6% / +45.2% |
| Update Center (min) | +0.9% / +1.0% | +64.1% / +79.3% | +16.6% / +19.3% | +14.4% / +16.7% |
| Update Center (pretty) | −4.9% / −6.7% | +56.2% / +68.8% | +12.9% / +15.0% | +10.8% / +12.2% |

**SVE2 full-size documents, Pixel 10 GCC:**

| Test | In order | Reverse | Sparse | Sparse reverse |
|---|---|---|---|---|
| Apache Builds (min) | +4.8% / +8.9% | +46.2% / +63.7% | +16.9% / +21.5% | +3.5% / +4.8% |
| Apache Builds (pretty) | +1.8% / +4.9% | +46.7% / +57.8% | +15.7% / +21.8% | +0.3% / +0.4% |
| Canada (min) | +20.8% / +28.3% | +24.0% / +30.0% | +26.0% / +22.0% | +20.0% / +20.2% |
| Canada (pretty) | +19.6% / +28.7% | +24.5% / +29.6% | +39.5% / +38.4% | +35.2% / +36.7% |
| CitmCatalog (min) | +2.3% / +2.4% | +85.1% / +90.0% | +14.7% / +14.8% | +14.8% / +14.9% |
| CitmCatalog (pretty) | +6.9% / +6.7% | +74.2% / +78.7% | +16.4% / +16.2% | +15.1% / +15.3% |
| Discord (min) | +15.3% / +19.9% | +276.4% / +311.6% | −2.1% / +2.5% | +23.6% / +28.2% |
| Discord (pretty) | +9.9% / +13.9% | +250.2% / +278.3% | −0.7% / +2.0% | +19.7% / +23.7% |
| Github Events (min) | +22.5% / +28.4% | +61.4% / +72.8% | +23.9% / +28.6% | +43.0% / +46.1% |
| Github Events (pretty) | +18.7% / +22.7% | +52.8% / +61.6% | +22.4% / +27.1% | +38.6% / +40.5% |
| Google Maps (min) | +9.5% / +15.5% | +4.8% / +5.6% | −0.9% / −1.8% | −5.2% / −5.7% |
| Google Maps (pretty) | +16.5% / +17.9% | +4.5% / +6.8% | +7.4% / +7.0% | −1.0% / −3.7% |
| Instruments (min) | +26.2% / +30.7% | +138.5% / +144.6% | +9.3% / +9.5% | +29.7% / +31.9% |
| Instruments (pretty) | +17.3% / +19.1% | +116.0% / +122.5% | +4.0% / +4.7% | +21.5% / +23.7% |
| Marine IK (min) | +7.5% / +6.9% | +77.2% / +83.0% | +8.8% / +7.7% | +41.3% / +41.4% |
| Marine IK (pretty) | +11.2% / +11.3% | +73.0% / +77.3% | +23.9% / +23.9% | +45.5% / +46.4% |
| Mesh (min) | +40.6% / +42.5% | +109.0% / +115.3% | +41.1% / +36.6% | +39.9% / +36.1% |
| Mesh (pretty) | +35.4% / +37.1% | +86.5% / +91.1% | +36.4% / +33.1% | +35.1% / +32.0% |
| Semantic Scholar (min) | +6.0% / +7.7% (n/c) | +15.3% / +18.8% | +11.7% / +12.4% | +20.1% / +21.4% |
| Semantic Scholar (pretty) | +4.3% / +4.5% | +11.5% / +13.1% | +6.8% / +7.1% | +13.3% / +14.2% |
| Twitter (min) | +17.1% / +20.2% | +100.5% / +106.0% | +31.1% / +31.1% | +42.5% / +42.2% |
| Twitter (pretty) | +14.2% / +17.8% | +88.0% / +93.2% | +26.0% / +26.3% | +36.1% / +36.4% |
| Update Center (min) | +0.2% / −0.6% | +54.2% / +63.8% | +9.6% / +14.1% | +16.7% / +12.7% |
| Update Center (pretty) | −6.1% / −7.5% | +43.5% / +50.1% | +15.8% / +12.6% | +10.5% / +9.3% |

**SVE2 small documents, Pixel 10 Clang:**

| Test | In order | Reverse | Sparse | Sparse reverse |
|---|---|---|---|---|
| Apache Builds (min) | −18.0% / −2.4% | +70.3% / +68.0% | +4.5% / −0.4% | −1.0% / −1.3% |
| Apache Builds (pretty) | +2.3% / +3.6% | +38.3% / +62.2% | +14.2% / +4.6% | −8.6% / −0.5% |
| Canada (min) | +27.5% / +48.0% | +33.1% / +43.9% | +27.3% / +25.5% | +23.2% / +27.5% |
| Canada (pretty) | +30.9% / +43.9% | +29.7% / +46.3% | +24.2% / +26.3% | +27.6% / +25.0% |
| CitmCatalog (min) | +15.8% / +21.2% | +54.5% / +66.3% | +9.8% / +22.7% | +19.5% / +34.9% |
| CitmCatalog (pretty) | +9.8% / +13.3% | +52.9% / +63.2% | +19.8% / +20.3% | +5.3% / +21.2% |
| Discord (min) | −11.8% / +24.7% | +278.8% / +329.2% | +13.0% / +9.6% | +55.0% / +67.5% |
| Discord (pretty) | −14.7% / +10.4% | +257.4% / +302.6% | +10.0% / +18.7% | +45.1% / +55.7% |
| Github Events (min) | +10.5% / +12.3% | +25.9% / +32.1% | +10.6% / +7.4% | +25.7% / +26.8% |
| Github Events (pretty) | +3.2% / +5.0% | +20.3% / +25.7% | +12.5% / +10.8% | +26.0% / +31.1% |
| Google Maps (min) | +6.1% / +8.4% | +3.4% / +3.7% | +35.9% / +5.7% | −9.5% / −0.8% |
| Google Maps (pretty) | +7.6% / +8.7% | +13.1% / tie | +8.3% / +8.5% | +8.0% / −0.1% |
| Instruments (min) | +34.1% / +38.3% | +187.0% / +205.0% | +28.4% / +36.7% | +43.3% / +58.5% |
| Instruments (pretty) | +20.5% / +26.9% | +175.3% / +188.0% | +22.9% / +26.7% | +40.3% / +32.5% |
| Marine IK (min) | +46.3% / +57.3% | +87.6% / +93.4% | +11.4% / +13.5% | +50.8% / +42.4% |
| Marine IK (pretty) | +42.0% / +52.3% | +77.8% / +90.0% | +18.5% / +33.4% | +34.7% / +38.3% |
| Mesh (min) | +74.4% / +63.4% | +77.8% / +77.0% | +61.8% / +21.2% | +59.0% / +17.3% |
| Mesh (pretty) | +59.0% / +59.7% | +72.4% / +78.7% | +63.6% / +33.4% | +40.5% / +15.0% |
| Semantic Scholar (min) | +9.5% / −0.7% | +71.2% / +59.8% | +14.4% / +17.3% | +30.2% / +37.3% |
| Semantic Scholar (pretty) | −6.5% / −6.9% | +46.0% / +56.2% | +16.2% / +13.4% | +13.2% / +31.6% |
| Twitter (min) | +6.3% / +13.4% | +125.9% / +147.1% | +18.0% / +24.3% | +40.0% / +34.1% |
| Twitter (pretty) | +9.1% / +8.7% | +123.0% / +140.3% | +25.8% / +21.3% | +28.2% / +29.6% |
| Update Center (min) | −0.8% / +7.7% | +23.7% / +64.1% | +21.0% / +23.8% | +17.0% / +19.1% |
| Update Center (pretty) | −17.4% (n/c) / tie | +37.4% / +55.0% | +7.0% / +17.9% | +18.5% / +11.8% |

**SVE2 small documents, Pixel 10 GCC:**

| Test | In order | Reverse | Sparse | Sparse reverse |
|---|---|---|---|---|
| Apache Builds (min) | −3.2% / −3.0% | +51.6% / +57.9% | +11.1% / +11.9% | +11.9% / +13.9% |
| Apache Builds (pretty) | −2.1% / −2.4% | +47.6% / +53.5% | +13.3% / +19.8% | +6.0% / +7.3% |
| Canada (min) | +22.2% / +25.2% | +24.5% / +28.8% | +19.4% / +19.8% | +16.3% / +16.4% |
| Canada (pretty) | +27.4% / +32.6% | +25.3% / +29.8% | +33.8% / +34.4% | +29.8% / +29.7% |
| CitmCatalog (min) | +7.5% / +10.1% | +60.9% / +67.5% | +13.4% / +12.1% | +10.9% / +9.2% |
| CitmCatalog (pretty) | +8.8% / +12.3% | +54.4% / +59.9% | +13.7% / +14.7% | +10.2% / +10.9% |
| Discord (min) | +13.0% / +11.5% | +229.7% / +266.9% | −2.1% / −2.5% | +31.0% / +34.5% |
| Discord (pretty) | +9.0% / +16.5% | +200.6% / +235.9% | +1.2% / −1.1% | +25.4% / +29.4% |
| Github Events (min) | +1.1% / +3.4% | +18.4% / +19.3% | +9.3% / +11.6% | +22.1% / +24.1% |
| Github Events (pretty) | tie / tie | +12.7% / +12.4% | +12.1% / +13.7% | +22.4% / +21.2% |
| Google Maps (min) | +7.5% / +7.7% | +5.9% / +5.8% | tie / −2.2% | −4.3% / −5.2% |
| Google Maps (pretty) | +21.3% / +19.1% | +5.9% / +5.9% | +7.8% / +6.6% | tie / −0.8% |
| Instruments (min) | +28.9% / +32.1% | +160.9% / +145.8% | +10.0% / +11.2% | +30.7% / +33.2% |
| Instruments (pretty) | +22.2% / +23.4% | +143.3% / +126.2% | +8.6% / +10.1% | +23.4% / +24.6% |
| Marine IK (min) | +25.6% / +30.0% | +79.9% / +85.8% | +10.7% / +10.4% | +37.6% / +38.7% |
| Marine IK (pretty) | +19.5% / +29.7% | +78.3% / +76.9% | +23.4% / +23.9% | +42.8% / +41.8% |
| Mesh (min) | +42.2% / +36.6% | +67.6% / +66.1% | +29.8% / +19.2% | +26.3% / +15.3% |
| Mesh (pretty) | +38.0% / +29.3% | +62.0% / +57.0% | +25.3% / +15.0% | +23.3% / +12.8% |
| Semantic Scholar (min) | +4.4% / +6.9% | +43.3% / +39.0% | +20.0% / +21.1% | +28.8% / +30.3% |
| Semantic Scholar (pretty) | tie / +5.2% | +25.8% / +34.1% | +13.9% / +14.1% | +20.7% / +22.4% |
| Twitter (min) | +19.5% / +18.7% | +78.3% / +81.1% | +15.8% / +16.3% | +22.8% / +22.5% |
| Twitter (pretty) | +13.8% / +11.5% | +65.7% / +68.6% | +13.5% / +13.3% | +18.3% / +18.2% |
| Update Center (min) | −2.0% / +3.4% | +31.7% / +42.7% | +26.1% / +28.0% | +22.7% / +23.4% |
| Update Center (pretty) | −10.7% / −4.3% | +27.3% / +33.1% | +18.7% / +20.0% | +14.2% / +15.2% |

**SVE2 streams:**

| Test | Pixel 10 Clang, in order | Pixel 10 Clang, reverse | Pixel 10 GCC, in order | Pixel 10 GCC, reverse |
|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | +15.6% | n/a | +38.1% | n/a |
| Large Amazon Cellphones (NDJSON) | +13.8% | n/a | +23.1% | n/a |
| Stream Formats Small (NDJSON) | +20.5% | n/a | +3.2% | n/a |
| Stream Formats Small (comma) | +64.9% | n/a | +61.5% | n/a |
| Stream Formats Large (NDJSON) | +29.5% | n/a | +47.9% | n/a |
| Stream Formats Large (comma) | +33.0% | n/a | +53.8% | n/a |
| Apache Builds (NDJSON) | −2.7% | −2.7% | +3.1% | −6.1% |
| Apache Builds (comma) | +7.4% | +4.6% | +12.6% | +6.1% |
| CitmCatalog (NDJSON) | +2.4% | +26.0% | +0.5% | +33.3% |
| CitmCatalog (comma) | +10.3% | +34.2% | +11.3% | +47.6% |
| Google Maps (NDJSON) | +8.2% | tie | +6.8% | −8.3% |
| Google Maps (comma) | +12.7% | +3.3% | +17.6% | +2.0% |
| Instruments (NDJSON) | +26.6% | +37.0% | +21.9% | +22.1% |
| Instruments (comma) | +38.2% | +56.4% | +34.5% | +42.0% |
| Semantic Scholar (NDJSON) | −3.1% | +36.7% | tie | +43.2% |
| Semantic Scholar (comma) | tie | +44.5% | +4.1% | +50.8% |
| Twitter (NDJSON) | +11.2% | +161.9% | +7.3% | +93.8% |
| Twitter (comma) | +20.9% | +168.1% | +16.9% | +100.5% |
| Update Center (NDJSON) | −11.2% | +49.7% | −10.9% | +52.0% |
| Update Center (comma) | +4.4% | +55.4% | −1.4% | +60.9% |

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

On the three AVX2 builds, Jsonifier reads the in-order corpus streams 0.2% to 13.2% slower with commas than with whitespace.

### 8.3 Method

The streaming benchmarks are part of the same run as §6. Both libraries use a 1 MiB batch, and simdjson runs on a single thread. There are 34 tests per build, in two groups:

- **Amazon Cellphones and Stream Formats.** These follow simdjson's streaming benchmarks. *Amazon Cellphones* is the `amazon_cellphones.ndjson` file from the simdjson repository, and *Large Amazon Cellphones* repeats it to 10 MiB. *Stream Formats* uses documents with 16-byte (Small) and 4096-byte (Large) payloads, repeated to 16 MB, where simdjson generates 128 MB of them.
- **Corpus streams.** The main array of records in seven of the documents from §6 is split into one document per record, minified, and repeated to at least 4 MiB. These are Apache Builds, CitmCatalog, Google Maps, Instruments, Semantic Scholar, Twitter and Update Center. Each one is read in order and in reverse, separated by whitespace and by commas.

| Build | Stage-1 kernel | Converged |
|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 34 / 34 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 34 / 34 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 34 / 34 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 23 / 34 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 12 / 34 |

The commits, hosts and convergence limits are the same as in §6. Each document is read into a new output object.

### 8.4 Results

As in §7, the percentages are Jsonifier's throughput relative to simdjson On Demand.

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| Linux / Clang | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| Linux / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| macOS / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| macOS / Clang | 6-0-0 | 12-1-1 | 14-0-0 | 32-1-1 |
| **All** | **30-0-0** | **68-1-1** | **70-0-0** | **168-1-1** |

**Amazon Cellphones and Stream Formats:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | +4.9% | +11.8% | +27.8% | +8.9% | +30.8% |
| Large Amazon Cellphones (NDJSON) | +2.0% | +1.7% | +15.8% | +16.4% | +26.6% |
| Stream Formats Small (NDJSON) | +22.4% | +8.9% | +13.4% | +11.6% (n/c) | +3.3% |
| Stream Formats Small (comma) | +80.9% | +88.4% | +119.6% | +93.4% (n/c) | +76.7% (n/c) |
| Stream Formats Large (NDJSON) | +8.0% | +0.7% | +4.8% | +23.0% | +6.0% |
| Stream Formats Large (comma) | +12.8% | +6.7% | +12.1% | +34.1% | +10.9% (n/c) |

**Corpus record streams, in order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +25.3% | +30.8% | +29.0% | +59.3% | +22.8% (n/c) |
| Apache Builds (comma) | +32.6% | +39.7% | +46.8% | +69.5% (n/c) | +39.0% |
| CitmCatalog (NDJSON) | +14.1% | +15.8% | +9.3% | +8.3% | tie (n/c) |
| CitmCatalog (comma) | +25.5% | +35.7% | +34.7% | +21.2% | +21.2% (n/c) |
| Google Maps (NDJSON) | +36.4% | +34.7% | +25.5% | +30.8% | +19.2% (n/c) |
| Google Maps (comma) | +45.1% | +46.5% | +45.8% | +41.0% (n/c) | +39.6% (n/c) |
| Instruments (NDJSON) | +34.9% | +42.1% | +27.3% | +25.5% | +59.0% (n/c) |
| Instruments (comma) | +48.1% | +63.8% | +71.9% | +47.4% (n/c) | +39.0% (n/c) |
| Semantic Scholar (NDJSON) | +9.4% | +9.0% | +9.7% | +21.0% (n/c) | +14.6% (n/c) |
| Semantic Scholar (comma) | +17.8% | +16.3% | +22.0% | +33.9% | +50.6% (n/c) |
| Twitter (NDJSON) | +33.5% | +11.5% | +9.9% | +20.4% | −7.0% (n/c) |
| Twitter (comma) | +43.5% | +27.1% | +36.5% | +50.9% | +36.1% |
| Update Center (NDJSON) | +15.6% | +13.9% | +15.2% | +44.0% | +28.7% (n/c) |
| Update Center (comma) | +20.6% | +24.6% | +27.9% | +45.6% | +32.1% (n/c) |

**Corpus record streams, keys in reverse order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +15.3% | +14.6% | +19.1% | +35.7% (n/c) | +50.7% |
| Apache Builds (comma) | +21.6% | +28.5% | +38.9% | +54.9% | +64.0% |
| CitmCatalog (NDJSON) | +22.1% | +29.7% | +30.4% | +31.5% | +59.9% |
| CitmCatalog (comma) | +34.8% | +51.3% | +51.2% | +56.2% | +35.8% (n/c) |
| Google Maps (NDJSON) | +11.5% | +9.6% | +11.4% | +14.8% | +3.9% (n/c) |
| Google Maps (comma) | +19.1% | +20.2% | +28.6% | +26.5% | +13.4% (n/c) |
| Instruments (NDJSON) | +56.4% | +31.6% | +36.3% | +18.8% (n/c) | +20.0% |
| Instruments (comma) | +68.3% | +49.2% | +73.7% | +12.5% (n/c) | +88.9% |
| Semantic Scholar (NDJSON) | +61.5% | +84.8% | +77.7% | +103.5% (n/c) | +93.2% |
| Semantic Scholar (comma) | +74.0% | +93.1% | +87.9% | +54.5% (n/c) | +86.6% (n/c) |
| Twitter (NDJSON) | +157.7% | +145.1% | +119.9% | +106.3% | +244.2% (n/c) |
| Twitter (comma) | +169.7% | +158.6% | +132.7% | +129.0% | +167.0% (n/c) |
| Update Center (NDJSON) | +73.2% | +82.9% | +82.2% | +76.9% | +182.4% (n/c) |
| Update Center (comma) | +82.6% | +88.8% | +92.2% | +80.0% | +144.9% (n/c) |

## 9. AVX-512 builds

We also ran the whole suite on six AVX-512 builds, against simdjson's own AVX-512 kernel (`icelake`).

### 9.1 Method

The tests, commits and x86 convergence limits are the same as in §6 and §8.3, on the branches `generic-parsing-avx512-amd-main` and `generic-parsing-avx512-intel-main`. All six builds ran on January 1, 2027, on shared CI machines, not the ones from §7:

- **AMD:** EPYC 9V45 (Zen 5), on Linux `7.0.0-1024-azure` and Windows 10.0.26100.
- **Intel:** Xeon 6975P-C on Linux `7.0.0-1021-aws`, and Xeon Platinum 8573C on Windows 10.0.26100.
- **Compilers:** Clang 24.0, GCC 16.2.0 and MSVC 19.52.

| Build | Stage-1 kernel | Converged, single documents | Converged, streams |
|---|---|---|---|
| AMD Windows / MSVC | AVX-512 | 372 / 390 | 15 / 34 |
| AMD Linux / Clang | AVX-512 | 383 / 390 | 30 / 34 |
| AMD Linux / GCC | AVX-512 | 388 / 390 | 34 / 34 |
| Intel Windows / MSVC | AVX-512 | 375 / 390 | 22 / 34 |
| Intel Linux / Clang | AVX-512 | 390 / 390 | 34 / 34 |
| Intel Linux / GCC | AVX-512 | 386 / 390 | 34 / 34 |

### 9.2 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 195-1-1 |
| AMD Linux / Clang | 5-0-0 | 22-1-1 | 24-0-0 | 24-0-0 | 23-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-2-2 |
| AMD Linux / GCC | 5-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 16-0-8 | 24-0-0 | 24-0-0 | 24-0-0 | 188-0-9 |
| Intel Windows / MSVC | 4-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 24-0-0 | 195-2-0 |
| Intel Linux / Clang | 4-0-1 | 22-0-2 | 24-0-0 | 23-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 192-1-4 |
| Intel Linux / GCC | 4-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 22-0-2 | 22-1-1 | 24-0-0 | 21-2-1 | 22-1-1 | 186-5-6 |
| **All** | **26-1-3** | **137-3-4** | **144-0-0** | **143-0-1** | **140-1-3** | **133-2-9** | **144-0-0** | **140-3-1** | **142-1-1** | **1149-11-22** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 1-0-0 | 22-0-2 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 23-0-1 | 189-0-4 |
| AMD Linux / Clang | 1-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 191-0-2 |
| AMD Linux / GCC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 19-2-3 | 24-0-0 | 24-0-0 | 24-0-0 | 188-2-3 |
| Intel Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 24-0-0 | 22-0-2 | 24-0-0 | 190-1-2 |
| Intel Linux / Clang | 1-0-0 | 22-1-1 | 24-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 189-1-3 |
| Intel Linux / GCC | 1-0-0 | 22-1-1 | 24-0-0 | 24-0-0 | 22-0-2 | 22-2-0 | 24-0-0 | 22-2-0 | 22-1-1 | 183-6-4 |
| **All** | **6-0-0** | **137-2-5** | **144-0-0** | **143-0-1** | **141-0-3** | **135-5-4** | **144-0-0** | **140-2-2** | **140-1-3** | **1130-10-18** |

**Streams:**

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-1-1 | 11-3-0 | 14-0-0 | 29-4-1 |
| AMD Linux / Clang | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| AMD Linux / GCC | 6-0-0 | 10-2-2 | 13-0-1 | 29-2-3 |
| Intel Windows / MSVC | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 13-1-0 | 33-1-0 |
| **All** | **29-3-4** | **77-5-2** | **82-1-1** | **188-9-7** |

Each cell is wins-ties-losses.

Across the 2,340 single-document results (46 of them did not converge), Jsonifier won 2,279, tied 21 and lost 40: 1,149-11-22 with fresh output objects and 1,130-10-18 with reused ones. The AMD builds went 1,144-5-21 and the Intel builds 1,135-16-19. Across the 204 streaming results (35 of them did not converge) it won 188, tied 9 and lost 7.

### 9.3 POD tests

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Bool | +42.5% | +24.8% | +29.7% | +49.1% | +15.7% | +29.7% |
| Double | +79.0% | +35.1% | +59.3% | +48.6% | +29.6% | +37.4% |
| Int64 | +43.1% | +56.7% | +78.1% | +57.5% | +59.9% | +69.5% |
| String | −25.0% (n/c) / +80.6% | +2.5% / +34.0% | +13.2% / +43.8% | tie (n/c) / +72.3% | −4.1% / +18.2% | −6.6% / +12.6% |
| Uint64 | +54.4% | +64.3% | +71.1% | +57.1% | +68.2% | +70.7% |

### 9.4 Documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +8.5% / +9.0% | +16.3% / +21.1% | +5.9% / +9.7% | +19.5% / +33.3% | +22.8% / +34.2% | +15.0% / +25.5% |
| Apache Builds (pretty) | +7.8% / +12.1% | +14.3% / +23.1% | +6.3% / +6.5% | +19.3% / +35.3% | +24.6% / +33.6% | +16.8% / +21.9% |
| Canada (min) | +175.6% (n/c) / +220.4% | +2.4% / +0.5% | +10.5% / +11.4% | +37.8% / +46.8% | +4.0% / +4.2% | +10.8% / +14.5% |
| Canada (pretty) | +155.9% / +196.5% | +6.4% / +6.9% | +11.3% / +12.1% | +38.1% / +46.6% | +2.8% / +3.1% | +12.8% / +15.9% |
| CitmCatalog (min) | +7.0% / +6.0% | +7.3% / +1.1% | +10.1% / +10.8% | +17.4% / +18.9% | +11.1% / +12.3% | +12.7% / +13.9% |
| CitmCatalog (pretty) | +18.4% / +14.7% (n/c) | +8.8% / +10.8% | +8.3% / +8.0% | +21.7% / +20.5% | +9.2% / +10.1% | +11.4% / +12.5% |
| Discord (min) | +21.8% / +29.3% | +27.8% / +41.6% | +5.1% / +9.9% | +27.7% / +41.4% | +30.1% / +41.2% | +10.6% / +15.7% |
| Discord (pretty) | +13.9% / +16.9% | +20.0% / +27.2% | +5.2% / +6.4% | +19.9% / +33.5% | +21.8% / +31.7% | +11.1% / +12.3% |
| Github Events (min) | +32.9% / +38.7% | +49.2% / +59.2% | +27.8% / +40.9% | +26.2% / +40.7% | +41.3% / +63.3% | +30.3% / +37.2% |
| Github Events (pretty) | +29.5% / +39.2% | +49.3% / +60.6% | +22.3% / +36.8% | +26.1% / +33.5% | +37.7% / +47.1% | +26.1% / +32.3% |
| Google Maps (min) | +8.7% / +13.5% | +29.3% / +31.1% | +5.3% / +5.3% | +30.5% / +32.1% | +27.5% / +32.0% | +22.2% / +17.7% |
| Google Maps (pretty) | +10.4% / +20.4% | +26.2% / +27.2% | +2.7% / +2.3% | +27.1% / +32.1% | +21.9% / +24.5% | +8.6% / +12.5% |
| Instruments (min) | +11.4% / +12.9% | +27.9% / +30.0% | +12.7% / +12.5% | +29.3% / +34.4% | +34.3% / +40.0% | +4.6% / +3.9% |
| Instruments (pretty) | +20.3% / +19.1% | +29.9% / +27.0% | +9.8% / +7.9% | +24.2% / +31.0% | +22.6% / +24.7% | tie / −1.3% |
| Marine IK (min) | +74.5% (n/c) / +75.9% | −3.0% / −1.3% | +5.8% / +7.2% | +24.0% / +21.2% | −5.7% / −6.1% | +0.7% / +0.3% |
| Marine IK (pretty) | +73.3% / +77.2% | tie / +2.0% | +6.5% / +7.1% | +23.6% (n/c) / +26.2% (n/c) | −1.1% / tie | +4.9% / +4.9% |
| Mesh (min) | +107.4% / +109.1% | +18.0% / +17.5% | +21.8% / +19.0% | +31.3% / +23.8% | +22.4% / +18.0% | +17.6% / +12.3% |
| Mesh (pretty) | +105.7% / +105.1% (n/c) | +18.5% / +15.1% | +22.0% / +19.7% | +29.9% / +23.6% | +21.1% / +17.2% | +18.1% / +12.0% |
| Semantic Scholar (min) | tie (n/c) / −9.3% (n/c) | +14.1% (n/c) / +4.1% (n/c) | +8.6% / +7.9% | +12.3% (n/c) / +17.5% | +8.6% / +12.0% | +9.6% / +13.9% |
| Semantic Scholar (pretty) | +7.7% (n/c) / −9.8% (n/c) | +8.6% (n/c) / +5.8% | +3.7% / +2.9% | +13.0% / +12.8% | +5.1% / +8.1% | +0.9% / tie |
| Twitter (min) | +13.8% / +28.5% | +14.1% / +25.6% | +4.1% / +4.5% | +24.5% / +29.5% | +18.6% / +24.6% | +9.9% / +13.2% |
| Twitter (pretty) | +22.3% / +21.7% | +17.9% / +18.7% | +4.0% / +7.5% | +19.6% / +22.3% | +11.5% / +18.0% | +7.2% / +7.9% |
| Update Center (min) | +10.7% / +14.2% | +14.5% / +18.6% | +6.0% / +7.0% | +18.6% / +24.3% | +15.2% / +18.8% | +8.9% / +10.3% |
| Update Center (pretty) | +5.4% / +5.8% | +6.2% / +6.3% | −0.7% / +0.6% | +19.2% / +23.5% | +12.0% / +11.5% | +4.1% / +3.8% |

### 9.5 Documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +52.5% / +72.9% | +84.8% / +106.1% | +62.6% / +82.1% | +45.5% / +69.0% | +51.2% / +86.3% | +55.4% / +75.5% |
| Apache Builds (pretty) | +50.6% / +61.1% | +80.6% / +107.7% | +64.9% / +78.7% | +46.6% / +67.1% | +64.9% / +75.9% | +57.4% / +74.6% |
| Canada (min) | +166.5% (n/c) / +197.0% (n/c) | +7.5% / +11.1% | +12.5% / +15.9% | +49.0% / +48.8% | +7.6% / +8.3% | +14.8% / +18.3% |
| Canada (pretty) | +161.5% / +181.4% (n/c) | +9.8% / +12.2% | +14.0% / +15.9% | +45.0% / +48.6% (n/c) | +9.3% / +11.3% | +17.7% / +21.4% |
| CitmCatalog (min) | +62.1% / +73.9% | +83.9% / +85.8% | +94.3% / +98.0% | +57.6% / +61.5% | +57.8% / +61.9% | +64.7% / +68.2% |
| CitmCatalog (pretty) | +70.0% / +73.6% | +79.2% / +84.0% | +92.3% / +100.5% | +61.9% / +62.8% | +57.8% / +61.8% | +61.9% / +66.1% |
| Discord (min) | +311.1% / +363.7% | +352.7% / +412.5% | +310.5% / +341.7% | +199.9% / +235.3% | +257.9% / +287.6% | +217.5% / +242.2% |
| Discord (pretty) | +279.1% / +318.8% | +341.2% / +374.1% | +277.8% / +300.0% | +182.9% / +214.3% | +226.2% / +254.3% | +216.1% / +239.4% |
| Github Events (min) | +89.8% / +111.6% | +100.6% / +117.7% | +71.6% / +77.0% | +82.9% / +104.0% | +103.2% / +120.0% | +83.8% / +95.0% |
| Github Events (pretty) | +77.3% / +99.8% | +88.4% / +102.8% | +61.0% / +67.8% | +66.8% / +87.0% | +92.2% / +103.8% | +80.8% / +93.3% |
| Google Maps (min) | +18.1% / +16.5% | +24.7% / +26.4% | +11.5% / +12.7% | +19.6% / +20.2% | +13.7% / +12.9% | +7.4% / +8.5% |
| Google Maps (pretty) | +23.4% / +24.4% | +17.6% / +21.7% | +7.9% / +7.5% | +17.4% / +19.6% | +11.7% / +13.1% | +2.1% / +1.2% |
| Instruments (min) | +199.9% / +216.3% | +185.7% / +181.4% | +147.5% / +151.9% | +173.4% / +180.3% | +179.5% / +185.0% | +154.8% / +161.1% |
| Instruments (pretty) | +187.2% / +210.5% | +165.9% / +165.1% | +124.5% / +127.8% | +155.3% / +156.4% | +159.8% / +164.3% | +144.1% / +142.6% |
| Marine IK (min) | +134.1% / +151.3% | +80.0% / +78.1% | +79.9% / +83.6% | +81.0% / +93.8% | +49.4% / +53.3% | +75.3% / +80.0% |
| Marine IK (pretty) | +135.1% / +154.4% | +69.3% (n/c) / +78.5% | +73.2% / +75.3% | +85.6% (n/c) / +83.9% | +66.5% / +69.5% | +69.3% / +73.7% |
| Mesh (min) | +143.6% / +166.8% | +87.6% / +89.3% | +78.2% / +80.5% | +62.4% / +70.0% | +66.5% / +65.6% | +61.9% / +60.5% |
| Mesh (pretty) | +157.6% / +162.1% | +88.0% / +88.0% | +77.2% / +79.2% | +72.0% / +71.3% | +70.7% / +65.8% | +67.2% / +61.3% |
| Semantic Scholar (min) | +42.3% (n/c) / +43.7% (n/c) | +19.5% / +22.0% (n/c) | +16.8% / +23.1% (n/c) | +34.7% (n/c) / +43.2% (n/c) | +30.1% / +38.8% | +20.5% (n/c) / +30.0% (n/c) |
| Semantic Scholar (pretty) | +13.1% (n/c) / +39.4% | +22.4% / +16.7% | +11.8% / +14.9% | +27.2% / +40.5% (n/c) | +26.4% / +31.3% | +11.5% (n/c) / +17.1% (n/c) |
| Twitter (min) | +155.1% / +168.8% | +142.9% / +153.4% | +104.1% / +108.3% | +136.0% / +151.7% | +118.5% / +123.8% | +106.9% / +111.1% |
| Twitter (pretty) | +166.9% / +166.8% | +133.1% / +146.1% | +94.9% / +97.9% | +122.9% / +139.8% | +104.3% / +111.0% | +97.6% / +102.3% |
| Update Center (min) | +85.9% / +100.0% | +82.9% / +99.9% | +65.8% / +77.0% | +76.7% / +87.1% | +82.0% / +96.5% | +73.1% / +82.6% |
| Update Center (pretty) | +72.5% / +88.1% | +66.2% / +82.6% | +53.4% / +65.4% | +72.6% / +80.6% | +66.4% / +78.5% | +64.3% / +72.1% |

### 9.6 Documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +11.2% / +14.4% | +24.5% / +37.1% | +19.9% / +23.0% | +26.8% / +44.6% | +32.4% / +34.1% | +31.4% / +40.8% |
| Apache Builds (pretty) | +12.8% / +18.8% | +31.7% / +44.9% | +15.4% / +15.3% | +24.6% / +41.3% | +35.3% / +40.8% | +21.7% / +29.2% |
| Canada (min) | +32.5% / +39.5% | +43.1% / +44.9% | +14.2% / +8.0% | +42.5% / +44.0% | +11.4% / +12.4% | +10.5% / +10.9% |
| Canada (pretty) | +33.7% / +38.8% | +41.9% / +38.1% | +16.6% / +16.5% | +18.1% / +17.3% | +12.0% / +11.0% | +17.6% / +17.1% |
| CitmCatalog (min) | +23.6% / +26.2% | +38.8% / +41.0% | +27.1% / +30.3% | +6.1% / +5.6% | +18.4% / +18.0% | +11.9% / +12.7% |
| CitmCatalog (pretty) | +25.0% / +25.6% | +35.4% / +39.6% | +28.4% / +27.5% | +7.1% / +8.7% | +13.1% / +13.7% | +12.9% / +13.1% |
| Discord (min) | +4.8% / +4.9% | +7.9% / +15.1% | +1.2% / +1.4% | +12.9% / +21.8% | +9.5% / +12.7% | +8.7% / +12.7% |
| Discord (pretty) | +5.8% / +6.6% | +10.9% / +15.6% | +0.4% / +2.9% | +15.0% / +22.5% | +10.9% / +14.1% | +4.7% / +8.3% |
| Github Events (min) | +32.3% / +31.4% | +17.8% / +24.3% | +19.8% / +23.1% | +30.6% / +35.4% | +19.8% / +23.1% | +25.6% / +28.5% |
| Github Events (pretty) | +27.9% / +33.2% | +32.1% / +30.8% | +17.5% / +20.7% | +23.8% / +22.6% | +16.7% / +18.9% | +16.9% / +19.3% |
| Google Maps (min) | +22.3% / +22.6% | +10.4% / +12.2% | +6.3% / +6.7% | +18.9% / +19.5% | +11.2% / +15.0% | +11.3% / +12.1% |
| Google Maps (pretty) | +29.6% / +26.6% | +24.6% / +22.7% | +5.4% / +5.7% | +19.9% / +26.8% | +18.7% / +19.6% | +9.3% / +8.5% |
| Instruments (min) | +33.3% / +40.8% | +31.9% / +27.4% | +10.7% / +10.5% | +40.9% / +50.3% | +15.7% / +16.5% | +13.5% / +15.0% |
| Instruments (pretty) | +36.5% / +40.3% | +26.7% / +26.4% | +12.0% / +14.1% | +41.2% / +49.1% | +15.3% / +17.8% | +9.9% / +10.7% |
| Marine IK (min) | +43.1% / +43.8% | +24.5% / +27.4% | +45.0% / +45.2% | +19.6% / +20.5% | −17.1% / −17.4% | +15.2% / +15.4% |
| Marine IK (pretty) | +27.6% / +26.8% | +29.2% / +26.8% | +38.6% / +39.0% | +18.4% / +16.9% | +9.4% / +9.3% | +17.2% / +17.6% |
| Mesh (min) | +45.5% / +41.7% | +28.7% / +19.4% | +26.3% / +20.5% | +35.9% / +22.3% | +24.7% / +16.8% | +16.1% / +8.0% |
| Mesh (pretty) | +44.1% / +37.7% | +29.2% / +23.6% | +25.6% / +20.8% | +36.0% / +18.8% | +22.9% / +13.9% | +17.8% / +7.9% |
| Semantic Scholar (min) | +16.1% (n/c) / +24.7% | +12.7% / +21.4% | +9.9% / +10.9% | +12.6% / +15.2% | +13.2% / +15.7% | +10.9% / +12.9% |
| Semantic Scholar (pretty) | +17.4% / +34.3% | +17.1% (n/c) / +10.8% | +9.7% / +6.5% | +12.2% (n/c) / +11.7% | +8.1% / +9.1% | +6.9% / +7.0% |
| Twitter (min) | +45.6% / +52.0% | +29.8% / +21.5% | +27.2% / +28.2% | +19.0% / +22.5% | +24.6% / +24.5% | +16.4% / +18.1% |
| Twitter (pretty) | +33.6% / +34.9% | +31.2% / +22.7% | +21.3% / +21.5% | +12.1% / +12.9% | +16.9% / +16.4% | +16.1% / +16.8% |
| Update Center (min) | +27.2% / +35.0% | +30.6% / +31.8% | +23.6% / +26.3% | +19.8% / +28.5% | +20.5% / +26.8% | +18.2% / +25.0% |
| Update Center (pretty) | +23.6% / +31.7% | +25.7% / +26.8% | +26.8% / +25.9% | +17.8% / +24.2% | +19.2% / +22.5% | +12.5% / +11.8% |

### 9.7 Documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +10.3% / +5.1% | +14.6% / +17.0% | +9.7% / +9.8% | +21.6% / +34.5% | +18.7% / +18.3% | +14.3% / +15.5% |
| Apache Builds (pretty) | +4.9% / +7.1% | +10.1% / +11.2% | +5.6% / +5.6% | +16.9% / +22.8% | +9.9% / +13.9% | +10.3% / +11.1% |
| Canada (min) | +38.0% / +25.8% | +21.5% / +19.5% | +6.4% (n/c) / +8.6% | +15.4% / +18.5% (n/c) | +8.8% / +9.8% | +7.2% / +7.4% |
| Canada (pretty) | +36.4% / +35.4% | +19.4% / +21.1% | +12.8% / +14.8% | +7.2% / +9.0% | +7.9% / +7.6% | +13.8% / +13.5% |
| CitmCatalog (min) | +17.6% / +24.4% | +7.2% / +8.7% | +13.7% / +13.3% | +19.4% / +18.8% | +2.2% / +1.1% | +5.0% / +5.1% |
| CitmCatalog (pretty) | +27.0% / +25.5% | −2.3% / −1.4% | +18.1% / +16.1% | +25.7% / +27.4% | tie / +0.5% | +4.0% / +4.8% |
| Discord (min) | +40.8% / +50.9% | +43.6% / +53.1% | +23.3% / +27.0% | +34.1% / +46.7% | +47.5% / +59.9% | +26.5% / +32.2% |
| Discord (pretty) | +40.9% / +50.2% | +44.9% / +47.6% | +21.3% / +23.7% | +25.5% / +34.0% | +40.9% / +53.2% | +19.8% / +24.5% |
| Github Events (min) | +76.8% / +88.2% | +71.0% / +75.8% | +51.0% / +58.1% | +52.5% / +57.8% | +36.6% / +42.8% | +40.5% / +42.2% |
| Github Events (pretty) | +78.9% / +74.8% | +59.9% / +67.5% | +46.5% / +43.6% | +46.1% / +53.9% | +30.9% / +34.1% | +29.9% / +31.5% |
| Google Maps (min) | +16.7% / +15.7% | +6.9% / +6.3% | +7.1% / +4.9% | +6.8% / +10.5% | +3.4% / +4.9% | −1.0% / −2.2% |
| Google Maps (pretty) | +20.9% / +19.7% | +8.9% / +8.0% | +5.6% / +4.6% | +9.7% / +11.3% | +5.5% / +7.1% | −7.2% / −6.5% |
| Instruments (min) | +65.6% / +67.9% | +52.5% / +55.2% | +41.4% / +43.8% | +35.9% / +42.8% | +44.0% / +46.4% | +28.5% / +29.6% |
| Instruments (pretty) | +61.4% / +63.2% | +45.7% / +49.0% | +32.8% / +35.8% | +37.1% / +43.3% | +30.5% / +32.1% | +17.1% / +19.4% |
| Marine IK (min) | +58.7% / +55.8% | +79.5% / +82.6% | +76.7% / +78.4% | +76.2% / +81.6% | +29.0% / +28.3% | +66.7% / +65.8% |
| Marine IK (pretty) | +56.2% / +43.5% | +63.8% / +63.0% | +61.8% / +63.0% | +49.6% / +47.0% | +38.3% / +38.2% | +43.4% / +44.7% |
| Mesh (min) | +46.1% / +41.0% | +29.3% / +22.6% | +25.8% / +20.9% | +33.2% / +20.7% | +21.6% / +13.4% | +15.0% / +8.2% |
| Mesh (pretty) | +43.9% / +35.5% | +25.3% / +22.3% | +25.8% / +21.1% | +32.2% / +18.5% | +20.2% / +11.9% | +16.2% / +7.0% |
| Semantic Scholar (min) | +69.2% (n/c) / +77.5% | +36.3% (n/c) / +45.7% | +27.1% / +29.6% | +32.7% / +36.0% | +29.9% / +33.5% | +27.4% / +30.0% |
| Semantic Scholar (pretty) | +77.6% / +84.6% | +39.8% / +22.5% | +25.2% / +25.7% | +28.5% / +41.4% (n/c) | +21.0% / +23.0% | +19.0% / +20.4% |
| Twitter (min) | +62.1% / +77.0% | +42.8% / +40.5% | +36.2% / +37.0% | +46.8% / +47.2% | +26.3% / +27.8% | +32.4% / +33.3% |
| Twitter (pretty) | +54.1% / +56.2% | +35.4% / +38.7% | +33.8% / +33.5% | +35.5% / +41.8% | +25.9% / +25.1% | +27.0% / +28.2% |
| Update Center (min) | +44.3% / +46.8% | +20.9% / +27.2% | +20.2% / +19.8% | +19.6% / +21.2% | +23.1% / +27.3% | +7.1% / +9.1% |
| Update Center (pretty) | +28.8% / +34.7% | +22.1% / +26.4% | +13.1% / +19.1% | +14.9% / +16.0% | +15.8% / +15.4% | +2.6% / +3.6% |

### 9.8 Small documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +19.5% / +27.8% | +25.8% / +21.3% | +3.2% / tie | +18.2% / +29.9% | +16.7% / +29.0% | +7.6% / +8.8% |
| Apache Builds (pretty) | +16.0% / +19.5% | +23.9% / +22.9% | +4.6% / +2.9% | +16.4% / +34.8% (n/c) | +20.4% / +29.8% | +8.5% / +16.7% |
| Canada (min) | +127.8% / +165.4% | +5.5% / +8.3% | +18.9% / +18.3% | +37.3% / +35.4% (n/c) | +11.5% / +11.3% | +14.6% / +17.0% |
| Canada (pretty) | +138.9% / +147.4% | +9.0% / +8.2% | +15.9% / +16.9% | +33.1% / +75.2% | +9.3% / +12.9% | +12.7% / +14.5% |
| CitmCatalog (min) | +30.2% / +35.2% | +4.1% / +5.2% | +7.1% / +9.8% | +11.0% / +17.3% | +13.0% / +16.2% | +10.9% / +16.3% |
| CitmCatalog (pretty) | +29.1% / +33.7% | +1.2% / +8.5% | +3.0% / +5.9% | +2.1% / +16.6% | +9.9% / +8.9% | +11.9% / +12.6% |
| Discord (min) | +14.0% / +42.7% | +17.5% / +30.7% | −2.3% / +2.5% | +19.4% / +45.1% | +14.8% / +29.9% | +2.4% / +15.9% |
| Discord (pretty) | +10.3% / +20.8% | +11.3% / +21.5% | −2.6% / +1.0% | +10.9% / +29.3% | +15.4% / +23.9% | +1.1% / +12.8% |
| Github Events (min) | +20.0% / +21.7% | +15.3% / +23.6% | −9.3% / +0.7% | +13.9% / +23.4% | +15.5% / +21.7% | +9.2% / +13.3% |
| Github Events (pretty) | +18.4% / +25.0% | +7.4% / +15.3% | −8.2% / −5.0% | +18.3% / +27.4% | +13.6% / +21.1% | +4.7% / +2.3% |
| Google Maps (min) | +14.5% / +16.8% | +28.4% / +30.6% | +9.9% / +6.0% | +32.5% / +31.4% | +27.2% / +26.4% | +16.9% / +22.0% |
| Google Maps (pretty) | +21.6% / +21.3% | +26.3% / +29.2% | +4.4% / +2.9% | +29.1% / +34.5% | +24.2% / +27.0% | +11.8% / +15.6% |
| Instruments (min) | +17.7% / +10.7% | +28.5% / +34.0% | +16.0% / +17.7% | +24.1% / +31.5% | +23.3% / +30.0% | +4.0% / +5.0% |
| Instruments (pretty) | +14.2% / +24.9% | +27.3% / +30.3% | +9.9% / +11.1% | +27.5% / +32.0% | +16.1% / +20.5% | +1.7% / tie |
| Marine IK (min) | +122.0% / +149.2% | +18.5% / +20.0% | +22.2% / +24.1% | +42.8% / +55.4% | +20.8% / +24.9% | +25.4% / +27.5% |
| Marine IK (pretty) | +110.3% / +130.7% | +21.8% / +22.7% | +20.9% / +22.7% | +42.4% / +44.6% | +19.9% / +25.8% | +21.2% / +23.3% |
| Mesh (min) | +187.5% / +164.2% | +20.3% / +5.1% | +28.8% / +27.3% | +57.3% / +24.0% | +17.1% / +11.9% | +17.8% / +15.1% |
| Mesh (pretty) | +180.8% / +165.5% | +21.8% / +11.2% | +24.5% / +22.0% | +56.9% / +31.0% (n/c) | +12.5% / +7.2% | +15.5% / +10.6% |
| Semantic Scholar (min) | +11.8% / −34.3% | +20.5% / +19.1% | +6.7% / +8.3% | +11.3% / tie | +17.3% / +19.8% | +21.3% / +20.7% |
| Semantic Scholar (pretty) | +4.8% / +14.7% | +6.8% / +5.3% | −1.3% / −1.9% | +20.0% / +23.4% | +12.1% / +11.9% | −4.1% / tie |
| Twitter (min) | +27.2% / +33.6% | +16.2% / +23.6% | −0.5% / +1.9% | +22.8% / +34.8% | +15.1% / +24.3% | +5.0% / +10.3% |
| Twitter (pretty) | +19.8% / +30.2% | +7.8% / +19.7% | −4.9% / tie | +17.8% / +31.1% | +11.6% / +18.4% | +1.8% / +12.8% |
| Update Center (min) | +17.4% / +34.7% | +12.2% / +25.7% | +0.8% / +11.6% | +11.6% / +23.4% | +11.0% / +23.7% | +1.6% / +16.2% |
| Update Center (pretty) | +18.1% / +31.9% | tie / +6.2% | −6.4% / −0.8% | +11.6% / +31.4% | +2.5% / +14.0% | tie / +8.1% |

### 9.9 Small documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +71.4% / +106.4% | +121.3% / +122.3% | +88.9% / +100.7% | +60.3% / +89.9% | +70.7% / +91.5% | +61.4% / +73.8% |
| Apache Builds (pretty) | +66.5% / +102.3% | +113.4% / +123.9% | +83.5% / +93.0% | +52.5% / +78.7% | +67.1% / +80.3% | +61.0% / +72.6% |
| Canada (min) | +132.0% / +150.7% | +12.3% / +16.4% | +17.1% / +18.2% | +16.6% / +47.1% | +13.7% / +17.3% | +21.3% / +25.4% |
| Canada (pretty) | +137.7% / +147.8% | +10.1% / +28.2% | +16.8% / +20.2% | +33.2% / +40.3% | +11.9% / +9.3% | +22.3% / +23.4% |
| CitmCatalog (min) | +74.8% / +90.6% | +86.5% / +98.3% | +90.6% / +85.4% | +47.3% / +62.6% | +59.3% / +60.5% | +59.2% / +66.4% |
| CitmCatalog (pretty) | +73.3% / +79.4% | +75.1% / +79.5% | +81.0% / +79.1% | +38.4% / +56.4% | +50.5% / +55.0% | +56.1% / +57.1% |
| Discord (min) | +251.2% / +365.7% | +338.4% / +386.5% | +255.4% / +293.2% | +190.8% / +259.8% | +210.9% / +245.7% | +184.3% / +212.3% |
| Discord (pretty) | +225.0% / +327.3% | +312.5% / +326.2% | +226.9% / +256.3% | +187.2% / +241.7% | +193.1% / +222.4% | +184.4% / +208.8% |
| Github Events (min) | +39.0% / +34.1% | +44.2% / +41.4% | +17.5% / +17.9% | +23.4% / +41.0% | +34.8% / +41.1% | +22.1% / +26.6% |
| Github Events (pretty) | +19.4% / +20.4% | +27.0% / +26.3% | +10.2% / +9.3% | +14.5% / +16.9% | +25.0% / +27.5% | +16.6% / +19.4% |
| Google Maps (min) | +20.7% / +20.5% | +24.6% / +31.1% | +13.2% / +12.5% | +14.7% / +21.2% | +11.6% / +11.8% | +7.3% / +8.0% |
| Google Maps (pretty) | +18.5% / +17.7% | +19.1% / +20.3% | +10.9% / +9.4% | +14.6% / +17.4% | +10.1% / +10.5% | +2.0% / +1.6% |
| Instruments (min) | +172.2% / +190.3% | +179.0% / +188.2% | +149.1% / +156.1% | +149.4% / +158.9% | +172.6% / +179.2% | +150.9% / +156.9% |
| Instruments (pretty) | +176.2% / +189.7% | +158.6% / +153.7% | +124.1% / +125.4% | +148.3% / +144.3% | +154.0% / +156.3% | +139.9% / +138.1% |
| Marine IK (min) | +131.8% / +144.9% | +85.7% / +89.2% | +76.2% / +83.5% | +77.2% / +86.7% | +60.3% / +61.6% | +60.5% / +67.5% |
| Marine IK (pretty) | +133.0% / +147.2% | +76.1% / +82.2% | +72.6% / +76.9% | +75.1% / +82.5% | +51.5% / +57.1% | +54.6% / +59.0% |
| Mesh (min) | +183.1% / +172.0% | +66.9% / +68.3% | +63.6% / +76.0% | +86.2% / +52.9% | +49.6% / +46.4% | +48.8% / +47.8% |
| Mesh (pretty) | +168.8% / +166.0% | +59.8% / +57.8% | +50.0% / +63.2% | +79.4% / +52.5% | +38.6% / +42.2% | +36.8% / +36.6% |
| Semantic Scholar (min) | +111.0% / +115.4% | +83.8% / +101.3% | +47.7% / +48.6% | +73.7% / +82.3% | +79.3% / +92.7% | +66.4% / +72.4% |
| Semantic Scholar (pretty) | +99.4% / +116.9% | +72.7% / +83.8% | +28.7% / +39.7% | +68.9% / +79.9% | +69.8% / +77.5% | +47.6% / +56.2% |
| Twitter (min) | +167.1% / +176.5% | +124.8% / +130.4% | +77.3% / +77.7% | +109.5% / +121.1% | +110.1% / +118.7% | +76.2% / +90.3% |
| Twitter (pretty) | +154.7% / +170.2% | +113.1% / +116.4% | +71.8% / +75.3% | +106.4% / +111.1% | +91.7% / +101.5% | +82.3% / +81.9% |
| Update Center (min) | +87.1% / +112.8% | +73.0% / +87.9% | +43.1% / +56.7% | +44.7% / +68.2% | +50.9% / +57.1% | +39.0% / +52.5% |
| Update Center (pretty) | +75.7% / +93.4% | +43.0% / +67.5% | +37.3% / +49.6% | +49.4% / +69.0% | +33.9% / +42.5% | +44.7% / +45.2% |

### 9.10 Small documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +26.9% / +32.8% | +30.7% / +36.2% | +18.8% / +16.5% | +23.6% / +42.9% | +17.8% / +28.6% | +30.6% / +37.3% |
| Apache Builds (pretty) | +50.1% / +26.2% | +34.4% / +33.0% | +9.7% / +10.8% | +29.5% / +43.8% | +24.0% / +33.5% | +22.0% / +29.5% |
| Canada (min) | +25.4% / +33.4% | +31.0% / +29.6% | +18.8% / +3.9% | +36.7% / −13.2% | +21.3% / +29.0% | +19.4% / +24.1% |
| Canada (pretty) | +49.9% / +38.2% | +28.8% / +34.7% | +27.9% / +27.3% | +27.1% / +22.4% | +14.3% / +20.6% | +16.6% / +23.1% |
| CitmCatalog (min) | +31.7% / +32.7% | +27.0% / +33.1% | +24.0% / +29.3% | +18.0% / +13.0% | +17.9% / +30.8% | +18.2% / +14.9% |
| CitmCatalog (pretty) | +24.8% / +40.9% | +24.4% / +32.0% | +15.3% / +21.0% | +104.7% / +9.2% | +17.6% / +27.0% | +19.7% / +21.5% |
| Discord (min) | +25.3% / +31.1% | +20.0% / +27.2% | +9.1% / +14.0% | +19.2% / +41.6% | +9.2% / +16.6% | +6.9% / +6.6% |
| Discord (pretty) | +23.4% / +35.0% | +28.4% / +27.4% | +8.3% / +9.2% | +16.2% / +23.1% | +14.4% / +22.6% | +5.2% / +5.3% |
| Github Events (min) | +28.5% / +37.5% | +24.2% / +14.5% | +11.2% / +11.1% | +24.6% / +29.3% | +13.7% / +26.4% | +21.1% / +29.1% |
| Github Events (pretty) | +32.8% / +38.3% (n/c) | +29.2% / +26.1% | +15.1% / +13.7% | +25.4% / +34.9% | +20.2% / +27.8% | +18.7% / +22.7% |
| Google Maps (min) | +14.9% / +22.4% | +15.6% / +12.2% | +9.3% / +7.7% | +11.1% / +24.9% | +10.7% / +10.2% | +10.0% / +13.1% |
| Google Maps (pretty) | +29.3% / +36.1% | +28.7% / +33.9% | +1.8% / +1.8% | +21.8% / +19.4% | +15.4% / +17.2% | +5.9% / +5.0% |
| Instruments (min) | +37.4% / +60.1% | +39.1% / +36.0% | +8.6% / +12.7% | +32.0% / +52.9% | +13.5% / +17.1% | +12.3% / +10.8% |
| Instruments (pretty) | +32.5% / +44.5% | +27.8% / +31.1% | +10.0% / +10.4% | +23.2% / +25.0% | +14.2% / +17.6% | +6.7% / +7.7% |
| Marine IK (min) | +33.8% / +40.5% | +16.4% / +17.8% | +25.1% / +27.8% | +11.4% / +24.5% | +14.8% / +17.8% | +16.6% / +17.9% |
| Marine IK (pretty) | +31.4% / +30.1% | +21.3% / +20.9% | +32.7% / +32.2% | +18.3% / +13.1% | +19.9% / +19.0% | +13.9% / +14.2% |
| Mesh (min) | +192.8% / +54.6% | +42.1% / +28.0% | +30.7% / +20.2% | +104.1% / +12.3% | +18.5% / +2.5% | +29.9% / +8.7% |
| Mesh (pretty) | +163.8% / +42.1% | +42.5% / +24.1% | +30.7% / +24.6% | +115.3% / +27.3% | +15.1% / +6.1% | +24.1% / +8.0% |
| Semantic Scholar (min) | +37.6% / +46.2% | +28.3% / +29.7% | +14.1% / +15.2% | +8.5% / −46.0% | +14.1% / +20.8% | +3.4% / +10.3% |
| Semantic Scholar (pretty) | +27.8% / +44.2% | +11.4% / +15.1% | +8.9% / +10.5% | +14.9% / +14.7% | +5.1% / +10.8% | tie / tie |
| Twitter (min) | +43.4% / +44.4% | +14.7% / +21.1% | +10.7% / +8.5% | +9.3% / +10.7% | +4.6% / +9.8% | tie / +4.7% |
| Twitter (pretty) | +34.7% / +37.0% | +16.6% / +17.6% | +5.9% / +11.4% | tie / +3.8% | +6.5% / +6.6% | −4.7% / tie |
| Update Center (min) | +53.9% / +52.8% | +31.1% / +30.0% | +20.3% / +23.0% | +28.4% / +27.0% | +21.0% / +24.6% | +28.1% / +32.5% |
| Update Center (pretty) | +48.8% / +55.4% | +26.7% / +25.0% | +16.8% / +16.3% | +21.2% / +24.7% | +16.0% / +14.3% | +11.6% / +16.3% |

### 9.11 Small documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +19.2% / +17.4% | +10.4% / +19.2% | +8.4% / +2.7% | +22.7% / +29.3% | +11.9% / +13.7% | +21.1% / +12.4% |
| Apache Builds (pretty) | +16.2% / +19.7% | +9.7% / +19.3% | +3.5% / +4.1% | +16.9% / +24.8% | +9.8% / +11.4% | +14.7% / +14.7% |
| Canada (min) | +34.0% / +36.4% | +21.7% / +24.1% | +7.1% / +5.8% | +6.3% / +9.3% | +22.5% / +23.3% | +10.1% / +11.4% |
| Canada (pretty) | +25.8% / +30.6% | +20.7% / +25.6% | +16.0% / +13.7% | +6.2% / +5.4% | +10.9% / +10.9% | +12.8% / +13.7% |
| CitmCatalog (min) | +47.3% / +56.9% | +24.7% / +16.4% | +13.7% / +12.4% | +24.8% / +23.0% | +4.3% / +9.7% | +12.3% / +17.5% |
| CitmCatalog (pretty) | +56.7% / +59.3% | +12.6% / +10.6% | +9.9% / +9.4% | +28.4% / +19.9% | +9.0% / +5.1% | +6.6% / +9.2% |
| Discord (min) | +65.6% / +104.2% | +66.0% / +87.9% | +51.7% / +44.1% | +43.4% / +59.7% | +48.2% / +57.0% | +29.1% / +32.3% |
| Discord (pretty) | +58.6% / +87.8% | +60.8% / +72.4% | +45.1% / +40.7% | +42.9% / +37.1% | +42.4% / +52.8% | +22.8% / +27.6% |
| Github Events (min) | +63.6% / +84.5% | +43.6% / +55.5% | +29.5% / +39.9% | +40.8% / +43.5% | +27.6% / +35.7% | +31.9% / +40.1% |
| Github Events (pretty) | +57.6% / +68.9% | +46.8% / +43.5% | +36.4% / +41.1% | +37.9% / +48.7% | +23.6% / +36.2% | +18.2% / +20.5% |
| Google Maps (min) | +14.6% / +12.2% | +10.7% / +9.1% | +5.7% / +8.0% | +2.9% / +7.7% | +4.3% / +4.0% | +2.8% / +3.0% |
| Google Maps (pretty) | +17.7% / +23.1% | +12.0% / +15.1% | +5.3% / +4.6% | +5.8% / +5.7% | +4.1% / +4.7% | −2.0% / −2.2% |
| Instruments (min) | +81.5% / +84.3% | +63.1% / +54.7% | +41.5% / +45.9% | +27.9% / +31.3% | +34.0% / +38.6% | +31.3% / +33.2% |
| Instruments (pretty) | +87.5% / +86.7% | +46.5% / +51.2% | +34.3% / +36.8% | +23.2% / +23.2% | +32.7% / +34.1% | +17.1% / +15.4% |
| Marine IK (min) | +53.8% / +57.7% | +64.3% / +61.1% | +53.7% / +59.2% | +63.1% / +72.9% | +22.4% / +24.8% | +35.6% / +37.6% |
| Marine IK (pretty) | +51.6% / +43.5% | +59.4% / +39.1% | +56.2% / +52.2% | +73.8% / +72.7% | +27.8% / +29.4% | +28.2% / +31.7% |
| Mesh (min) | +158.5% / +49.9% | +31.4% / +24.1% | +32.9% / +18.2% | +104.8% / +22.1% | +14.3% / +1.1% | +21.5% / +10.1% |
| Mesh (pretty) | +181.1% / −12.9% | +32.3% / +14.5% | +27.2% / +16.2% | +106.6% / +19.6% | +10.6% / −1.6% | +16.2% / tie |
| Semantic Scholar (min) | +92.3% / +117.1% | +65.3% / +57.9% | +26.8% / +23.9% | +31.4% / +51.0% | +28.4% / +33.0% | +14.2% / +15.1% |
| Semantic Scholar (pretty) | +86.7% / +98.5% | +46.9% / +39.8% | +19.4% / +22.0% | +29.8% / +33.3% | +18.1% / +19.3% | +10.0% / +10.7% |
| Twitter (min) | +60.3% / +60.4% | +34.4% / +32.1% | +12.4% / +11.1% | +17.2% / +18.6% | +10.8% / +18.5% | +6.9% / +16.9% |
| Twitter (pretty) | +43.5% / +47.5% | +26.7% / +34.7% | +11.6% / +10.3% | +17.4% / +8.8% | +10.6% / +13.8% | tie / +8.5% |
| Update Center (min) | +68.2% / +71.9% | +24.7% / +31.6% | +21.4% / +23.4% | +19.8% / +25.1% | +17.5% / +21.1% | +16.9% / +12.1% |
| Update Center (pretty) | +57.2% / +58.6% | +22.8% / +20.6% | +12.6% / +18.2% | +21.8% / +21.4% | +15.1% / +17.6% | +17.1% / +11.0% |

### 9.12 Streams

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-1-1 | 11-3-0 | 14-0-0 | 29-4-1 |
| AMD Linux / Clang | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| AMD Linux / GCC | 6-0-0 | 10-2-2 | 13-0-1 | 29-2-3 |
| Intel Windows / MSVC | 4-1-1 | 14-0-0 | 14-0-0 | 32-1-1 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 13-1-0 | 33-1-0 |
| **All** | **29-3-4** | **77-5-2** | **82-1-1** | **188-9-7** |

**Amazon Cellphones and Stream Formats:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | tie | +16.7% | +21.7% | −1.9% | +17.4% | +35.6% |
| Large Amazon Cellphones (NDJSON) | −8.9% | +5.9% | +7.5% | +1.3% | +18.9% | +40.2% |
| Stream Formats Small (NDJSON) | +6.0% | tie | +9.7% | +24.5% | +9.1% | +6.8% |
| Stream Formats Small (comma) | +54.7% (n/c) | +75.5% | +93.1% | +103.9% (n/c) | +120.1% | +115.5% |
| Stream Formats Large (NDJSON) | +13.3% | −2.2% | +22.6% | tie | −2.9% | +5.7% |
| Stream Formats Large (comma) | +25.9% | +7.0% | +31.3% | +6.6% | +5.7% | +13.4% |

**Corpus record streams, in order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +8.8% | +22.3% | +7.2% | +31.6% | +34.6% | +21.4% |
| Apache Builds (comma) | +12.0% (n/c) | +24.6% | +17.3% | +42.4% (n/c) | +46.5% | +40.5% |
| CitmCatalog (NDJSON) | tie (n/c) | +5.0% | +9.2% | +19.1% | +8.1% | +12.6% |
| CitmCatalog (comma) | +3.4% (n/c) | +20.8% | +31.2% | +26.4% | +28.3% | +36.9% |
| Google Maps (NDJSON) | +21.8% (n/c) | +22.4% | tie | +35.3% (n/c) | +22.0% | +17.4% |
| Google Maps (comma) | +20.2% (n/c) | +25.5% | +12.9% | +41.7% | +31.7% | +33.3% |
| Instruments (NDJSON) | +26.6% | +49.5% | +14.3% | +43.3% (n/c) | +35.2% | +12.0% |
| Instruments (comma) | +37.0% | +59.9% | +42.5% | +60.1% | +53.1% | +54.6% |
| Semantic Scholar (NDJSON) | tie (n/c) | +5.1% | −1.3% | +16.0% | +7.0% | +6.6% |
| Semantic Scholar (comma) | +6.9% (n/c) | +12.9% (n/c) | +8.5% | +23.5% | +15.6% | +16.4% |
| Twitter (NDJSON) | +16.8% (n/c) | +12.6% | −3.0% | +27.8% | +13.0% | +6.1% |
| Twitter (comma) | +21.8% | +18.3% | +21.9% | +33.2% | +33.7% | +33.5% |
| Update Center (NDJSON) | tie (n/c) | +9.5% | tie | +26.6% (n/c) | +11.7% | +3.9% |
| Update Center (comma) | +17.4% (n/c) | +17.2% | +11.8% | +29.1% | +22.7% | +21.0% |

**Corpus record streams, keys in reverse order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +9.9% | +17.6% | +3.0% | +19.3% | +22.4% | +13.3% |
| Apache Builds (comma) | +31.3% | +38.6% | +18.7% | +30.9% (n/c) | +40.9% | +32.3% |
| CitmCatalog (NDJSON) | +47.1% (n/c) | +30.1% (n/c) | +47.7% | +36.4% | +23.1% | +29.3% |
| CitmCatalog (comma) | +43.7% (n/c) | +50.2% | +74.6% | +41.4% | +44.3% | +57.6% |
| Google Maps (NDJSON) | +3.3% | +25.9% | −2.8% | +15.3% (n/c) | +6.2% | tie |
| Google Maps (comma) | +11.5% (n/c) | +15.8% (n/c) | +7.0% | +17.4% (n/c) | +12.3% | +11.6% |
| Instruments (NDJSON) | +84.9% (n/c) | +50.0% | +10.8% | +57.1% | +35.3% | +16.4% |
| Instruments (comma) | +93.5% | +78.0% (n/c) | +38.6% | +77.0% | +61.3% | +49.7% |
| Semantic Scholar (NDJSON) | +82.5% (n/c) | +80.7% | +56.9% | +82.5% (n/c) | +83.1% | +76.2% |
| Semantic Scholar (comma) | +79.3% (n/c) | +92.5% | +68.9% | +86.0% (n/c) | +100.4% | +85.8% |
| Twitter (NDJSON) | +173.6% (n/c) | +145.6% | +106.1% | +165.4% | +130.3% | +120.4% |
| Twitter (comma) | +199.3% | +156.8% | +119.6% | +158.8% | +140.2% | +135.2% |
| Update Center (NDJSON) | +92.6% (n/c) | +100.1% | +71.0% | +78.4% (n/c) | +87.0% | +80.5% |
| Update Center (comma) | +96.7% | +106.4% | +88.9% | +96.7% (n/c) | +99.8% | +94.4% |

## 10. Limitations

- **Tuning:** the cutoffs in §5 were tuned on these same documents, and *T* is the only one that we swept, on an earlier version of the design. It was not swept on MSVC.
- **Threads:** simdjson can run stage 1 for the next batch of a stream on a second thread, and Jsonifier can't.
- **Missing keys:** in an object with more than 16 keys, looking for a key that doesn't exist can scan the whole object a second time, to check for escaped keys.

## 11. Conclusion

If you want maximum performance on select documents and know that you are going to parse in forward order, use simdjson. 9 of the 18 tests that Jsonifier loses in §7 are read in forward order, though it still wins 925 of the 960 forward-order tests there. If you are unsure about which one you should use, based on our presented results, profile the code you plan to run on the hardware you plan to run it on.

Across all eleven builds, Jsonifier wins 4,177 of 4,290 single-document tests, and 1,053 of the 1,056 that read a whole document with its keys in reverse.

## 12. Dedication

This paper is dedicated to the author's Little Buddy.

## References

1. simdjson. https://github.com/simdjson/simdjson
2. Nihilai Collective Corp. "Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier." Nihilai Collective Corp, 2026.
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
