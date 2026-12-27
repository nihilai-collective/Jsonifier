# Schema-Free, On Demand: Generic JSON Parsing in Jsonifier

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, November 2026*  

---

## Abstract

Jsonifier's two earlier papers were about parsing JSON into known types. If the parser knows the shape of the document at compile time, it can read in a single pass and skip building a structural tape. This paper covers the opposite case: **schema-free parsing**, where the caller walks a document of unknown shape and reads only the values it wants. That is the workload simdjson's On Demand API was built for, and the one where a structural index is actually worth building.

`jsonifier::generic` is a lazy, tape-driven parser. Its API is shaped like simdjson On Demand, but it relaxes one restriction: a value can be read more than once. This paper describes the design choices that let it match or beat On Demand on its own ground:

- a stage-1 reader that writes a lone scalar or string straight to the tape and classifies a short final remainder with narrower registers;
- a forward cursor that assumes reads happen in document order;
- zero-copy string extraction;
- a SIMD field index that is only built for objects that are actually being read out of order.

The benchmark suite reads every document four ways: every field in order, every field with each object's keys in reverse, a sparse subset of fields in order, and that subset in reverse. Each document is read both at full size and as a small (≤5 KiB) copy, and every single-document test runs twice: once filling freshly allocated output objects on every iteration, and once reusing the same cleared output objects, whose buffers keep their capacity. Across five platform/compiler builds, Jsonifier won 1,607 of 1,650 single-document results against simdjson On Demand, tied 9 and lost 34. On reverse-order reads it won 398 of 400. On Windows/MSVC it won 328 of 330 single-document results and lost 2.

The same parser also reads streams of many documents, such as NDJSON or comma-separated records, through `iterateMany`, the counterpart of simdjson's `iterate_many` (§8). Across five platform/compiler builds, on 30 streaming tests, Jsonifier won 149 of 150 results and tied 1, and it won all 120 corpus record-stream results.

The whole suite was also run on three AVX-512 builds on an AMD EPYC 9V45, against simdjson's own AVX-512 kernel (§9). There Jsonifier won 945 of 990 single-document results, tied 7 and lost 38, won all 240 reverse-order results, and won 81 of 90 streaming results.

---

## 1. Background: why On Demand is hard to beat

simdjson's On Demand API [1] does not build a DOM. Stage 1 produces a tape of structural positions, and stage 2 is a cursor over that tape driven by the caller. A value that is never requested is skipped over by structural depth, without being parsed. Reading in document order costs roughly one pass over the tape.

The price is a strictly forward-only API. Each value can be consumed once, and reading an object's fields out of order means rescanning the object for every key.

## 2. Design goals

1. **Keep On Demand's shape.** Existing On Demand code should port to `jsonifier::generic` [4] mostly mechanically.
2. **Allow values to be read again.** A value handle remembers where it sits on the tape and can re-seek to it, instead of being invalidated.
3. **Make in-order reads free.** The common case must cost no more than a cursor increment and a key compare.
4. **Keep out-of-order reads close to in-order speed.** Their cost should stay close to linear in the size of the object, no matter what order the caller reads keys in.

## 3. Architecture

### 3.1 The tape

Stage 1 is Jsonifier's existing structural indexer (see *Two Stages, On Demand* [2], §4, and *Batched Drain, Fused Scan* [3]). It writes one `uint32_t` offset per structural character, and appends a sentinel entry `tape[count] = length`. Because of the sentinel, stage 2 never has to bounds-check the end of the tape on its hot paths.

Two short paths keep small inputs from paying for the full-width machinery. A document that is a single scalar or string with only whitespace around it is recognized by a byte-class scan (`tryResetLoneValue`) and gets a one-entry tape with no vector work. Every other input runs the full reader, which scans in batches of up to `simdBytesPerStep` bytes, halves the batch as the input runs out, and classifies a final remainder of at most 32 bytes with 16- or 32-byte registers instead of a padded 64-byte block (*Batched Drain, Fused Scan* [3], §5 and §8.1). The 5 KiB *Small* documents of §6 therefore run the same reader as the full-size ones, with only their last partial block narrowed.

### 3.2 A shared forward cursor

`document_state` holds one cursor into the tape and one depth counter. Every object, array and value handle refers to that shared state; a handle does not own its own iterator.

When a handle is used, it *settles* first:

- If the shared state is deeper than the handle, the state finishes the open containers up to the handle's depth.
- If the depth still doesn't match, the handle rewinds the cursor to its own opening position.

In-order reads never trigger either branch. Out-of-order reads pay only for the distance they actually move. On the hot paths, the cursor and depth are copied into locals, advanced there, and written back to the shared state once, so the compiler can keep them in registers.

### 3.3 Lazy errors

Accessors return `[[nodiscard]] parse_statuses` and write their result to an out-parameter; they don't wrap results in a `result<T>`. A structural error is stored in the handle and passed along to every handle derived from it. `document::atEnd()` checks that the whole document was consumed. Errors therefore cost one well-predicted branch per access.

### 3.4 Finding fields

`findFieldUnordered(key)` runs in three tiers:

1. **The expected field.** In-order reads almost always find the requested key right at the cursor, possibly after skipping one comma. This tier needs one tape read and one key compare.
2. **Scan and wrap.** If the key isn't at the cursor, scan forward to the end of the object, then wrap around to the start of the object and scan up to where the cursor began.
3. **Escape-aware retry.** Only if both scans miss, rescan the object comparing keys with escape sequences decoded. Escaped keys are rare, so the common path never pays for decoding.

Objects with at most 16 keys replace tier 2 with a recorded key trail, and larger objects replace it with a probe of the field index once they have shown that they are being read out of order (§5). `findField(key)` is the ordered counterpart, matching simdjson's `find_field`: it scans forward only, never wraps and records nothing, and it falls back only to the escape-aware retry.

### 3.5 Build-time CPU selection

Jsonifier compiles exactly one instruction-set tier per build, chosen when CMake configures the project, either by running a detector on the build machine or from `JSONIFIER_CPU_INSTRUCTIONS`, and capped with `JSONIFIER_SIMD_TIER`. Every call is then a direct, inlinable call into code built for that ISA, with no CPUID read and no per-call check. The reason is inlining: per-function target attributes do not reach force-inlined callables passed into standard-library templates such as `resize_and_overwrite`, so GCC and Clang reject multi-tier builds of that code. The cost is that a binary for mixed hardware is configured for the lowest tier it must support. simdjson instead dispatches its core and DOM API through virtual functions per ISA, while its On Demand front end is mostly fixed at compile time.

`jsonifier::generic` is compiled for the same tier as the rest of the library, so its stage 1 is the build's AVX-512, AVX2, AVX, NEON or SVE2 kernel, with no change to the calling code.

## 4. Zero-copy strings

`getString(std::string_view&)` returns a view straight into the input buffer whenever the string contains no escapes. It finds where the string ends with SIMD stop masks (a mask marking where a quote, backslash or control character appears):

- The first register is handled outside the loop ("peeled"), so short strings never enter the loop at all.
- The leftover bytes at the end are handled by a lookup table instead of a byte-by-byte loop.

Non-ASCII bytes go through UTF-8 validation on the view path. The `std::string` getter is split differently: pure-ASCII strings take the fast path, and everything else goes through the one-pass unescape-and-copy scanner, which validates UTF-8 with a SIMD validator in that same pass. Non-ASCII strings are therefore validated on both getters; the copying getter just does it while it copies instead of in a separate scan.

Strings that do contain escapes are decoded into an arena. Each string's tape offset maps to a fixed slot in the arena, so decoding the same value twice yields the same view. Earlier designs let the arena wrap around, which could overwrite views the caller still held; the fixed slots remove that failure.

**A GCC pitfall.** With `-funroll-loops`, GCC unrolls an un-peeled SIMD scan loop into a long prologue that runs even for short strings, which are most of the strings in the suite. The fix is to peel the first iteration by hand and use the table-driven tail described above.

## 5. The field index: making out-of-order reads cheap

Reading in reverse order is the worst case for tier 2 in §3.4. Each lookup scans past every key that comes after the target, so reading all *n* keys of an object in reverse costs O(n²).

### 5.1 The map

`field_index_map` is an insert-only, SwissTable-style hash map built specifically for this job:

- **Control bytes** come in 16-byte groups. An empty slot holds `-128`. An occupied slot holds `H2 = hash & 0x7F`, so every occupied control byte is non-negative.
- **Each entry** stores `{hash, object tape index, key tape index}`. It doesn't copy the key text; the key is compared against the tape directly.
- **The hash** mixes the key bytes with the object's tape index. The same key name in two different objects therefore hashes to different entries, and one map can serve the whole document. Short keys go through a single `mix64` mixing step; keys longer than 16 bytes are hashed a block at a time, murmur-style.
- **Probing** compares a whole control group against `H2` in one step, through the library's own SIMD wrappers (`gatherValuesU`, `opCmpEqRaw`, `opBitMaskRaw`), which lower to:
  - x86: `_mm_cmpeq_epi8` + `_mm_movemask_epi8`, one bit per slot;
  - NEON: `vceqq_u8` + a `vshrn`-narrowed nibble mask, four bits per slot, since NEON has no movemask instruction;
  - SVE2 (128-bit vectors): `svcmpeq_u8`, packed into the same four-bits-per-slot nibble mask;
  - any other target: the library's scalar SIMD emulation.
- **Reset** between documents clears the control bytes with `memset`, and only if the map was actually used for the previous document.

### 5.2 The lesson: whole-document indexing lost

The first version recorded every key the scanner skipped past, in every object. On Marine IK Reverse that made the parser **2.1–2.4x slower** than having no index at all, because Marine IK consists mostly of small objects with 3–6 fields each. For objects that small, re-scanning a few keys is cheaper than hashing, inserting and probing them.

### 5.3 Waiting until an object earns an index

The first fix was a counter on each object handle:

- The handle counts how many keys it has scanned past.
- Until that count reaches a threshold *T*, lookups use the plain scan-and-wrap path.
- After that, later scans record every key they pass into the map, and later lookups probe the map first.

Small objects never touch the map; large objects get O(1) lookups after one pass over their keys. The first A/B of that counter, run with *T* = 16:

| Test | Compiler | No index | Whole-doc index | Index after 16 skipped keys | vs simdjson |
|---|---|---|---|---|---|
| Marine IK Reverse (min) | GCC 16 | 7.49 ms | 17.1 ms | 6.24 ms | +79% |
| Marine IK Reverse (pretty) | GCC 16 | 8.77 ms | 18.0 ms | 7.42 ms | +61% |
| Marine IK Reverse (min) | Clang 24 | 8.03 ms | 19.2 ms | 6.48 ms | +42% |
| Marine IK Reverse (pretty) | Clang 24 | 8.86 ms | 20.0 ms | 7.25 ms | +40% |

*The "no index" and "index after 16 skipped keys" columns come from one A/B run and the "whole-doc index" column from another; each value is the median of 3 rounds, built with the CI flags. The "vs simdjson" column compares the "index after 16 skipped keys" build against simdjson in that same run.*

### 5.4 Choosing the threshold: a parameter sweep

*T* trades two costs. Set too high, objects with many fields rescan for longer before the map activates. Set too low, medium-sized objects pay for recording scans (hashing and inserting every key they pass) that a short rescan would have beaten. We swept *T* ∈ {2, 4, 8, 16} on four builds, running the full suite at each value, with the counter-only trigger above. The table shows Jsonifier's reverse-order margin over simdjson on the two tests that are sensitive to the threshold:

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

Two failure modes repeat across builds:

- **At *T* = 2, Random Reverse loses on all four builds** where it converged. Random's objects are mid-sized, so almost every one crosses the threshold and pays for recording scans it didn't need.
- **At *T* = 4, Marine IK Reverse loses on two of the three builds** where it converged, for the same reason. On the third, Linux/GCC, it still wins, but its margin falls from +82% at *T* = 8 to +11%.

*T* = 8 is the lowest value with no reverse-order loss among the converged results in this table. Two gaps limit that claim: macOS/Clang's Random Reverse did not converge at *T* = 8, and the table has no macOS/GCC Marine IK row, so neither is shown loss-free there. It also matched or beat *T* = 16 on most reverse tests: on Linux/Clang it lifted CitmCatalog Reverse from +85% to +106% and Discord Reverse from +307% to +365%, and in the sweep runs it turned Linux/Clang's in-order record from 21-0-2 into 22-1-0. (The sweep runs are separate from the runs reported in §7.)

The threshold is therefore chosen per OS/compiler, the same way Jsonifier chooses its stage-1 step geometry:

| Build | *T* | Basis |
|---|---|---|
| Linux / GCC | 8 | swept |
| Linux / Clang | 8 | swept |
| macOS / GCC | 8 | swept |
| macOS / Clang | 16 | swept; neither 8 nor 16 lost a converged reverse result, but each left a sensitive test unconverged and 16 tied Random, so the sweep could not separate them |
| Windows / MSVC | 8 | not swept; uses the value that won on the other builds |

On macOS/Clang, 16 kept larger margins on the documents whose objects have many fields (Twitter, Discord), while 8 won on Random, Google Maps and Instruments. Neither produced a converged reverse loss, but at *T* = 16 Marine IK did not converge and Random tied, and at *T* = 8 Random did not converge, so the choice rests on the many-field documents rather than on a clean sweep.

### 5.5 Requiring evidence of out-of-order access

A skipped-key count cannot tell a large object read out of order from a large object read sparsely in order. A sparse reader that asks for three fields of a 30-field object skips most of its keys on the way, so the count crosses *T* even though every lookup is found ahead of the cursor. Recording keys during those skips costs a hash and an insert per key for an index that no lookup needs.

The trigger in the measured code (§6) therefore asks for two kinds of evidence, both kept per object handle:

- **Size:** the skipped-key count has reached *T*, chosen per build as in §5.4. When the threshold was introduced this was the gate that kept small objects such as Marine IK's off the map; in the measured code the key trail of §5.6 does that first, and *T* only applies to objects that have overflowed the trail.
- **Out-of-order access:** at least two lookups on this object have missed the expected field, scanned to the end of the object, and wrapped around to its start. A wrap is the event that only out-of-order reads produce. One wrap is not enough: a sparse reverse read of three fields often wraps once on its last lookup, whose key is first in the object, and an index built then would serve no further lookup.

Until both hold, lookups use scan-and-wrap and record nothing, so skips never pay for hashing. Once both hold, the next lookup that misses the expected field builds the object's index in one dedicated pass over the whole object, recording every key, and then probes it. Every later out-of-order lookup on that object is a single probe; a key the map does not hold falls through to the escape-aware retry of §3.4.

### 5.6 Small objects: a key trail and a direction score

The field index only pays for large objects, so without further help smaller objects would still be rescanned on every out-of-order lookup. Two cheaper mechanisms cover them:

- **A key trail per object.** The first lookup on an object scans forward from the cursor as in §3.4. When that scan misses, the object starts a trail instead of wrapping around: it walks its keys from the start, records each key's tape offset in a 16-entry buffer held in the handle, and compares as it goes. Later lookups compare against the recorded offsets first, without skipping any values, and extend the trail only when the key has not been seen yet. An object with more than 16 keys overflows the trail and falls back to scan-and-wrap and the field index above; the trail also handles escaped keys by decoding only the recorded keys that contain an escape.
- **A direction score per document.** The document keeps one saturating counter from 0 to 8. A lookup that lands before the point where it resumed adds one, and one that lands ahead of it subtracts one. At 4 or more, a resumed lookup searches the part of the object before the cursor first and only then scans forward, so a reader that consistently asks for keys in reverse no longer pays a failed forward scan per lookup. Reads in document order keep the score at 0 and never take this path.

The trail and the field index therefore split objects by size rather than overlap. An object with at most 16 keys stays on its trail: it never wraps, so it never counts toward the two-wrap gate of §5.5 and never reaches the index, whatever *T* is. Only an object that overflows the trail falls back to scan-and-wrap, and only then do its wraps and skipped keys count toward the gate. In the measured code the index thus serves only objects with more than 16 keys, and *T* acts as a floor within that group. The §5.4 sweep ran before the trail existed, which is when *T* = 8 could still index objects of 9 to 16 keys.

## 6. Methodology

- **Harness:** Json-Performance [5], branch `generic-parsing-main`, using the adaptive-sampling benchmark stage.
- **Tests:** 5 POD tests, plus 10 documents (Apache Builds, Canada, CitmCatalog, Discord, Github Events, Google Maps, Instruments, Marine IK, Random and Twitter) each run in minified and prettified form under four access patterns, at two sizes. Every test runs twice (see *Allocation* below), which gives 170 single-document results per build at full size and another 160 for the small documents.
  - **In order:** every field, keys requested in document order.
  - **Reverse:** every field, with every object's keys requested in reverse document order.
  - **Sparse:** a few fields from each record of the document's main arrays (for example a status's text, retweet count and user screen name in Twitter, or each performance's id, start and venue code in CitmCatalog); every other value is skipped by each library.
  - **Sparse reverse:** the same subset, requested in reverse document order.
- **Document sizes:** the full-size tests read the corpus documents as they are (from 11.8 KB for Google Maps up to 2.1 MB for Canada, minified). The *Small* tests read a truncated copy of each document: every array, and every object keyed by numbers, is cut to the same number of elements, and that number is the largest one that keeps the minified document at or under 5 KiB. The prettified small documents are the same values printed with indentation. Small documents put more weight on per-document setup, stage 1's fixed costs and the first lookups into each object, and less on steady-state throughput.
- **Allocation: fresh and reused.** Every single-document test runs twice for both libraries. In the **fresh** run, each iteration fills a newly constructed output struct, so every string, vector and nested object it holds is allocated again on every parse. In the **reused** run (`(Reused)` in the harness), one output struct lives across iterations and is cleared before each one, so its strings and vectors keep their capacity and the parse writes into buffers that are already allocated. In both runs each library keeps one parser for the whole test, so its tape, string buffer and other internal buffers are reused, as a long-running application would reuse them. The streaming tests (§8) run fresh only.
- **Readers:** the reverse and sparse readers are hand-written mirrors of the in-order readers. Both libraries fill the same structs through the same field-by-field traversal. The in-order and sparse readers use each library's ordered lookup (`findField`, `find_field`), and the reverse and sparse-reverse readers use its unordered lookup (`findFieldUnordered`, `find_field_unordered`).
- **Correctness:** on the measured commits, the stage-1 structural tape Jsonifier builds for each of the 25 full-size single-document inputs, including Apache Builds and Github Events, was compared position by position with simdjson's, read directly from upstream simdjson's internal stage-1 parser after `stage1()`, with no fork or patch. All 2,634,960 positions match on each of the 5 builds (`correctness-validation-main`), and on the 3 AVX-512 builds as well (`correctness-validation-avx512-main`), all at Jsonifier `e7d0d31` and simdjson `6584ccc`, the benchmarked commits, on November 30, 2026. The tape checks ran on cloud-hosted CI runners, not on the benchmark hosts: their Linux builds report cloud kernels (`7.0.0-1020-azure`, and `7.0.0-1018-aws` for the AVX-512 Linux/GCC check), the harness does not record their CPU model, and of their compilers only Linux/GCC differs from the benchmark builds' (GCC 16.0.1, against 16.2.1 below); MSVC 19.52, Clang 24.0 and the macOS GCC 16.2.0 and Clang 23.1.6 are the same. The AVX-512 builds could not run on the Core i9-14900KF, which has no AVX-512; their benchmarks ran on separate cloud hosts, described in §9. The benchmark runs of §7 and §8 did not use those runners: their Linux builds ran on the 14900KF under `7.0.0-44-generic`, the "Linux 7.0.0" of the build table below.
- **Convergence:** a result counts only if its retained epoch meets the RSE and mean-shift limits; non-converged results stay in the tallies and are marked (n/c) in the tables. 20 of the 1,650 single-document results and 8 of the 150 streaming results did not converge (see §10). The x86 builds used RSE < 5% and shift < 2.5%. The NEON builds ran on virtualized Apple M2 Pro hosts and used RSE < 10% and shift < 5%.
- **Integer parsing:** on every build except Windows/MSVC, Jsonifier reads integers with a SWAR parser ported from void-numerics, which consumes digits in 8-, 4-, 2- and 1-byte chunks instead of one at a time. The MSVC build uses an unrolled, bounds-checked digit parser instead. On the same CPU, Jsonifier reads Int64 (fresh) at 578.5 MiB/s under MSVC against 648.1 MiB/s under Linux/Clang, and Uint64 at 521.0 against 621.5 MiB/s; simdjson reads Int64 at 332.6 against 375.4 MiB/s and Uint64 at 289.3 against 350.0 MiB/s.
- **Builds:**

| Build | Stage-1 kernel | Converged, full size | Converged, small | Converged, total |
|---|---|---|---|---|
| Windows 10.0.26200 / MSVC 19.52 | AVX2 | 168 / 170 | 160 / 160 | 328 / 330 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 169 / 170 | 160 / 160 | 329 / 330 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 170 / 170 | 160 / 160 | 330 / 330 |
| macOS 25.6 (M2 Pro, virtual) / GCC 16.2.0 | NEON | 165 / 170 | 159 / 160 | 324 / 330 |
| macOS 25.6 (M2 Pro, virtual) / Clang 23.1.6 | NEON | 163 / 170 | 156 / 160 | 319 / 330 |

Every build ran BenchmarkSuite `23af44c` and simdjson `6584ccc`; four builds ran Jsonifier `e7d0d31`, and Windows/MSVC ran `b2e57bf`, which differs from it only in the serializer (`serialize_impl.hpp`), so the parsing code is the same. Each build compiles one stage-1 tier, chosen at configure time (§3.5), and the table lists the kernel each build ran. The x86 builds ran on an Intel Core i9-14900KF. The five builds ran on November 30, 2026, and the results were published to `generic-parsing-main`.

## 7. Results

The percentages below are Jsonifier's throughput relative to simdjson On Demand. "tie" means Welch's t-test could not separate the two; "(n/c)" marks a value that did not converge, and it stays in the tallies. In the per-test tables, each cell gives the **fresh** result first and the **reused** result second.

### 7.1 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 19-0-1 | 20-0-0 | 164-0-1 |
| Linux / Clang | 4-0-1 | 20-0-0 | 20-0-0 | 18-0-2 | 18-0-2 | 19-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 159-0-6 |
| Linux / GCC | 4-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 164-0-1 |
| macOS / GCC | 5-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 19-1-0 | 18-1-1 | 20-0-0 | 18-1-1 | 19-1-0 | 159-4-2 |
| macOS / Clang | 5-0-0 | 20-0-0 | 19-1-0 | 18-1-1 | 19-0-1 | 18-1-1 | 20-0-0 | 18-0-2 | 18-0-2 | 155-3-7 |
| **All** | **23-0-2** | **100-0-0** | **99-1-0** | **96-1-3** | **96-1-3** | **95-2-3** | **100-0-0** | **95-1-4** | **97-1-2** | **801-7-17** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 19-0-1 | 20-0-0 | 164-0-1 |
| Linux / Clang | 4-0-1 | 20-0-0 | 20-0-0 | 18-0-2 | 18-0-2 | 19-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 159-0-6 |
| Linux / GCC | 4-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 164-0-1 |
| macOS / GCC | 5-0-0 | 20-0-0 | 20-0-0 | 19-0-1 | 18-0-2 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 162-0-3 |
| macOS / Clang | 5-0-0 | 19-0-1 | 20-0-0 | 19-0-1 | 19-0-1 | 20-0-0 | 19-0-1 | 18-2-0 | 18-0-2 | 157-2-6 |
| **All** | **23-0-2** | **99-0-1** | **100-0-0** | **96-0-4** | **95-0-5** | **99-0-1** | **99-0-1** | **97-2-1** | **98-0-2** | **806-2-17** |


Each cell is wins-ties-losses.

Across all 1,650 single-document results (20 of them did not converge; see §10), Jsonifier won 1,607, tied 9 and lost 34: 801-7-17 with fresh output objects and 806-2-17 with reused ones.

- **Reverse order is almost all wins at both sizes.** Across fresh and reused runs, Jsonifier won 199 of 200 full-size reverse results (1 tie) and 199 of 200 small reverse results (1 loss). Every build but macOS/Clang went 80-0-0; macOS/Clang went 78-1-1, tying prettified Google Maps (fresh, +0.8%) and losing prettified Google Maps Small (reused, −1.4%).
- **Windows/MSVC lost 2 of its 330 single-document results, both minified Marine IK Small read sparse** (−6.7% fresh, −9.8% reused), and tied none. It won all 10 POD results, all 160 in-order results at both sizes, all 80 reverse results, all 80 sparse-reverse results and 78 of its 80 sparse results.
- **Reusing the output objects helps both libraries and changes few verdicts.** Comparing each test's reused run with its fresh run, the median speedup from reuse is 8.8–16.3% for Jsonifier and 5.7–11.5% for simdjson, depending on the build. Jsonifier's margin over simdjson moves by a median +2.1 percentage points on Linux/Clang, +2.8 on Linux/GCC, +4.9 on macOS/Clang, +5.2 on MSVC and +6.9 on macOS/GCC. On MSVC, Discord Reverse (min) goes from +187.7% to +225.4%, and Apache Builds (min) from +4.8% to +15.6%.

### 7.2 POD tests

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Bool | +101.2% / +110.4% | +21.2% / +22.7% | +63.8% / +75.6% | +78.5% / +95.1% | +87.7% / +35.3% |
| Double | +46.1% / +67.2% | +39.9% / +36.0% | +67.7% / +77.4% | +105.0% / +130.6% | +35.3% / +87.3% |
| Int64 | +73.9% / +92.4% | +72.6% / +81.2% | +133.0% / +152.3% | +122.7% / +162.1% | +90.0% / +136.9% |
| String | +2.9% / +5.0% | −26.8% / −32.4% | −10.1% / −7.8% | +12.8% / +34.4% | +5.5% / +24.0% |
| Uint64 | +80.1% / +96.8% | +77.6% / +82.0% | +136.4% / +159.5% | +134.0% / +110.3% | +80.3% / +95.5% |

### 7.3 Documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +4.8% / +15.6% | +15.5% / +24.6% | +23.6% / +36.9% | +30.9% / +64.3% | +22.1% / +51.3% |
| Apache Builds (pretty) | +8.0% / +13.1% | +14.8% / +19.4% | +20.3% / +34.3% | +44.1% / +44.5% | +21.5% / +34.8% |
| Canada (min) | +38.4% / +47.9% | +2.6% / +11.3% | +3.7% / +4.6% | +2.6% / +2.1% | +47.1% / +37.2% |
| Canada (pretty) | +42.9% / +48.1% | +8.8% / +10.5% | +6.0% / +7.0% | +23.9% / +36.9% | +12.4% / +33.9% |
| CitmCatalog (min) | +22.7% / +16.6% | +12.6% / +14.9% | +23.9% / +26.7% | +35.9% / +37.7% | +24.9% / +15.8% |
| CitmCatalog (pretty) | +18.7% / +16.3% | +8.0% / +9.0% | +20.2% / +23.5% | +10.9% / +22.5% | +31.9% / +12.6% |
| Discord (min) | +14.8% / +24.8% | +12.6% / +22.6% | +26.5% / +39.5% | +44.0% / +59.4% | +21.5% / +41.0% |
| Discord (pretty) | +14.4% / +21.3% | +15.5% / +21.5% | +19.1% / +24.1% | +34.1% / +35.1% | +10.5% / +20.9% |
| Github Events (min) | +19.8% / +28.3% | +31.1% / +37.1% | +27.3% / +32.5% | +41.5% / +20.1% | +52.3% / +69.7% |
| Github Events (pretty) | +16.1% / +23.8% | +25.9% / +29.9% | +22.5% / +26.8% | +20.5% / +55.9% | +26.6% / +48.0% |
| Google Maps (min) | +21.1% / +21.4% | +17.0% / +23.1% | +26.2% / +30.4% | +30.7% / +33.3% | +11.8% / +15.9% |
| Google Maps (pretty) | +19.9% / +24.5% | +10.3% / +15.8% | +22.4% / +24.6% | +30.5% / +32.0% | +9.4% / +20.7% |
| Instruments (min) | +22.3% / +27.5% | +4.9% / +5.2% | +10.8% / +9.5% | +8.3% / +10.7% | +17.4% / +13.6% |
| Instruments (pretty) | +23.1% / +29.1% | +2.6% / +3.1% | +5.9% / +4.7% | +17.4% / +27.7% | +8.4% / +6.7% |
| Marine IK (min) | +48.5% / +51.7% | +19.7% / +22.0% | +20.9% / +23.2% | +2.2% (n/c) / +22.7% | +33.7% / +28.2% |
| Marine IK (pretty) | +47.1% / +50.6% | +14.3% / +15.9% | +17.1% / +18.9% | +11.6% / +31.2% | +50.4% (n/c) / +62.7% |
| Random (min) | +21.4% / +23.7% | +22.4% / +26.6% | +32.6% / +40.0% | +67.3% / +104.6% | +37.1% / +42.4% |
| Random (pretty) | +15.4% / +21.9% | +22.6% / +28.1% | +28.0% / +33.3% | +33.6% / +39.8% | +28.6% / +33.5% |
| Twitter (min) | +24.4% / +32.6% | +9.7% / +21.2% | +5.8% / +26.2% | +23.4% / +10.2% | +21.8% / −1.4% |
| Twitter (pretty) | +20.6% / +26.0% | +3.6% / +16.1% | +4.2% / +12.3% | +27.5% / +12.9% | +36.0% / +39.6% |

### 7.4 Documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +37.6% / +55.8% | +62.7% / +81.4% | +66.5% / +88.5% | +79.5% / +108.2% | +46.6% / +84.2% |
| Apache Builds (pretty) | +32.9% / +50.3% | +54.2% / +69.3% | +66.9% / +84.6% | +71.0% / +96.5% | +54.1% / +90.1% |
| Canada (min) | +41.1% / +48.9% | +12.5% / +14.6% | +5.8% / +7.6% | +20.8% / +25.3% (n/c) | +52.4% (n/c) / +71.9% |
| Canada (pretty) | +40.8% / +49.5% | +13.9% / +14.9% | +9.3% / +12.5% | +14.2% / +15.9% | +9.6% / +25.2% |
| CitmCatalog (min) | +52.1% / +57.9% | +66.8% / +71.4% | +74.1% / +79.7% | +104.1% / +79.0% | +62.2% / +65.6% |
| CitmCatalog (pretty) | +47.6% / +52.0% | +54.2% / +58.0% | +64.9% / +68.4% | +71.2% / +65.0% | +70.4% / +73.9% |
| Discord (min) | +187.7% / +225.4% | +231.0% / +257.5% | +255.5% / +279.9% | +248.4% / +305.6% | +399.2% / +418.5% |
| Discord (pretty) | +160.5% / +191.1% | +199.5% / +217.4% | +217.5% / +239.6% | +182.9% / +249.1% | +273.8% / +366.0% |
| Github Events (min) | +95.0% / +120.5% | +125.7% / +143.2% | +98.4% / +115.3% | +85.9% / +124.1% | +166.4% / +195.9% |
| Github Events (pretty) | +79.9% / +102.2% | +99.5% / +113.5% | +85.3% / +98.6% | +99.4% / +113.8% | +161.4% / +157.2% |
| Google Maps (min) | +12.9% / +16.7% | +9.4% / +9.3% | +18.1% / +19.9% | +50.1% / +35.7% | +16.1% (n/c) / +24.7% |
| Google Maps (pretty) | +15.6% / +13.5% | +3.2% / +4.7% | +9.2% / +11.3% | +14.3% / +33.2% | tie / +14.6% |
| Instruments (min) | +173.6% / +185.8% | +161.5% / +166.4% | +168.6% / +175.5% | +112.0% / +138.5% | +200.7% / +222.8% |
| Instruments (pretty) | +150.4% / +160.5% | +137.4% / +141.3% | +135.9% / +140.9% | +105.7% / +111.2% | +241.3% / +243.1% |
| Marine IK (min) | +77.0% / +81.5% | +66.7% / +70.4% | +66.1% / +69.2% | +97.9% / +77.1% (n/c) | +62.4% / +70.6% (n/c) |
| Marine IK (pretty) | +99.0% (n/c) / +86.2% (n/c) | +61.0% (n/c) / +67.7% | +67.0% / +70.0% | +69.9% (n/c) / +75.5% | +86.1% / +80.8% (n/c) |
| Random (min) | +58.0% / +69.0% | +79.8% / +90.5% | +87.7% / +104.5% | +93.4% / +142.8% | +124.9% / +155.7% |
| Random (pretty) | +48.3% / +59.9% | +66.1% / +75.1% | +72.7% / +84.1% | +44.5% / +58.7% | +103.6% / +80.3% |
| Twitter (min) | +169.4% / +193.5% | +152.2% / +167.4% | +127.6% / +142.6% | +94.7% / +126.3% | +198.2% / +185.9% (n/c) |
| Twitter (pretty) | +147.3% / +168.6% | +121.3% / +128.9% | +104.2% / +110.4% | +127.0% / +101.0% | +226.2% / +210.8% |

### 7.5 Documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +15.8% / +25.9% | +30.1% / +39.4% | +52.2% / +67.2% | +53.4% / +118.2% | +12.5% / +36.0% |
| Apache Builds (pretty) | +10.0% / +16.9% | +23.0% / +27.4% | +34.3% / +49.2% | +29.6% / +50.0% | +26.5% / +29.2% |
| Canada (min) | +19.2% / +18.5% | −1.3% / −2.0% | +5.8% / +5.7% | +43.0% / +24.9% | +37.6% / +46.9% |
| Canada (pretty) | +31.1% / +31.4% | +4.3% / +6.4% | +16.5% / +18.0% | +14.7% / +6.8% | +10.7% (n/c) / +17.8% |
| CitmCatalog (min) | +11.9% / +12.6% | +9.7% / +9.9% | +9.8% / +9.3% | +14.0% / +11.6% | tie / +10.4% |
| CitmCatalog (pretty) | +19.2% / +19.5% | +4.5% / +4.4% | +10.3% / +10.3% | +16.8% / +3.7% | +1.9% / +12.8% |
| Discord (min) | +14.9% / +18.6% | +8.6% / +9.1% | +17.2% / +21.2% | +29.1% / +31.8% | +10.9% / +16.1% |
| Discord (pretty) | +13.4% / +17.6% | +4.8% / +4.8% | +14.6% / +21.7% | +29.1% / +30.9% | +16.8% / +17.2% |
| Github Events (min) | +19.5% / +24.2% | +20.6% / +21.4% | +28.4% / +28.8% | +29.8% / +32.7% | +19.3% / +35.7% |
| Github Events (pretty) | +14.5% / +17.3% | +12.2% / +13.8% | +18.7% / +16.9% | +9.9% / +33.6% | +21.2% / +11.9% |
| Google Maps (min) | +18.5% / +21.8% | +6.5% / +7.5% | +28.8% / +28.3% | +2.3% / +15.0% | +8.6% / +5.2% |
| Google Maps (pretty) | +16.3% / +18.3% | +4.7% / +7.6% | +11.2% / +12.7% | +11.8% / +44.9% | −1.1% / +15.0% |
| Instruments (min) | +28.5% / +33.7% | +19.4% / +20.1% | +15.8% / +16.3% | +11.8% / +11.1% | +8.3% / +17.4% |
| Instruments (pretty) | +27.2% / +31.8% | +12.7% / +13.3% | +14.1% / +14.3% | +20.4% / +11.2% | +2.2% / −9.1% |
| Marine IK (min) | +6.7% / +6.6% | +1.5% / +1.0% | +3.2% / +2.6% | +2.9% / −5.9% | +26.6% / +19.5% |
| Marine IK (pretty) | +19.1% / +18.2% | −4.4% / −3.1% | +7.1% / +8.9% | +8.9% / +5.2% | +5.9% / +8.5% |
| Random (min) | +26.1% / +31.4% | +23.5% / +26.9% | +29.9% / +36.6% | +75.3% / +93.1% | +39.6% / +41.4% |
| Random (pretty) | +21.1% / +24.3% | +11.5% / +17.1% | +17.1% / +22.5% | +36.2% / +45.8% | +25.8% / +27.5% |
| Twitter (min) | +60.4% / +66.5% | +15.9% / +16.6% | +21.0% / +21.0% | +17.7% / +28.6% | +26.1% / +44.9% |
| Twitter (pretty) | +50.8% / +56.0% | +8.0% / +7.8% | +14.1% / +14.0% | +1.8% / +4.1% | +10.2% / +24.3% |

### 7.6 Documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +14.7% / +20.1% | +20.3% / +25.0% | +23.2% / +27.5% | +33.0% / +39.6% | +26.3% / +28.1% |
| Apache Builds (pretty) | +11.1% / +16.0% | +9.2% / +11.0% | +14.4% / +20.3% | +45.1% / +42.8% | +17.0% / +34.5% |
| Canada (min) | +14.4% / +14.9% | −2.6% / −1.6% | +4.4% / +4.6% | +18.3% / +51.2% | +31.5% / +28.3% |
| Canada (pretty) | +24.9% / +25.3% | +4.7% / +4.9% | +13.3% / +13.3% | +20.6% / +10.2% | +15.2% / +15.3% |
| CitmCatalog (min) | +11.6% / +12.3% | −1.2% / −0.8% | +8.0% / +7.9% | +15.1% / −10.8% | +8.9% / +8.7% |
| CitmCatalog (pretty) | +14.5% / +14.8% | +0.3% / +1.0% | +7.7% / +7.6% | +11.3% / +9.6% | −6.9% / −5.0% |
| Discord (min) | +30.7% / +42.3% | +42.3% / +51.3% | +36.7% / +45.1% | +49.2% / +55.1% | +80.6% / +83.0% |
| Discord (pretty) | +29.1% / +36.6% | +28.1% / +31.7% | +38.6% / +45.4% | +25.8% / +33.2% | +66.7% / +36.0% |
| Github Events (min) | +42.7% / +49.5% | +37.4% / +39.9% | +44.7% / +50.9% | +69.3% / +59.1% | +75.6% / +58.5% |
| Github Events (pretty) | +36.9% / +42.7% | +29.8% / +32.0% | +34.8% / +37.9% | +26.7% / +40.2% | +41.1% / +43.6% |
| Google Maps (min) | +18.9% / +24.1% | +5.7% / +6.9% | +12.2% / +13.0% | tie / −4.3% | +14.3% / +13.5% |
| Google Maps (pretty) | +16.9% / +17.7% | +3.4% / +5.2% | +7.1% / +8.2% | +27.5% / +22.0% | +5.1% / +5.7% |
| Instruments (min) | +32.2% / +37.4% | +30.1% / +31.2% | +29.9% / +27.8% | +26.6% / +51.8% | +45.2% / +47.0% |
| Instruments (pretty) | +34.1% / +39.2% | +20.5% / +22.6% | +29.7% / +30.9% | +5.1% / +40.1% | +67.2% / +36.4% |
| Marine IK (min) | +32.5% / +33.1% | +33.1% / +35.9% | +29.3% / +28.7% | +16.3% / +41.1% | +42.2% / +30.3% |
| Marine IK (pretty) | +37.7% / +37.3% | +15.3% / +16.7% | +28.0% / +26.2% | +9.6% (n/c) / +23.9% | +25.3% / +24.9% |
| Random (min) | +26.0% / +30.0% | +24.5% / +26.8% | +38.1% / +41.8% | +48.5% / +57.7% | +79.6% / +36.5% |
| Random (pretty) | +24.6% / +27.8% | +16.0% / +20.0% | +33.4% / +35.9% | +41.9% / +30.6% | +60.9% / +51.0% |
| Twitter (min) | +60.0% / +64.9% | +26.5% / +27.3% | +30.4% / +31.0% | +25.0% / +17.0% | +30.3% / +42.7% |
| Twitter (pretty) | +51.0% / +54.7% | +18.6% / +20.1% | +24.1% / +24.7% | +10.7% / +13.9% | +27.7% / +38.9% |

### 7.7 Small documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +11.4% / +22.3% | +18.7% / +21.6% | +24.4% / +29.4% | +32.4% / +88.4% | +10.0% / +30.6% |
| Apache Builds (pretty) | +8.5% / +18.3% | +13.9% / +20.6% | +19.5% / +25.1% | +14.5% / +31.9% | +19.1% / +26.3% |
| Canada (min) | +38.1% / +45.3% | +6.0% / +13.0% | +6.7% / +5.4% | +14.0% / +63.5% | +36.6% / +28.5% |
| Canada (pretty) | +35.2% / +41.6% | +7.8% / +8.5% | +5.1% / +4.8% | +25.3% / +9.0% | +20.3% / +27.2% |
| CitmCatalog (min) | +12.0% / +15.9% | +5.0% / +7.6% | +12.8% / +17.7% | +21.1% / +22.9% | +10.6% / +27.2% |
| CitmCatalog (pretty) | +12.6% / +15.8% | +3.3% / +4.9% | +13.9% / +15.8% | +17.4% / +40.0% | −3.9% / +7.6% (n/c) |
| Discord (min) | +7.7% / +17.8% | +8.7% / +14.6% | +13.0% / +27.8% | +28.9% / +49.2% | +23.9% / +34.3% |
| Discord (pretty) | +8.0% / +24.7% | +7.7% / +16.0% | +6.2% / +16.3% | +33.6% / +50.6% | +19.5% / +26.4% |
| Github Events (min) | +10.1% / +16.1% | +5.8% / +6.2% | +9.9% / +12.1% | tie / +44.1% | +28.9% / +12.1% |
| Github Events (pretty) | +4.5% / +8.5% | +0.3% / +2.8% | +1.4% / +1.2% | +19.8% / +39.6% | +45.5% / +22.9% |
| Google Maps (min) | +27.0% / +35.1% | +17.3% / +22.4% | +25.2% / +26.4% | +35.3% / +31.6% | +21.8% / +22.2% |
| Google Maps (pretty) | +22.8% / +29.0% | +14.3% / +12.4% | +19.5% / +22.2% | +23.5% / +21.3% | tie / +27.3% |
| Instruments (min) | +20.2% / +22.5% | +1.0% / +1.0% | +9.0% / +10.2% | −1.1% / +35.9% | +16.8% / +20.8% |
| Instruments (pretty) | +23.3% / +22.2% | −2.8% / −4.2% | +0.5% / +0.8% | +9.7% / +44.8% | +22.1% / +10.5% |
| Marine IK (min) | +46.4% / +57.6% | +31.3% / +36.6% | +38.4% / +43.6% | +53.7% / +29.3% | +50.7% / +71.9% |
| Marine IK (pretty) | +44.8% / +56.2% | +30.4% / +32.9% | +32.6% / +35.2% | +32.1% / +41.9% | +32.2% / +40.0% |
| Random (min) | +15.7% / +16.1% | +22.0% / +24.1% | +29.7% / +36.7% | +69.5% / +74.6% | +34.9% / +57.1% |
| Random (pretty) | +12.4% / +17.4% | +14.3% / +20.2% | +25.9% / +31.5% | +30.4% / +50.5% | +35.0% / +6.7% |
| Twitter (min) | +23.3% / +34.2% | +4.2% / +9.5% | +14.6% / +17.7% | +34.5% / +58.2% | +16.1% / +20.6% |
| Twitter (pretty) | +21.8% / +29.5% | +6.9% / +10.4% | +8.2% / +10.4% | +17.8% / +30.6% | +13.0% / +16.0% |

### 7.8 Small documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +55.3% / +87.5% | +81.7% / +96.6% | +93.1% / +106.3% | +86.5% / +149.3% | +75.2% / +119.0% |
| Apache Builds (pretty) | +49.8% / +75.5% | +68.4% / +80.2% | +87.3% / +102.3% | +83.8% / +98.1% | +82.4% / +89.3% |
| Canada (min) | +34.3% / +37.9% | +15.7% / +12.0% | +6.8% / +5.4% | +12.2% / +17.1% | +49.8% / +41.2% |
| Canada (pretty) | +31.7% / +36.7% | +13.3% / +11.6% | +8.0% / +7.0% | +10.9% / +12.6% | +27.8% / +41.2% |
| CitmCatalog (min) | +41.0% / +46.2% | +60.5% / +64.3% | +64.4% / +70.6% | +74.4% / +119.1% | +90.5% / +99.1% |
| CitmCatalog (pretty) | +36.7% / +39.8% | +46.9% / +49.4% | +54.4% / +58.7% | +22.9% / +110.0% | +66.0% / +83.1% |
| Discord (min) | +173.7% / +233.8% | +221.7% / +258.0% | +237.7% / +266.3% | +214.8% / +301.1% | +355.7% / +401.2% |
| Discord (pretty) | +153.2% / +202.8% | +202.0% / +227.9% | +215.3% / +243.6% | +184.3% / +293.1% | +262.3% / +325.6% |
| Github Events (min) | +29.0% / +34.9% | +36.4% / +40.0% | +30.0% / +37.4% | +63.9% / +41.0% | +74.3% / +50.8% |
| Github Events (pretty) | +15.1% / +21.6% | +24.7% / +26.8% | +21.3% / +27.7% | +14.1% / +33.5% | +66.8% / +105.5% |
| Google Maps (min) | +15.7% / +20.3% | +7.9% / +7.6% | +15.8% / +17.2% | +31.5% / +33.0% | +23.0% / +29.4% |
| Google Maps (pretty) | +8.1% / +14.8% | +1.7% / +0.4% | +7.0% / +8.5% | +28.2% / +31.0% | +13.8% / −1.4% |
| Instruments (min) | +140.9% / +151.2% | +143.9% / +144.7% | +157.1% / +167.0% | +182.2% / +217.1% | +259.8% / +276.1% |
| Instruments (pretty) | +125.6% / +131.3% | +124.7% / +130.8% | +127.8% / +135.2% | +89.4% / +77.7% | +180.7% / +249.5% |
| Marine IK (min) | +64.9% / +72.4% | +64.5% / +73.1% | +63.6% / +67.0% | +51.7% / +37.8% | +69.0% / +76.5% |
| Marine IK (pretty) | +62.9% / +71.2% | +58.1% / +62.8% | +56.3% / +58.8% | +48.7% / +38.9% | +67.0% / +86.1% |
| Random (min) | +53.7% / +63.9% | +70.3% / +78.4% | +78.6% / +92.5% | +98.3% / +134.0% | +97.8% / +119.5% |
| Random (pretty) | +44.4% / +52.4% | +59.3% / +65.5% | +68.9% / +78.6% | +74.5% / +85.3% | +114.7% / +151.0% |
| Twitter (min) | +145.4% / +146.4% | +141.9% / +147.7% | +124.0% / +125.9% | +132.8% / +150.2% | +242.8% / +251.2% |
| Twitter (pretty) | +129.5% / +149.2% | +122.0% / +127.0% | +106.2% / +111.7% | +135.7% / +87.4% | +210.2% / +251.8% |

### 7.9 Small documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +18.7% / +32.4% | +29.6% / +30.4% | +43.6% / +55.1% | +35.0% / +76.4% | +46.3% / +48.2% |
| Apache Builds (pretty) | +11.2% / +21.6% | +20.5% / +20.3% | +28.4% / +32.9% | +39.0% / +39.9% | +56.4% (n/c) / +38.6% |
| Canada (min) | +22.0% / +26.5% | +23.3% / +23.2% | +19.0% / +20.3% | +24.8% / +24.0% | −15.0% / +5.7% |
| Canada (pretty) | +19.7% / +22.2% | +20.8% / +21.2% | +17.7% / +18.2% | +21.2% / +20.3% | +1.2% / +5.8% |
| CitmCatalog (min) | +15.4% / +15.9% | +10.0% / +11.1% | +16.5% / +16.5% | +20.3% / +8.1% | +19.8% / +20.5% |
| CitmCatalog (pretty) | +16.8% / +19.4% | +3.7% / +5.6% | +8.3% / +7.8% | +16.3% (n/c) / +18.0% | +10.1% / +10.7% |
| Discord (min) | +15.0% / +17.8% | +14.1% / +14.8% | +18.1% / +19.3% | +6.7% / +13.6% | +68.6% / +15.9% |
| Discord (pretty) | +14.2% / +16.1% | +7.7% / +6.5% | +15.0% / +16.1% | +15.1% / +12.3% | +18.4% / +19.9% |
| Github Events (min) | +16.9% / +24.4% | +11.0% / +14.5% | +22.6% / +27.3% | +19.2% / +62.6% | +27.1% / +4.4% (n/c) |
| Github Events (pretty) | +10.9% / +12.1% | +7.6% / +14.4% | +13.4% / +12.1% | +14.6% / +26.4% | −1.4% / +27.3% |
| Google Maps (min) | +20.3% / +23.0% | +7.3% / +8.6% | +25.3% / +27.1% | +22.7% / +23.0% | +22.9% / +20.8% |
| Google Maps (pretty) | +19.0% / +20.5% | +6.2% / +5.3% | +11.2% / +10.6% | +17.6% / +18.3% | +21.5% / tie |
| Instruments (min) | +24.0% / +28.5% | +16.4% / +17.2% | +10.8% / +11.2% | +8.8% / +23.3% | +19.2% / +22.1% |
| Instruments (pretty) | +20.8% / +29.5% | +8.5% / +10.4% | +7.1% / +7.8% | +34.9% / +8.0% | +13.3% / tie |
| Marine IK (min) | −6.7% / −9.8% | +4.2% / +2.0% | +11.4% / +14.4% | −5.0% / +6.3% | +19.5% / +23.8% |
| Marine IK (pretty) | +19.7% / +20.4% | +3.8% / +2.0% | +14.8% / +11.9% | +10.8% / +2.8% | +10.1% / +4.1% |
| Random (min) | +17.3% / +12.9% | +17.6% / +20.8% | +36.2% / +39.3% | +47.7% / +51.0% | +21.4% / +32.9% |
| Random (pretty) | +12.4% / +11.9% | +12.0% / +13.8% | +22.0% / +26.1% | +37.1% / +14.3% | +22.4% / +20.0% |
| Twitter (min) | +47.2% / +51.6% | +4.9% / +10.8% | +18.1% / +17.4% | tie / +66.6% | +16.2% / +18.2% |
| Twitter (pretty) | +31.8% / +36.2% | +6.4% / +5.1% | +7.0% / +4.4% | +14.3% / +16.9% | +8.5% / +19.0% |

### 7.10 Small documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +16.6% / +24.2% | +21.8% / +25.2% | +23.8% / +27.3% | +45.6% / +66.9% | −13.0% / +34.6% |
| Apache Builds (pretty) | +11.5% / +17.7% | +11.2% / +8.9% | +14.7% / +19.6% | +4.0% / +35.7% | +11.4% / +47.9% |
| Canada (min) | +13.6% / +16.8% | +18.3% / +20.9% | +11.7% / +14.3% | +29.7% / +31.1% | +10.6% / +8.0% |
| Canada (pretty) | +12.7% / +13.3% | +15.3% / +18.7% | +12.6% / +15.0% | +50.3% / +24.3% | −26.8% / +11.1% |
| CitmCatalog (min) | +13.4% / +22.3% | +3.2% / +3.0% | +12.4% / +14.4% | +10.2% / +21.0% | +16.3% / +16.3% |
| CitmCatalog (pretty) | +9.1% / +14.5% | +2.1% / +1.1% | +8.2% / +8.8% | +2.0% / +9.4% | +9.9% / −4.9% |
| Discord (min) | +30.9% / +35.1% | +43.4% / +45.4% | +43.7% / +48.9% | +46.8% / +81.3% | +36.3% / +109.6% |
| Discord (pretty) | +23.4% / +38.5% | +30.9% / +32.4% | +34.1% / +38.1% | +30.1% / +38.2% | +98.8% / +83.6% |
| Github Events (min) | +34.3% / +41.1% | +21.2% / +20.5% | +33.9% / +38.1% | +33.3% / +34.4% | +48.2% / +38.5% |
| Github Events (pretty) | +24.0% / +29.7% | +16.5% / +19.7% | +18.9% / +19.7% | +52.6% / +31.4% | +15.7% / +12.4% (n/c) |
| Google Maps (min) | +18.4% / +22.7% | +7.0% / +4.7% | +12.4% / +12.6% | +5.7% / +12.8% | +12.6% / +48.8% |
| Google Maps (pretty) | +16.6% / +16.7% | +4.9% / +5.3% | +4.9% / +6.2% | +9.0% / +8.9% | +6.6% / −3.3% |
| Instruments (min) | +20.3% / +30.9% | +25.5% / +30.2% | +26.4% / +30.0% | +35.1% / +33.8% | +45.1% / +31.5% |
| Instruments (pretty) | +29.2% / +32.8% | +15.7% / +17.1% | +20.2% / +21.8% | +12.9% / +25.0% | +14.9% / +64.2% |
| Marine IK (min) | +15.7% / +16.7% | +65.2% / +66.3% | +14.2% / +20.2% | +33.2% / +16.8% | +35.9% / +28.9% |
| Marine IK (pretty) | +27.5% / +29.8% | +32.8% / +33.1% | +17.9% / +19.1% | +29.6% / +9.7% | +34.3% / +44.1% |
| Random (min) | +17.9% / +21.6% | +24.1% / +22.5% | +39.3% / +39.7% | +36.1% / +39.6% | +62.5% / +91.2% |
| Random (pretty) | +13.6% / +19.9% | +18.8% / +18.2% | +30.2% / +32.4% | +7.7% / +28.1% | +22.9% / +40.7% |
| Twitter (min) | +42.9% / +45.6% | +16.8% / +17.9% | +17.1% / +18.1% | +10.9% / +23.9% | +62.3% / +25.7% |
| Twitter (pretty) | +33.3% / +38.2% | +11.6% / +10.6% | +12.0% / +11.5% | tie / +15.3% | +17.9% / +27.1% |

### 7.11 What the results show

- **Reverse order is where the design pays off.** On documents whose objects have many fields (Discord, Twitter, Instruments), simdjson has to rescan for every out-of-order key, and Jsonifier is 1.9x to 5.2x faster at full size: +94.7% (Twitter min, macOS/GCC, fresh) up to +418.5% (Discord min, macOS/Clang, reused). The small documents show the same pattern, from +77.7% to +401.2%, because a 5 KiB Discord or Instruments document still holds objects with dozens of keys. On documents made of small objects (Canada, Google Maps) there is little to rescan, and the full-size result runs from +0.8% (prettified Google Maps on macOS/Clang, fresh, a tie) to +71.9% (minified Canada on macOS/Clang, reused). That matches the cost model in §5: the map only pays off when there are many skipped keys to index.
- **Github Events almost never loses.** It won 158 of its 160 results, tied 1 (minified Github Events Small read in order on macOS/GCC, fresh) and lost 1 (prettified Github Events Small read sparse on macOS/Clang, fresh, −1.4%). Read in reverse at full size it wins on every build (+79.9% to +195.9%), and on MSVC it wins all 32 of its results.
- **Sparse reverse reads are mostly wins.** Jsonifier won 191 of 200 full-size sparse-reverse results across both allocation modes (1 tie, 8 losses), and 195 of 200 small ones (1 tie, 4 losses). MSVC and Linux/GCC won every result at both sizes. The full-size losses are minified Canada (−2.6% fresh, −1.6% reused) and minified CitmCatalog (−1.2% fresh, −0.8% reused) on Linux/Clang, prettified CitmCatalog on macOS/Clang (−6.9% fresh, −5.0% reused), and minified CitmCatalog (−10.8%) and minified Google Maps (−4.3%) on macOS/GCC, both reused; the tie is minified Google Maps on macOS/GCC (fresh). The small losses are all on macOS/Clang: minified Apache Builds Small (fresh, −13.0%), prettified Canada Small (fresh, −26.8%), prettified CitmCatalog Small (reused, −4.9%) and prettified Google Maps Small (reused, −3.3%); the tie is prettified Twitter Small on macOS/GCC (fresh).
- **MSVC shows the largest gaps.** On MSVC, simdjson's rescans are slower than on the other builds: Discord Reverse (pretty, fresh) runs at 264.7 MiB/s on MSVC against 311.3 MiB/s on Linux/Clang, on the same CPU. Jsonifier reads the same test at 689.5 and 932.4 MiB/s. Every MSVC full-size sparse result is a win, by +6.6% to +66.5%, and every full-size sparse-reverse result by +11.1% to +64.9%.
- **Sparse reads in order are mostly wins.** Across both allocation modes, Jsonifier won 192 of 200 full-size sparse results (1 tie, 7 losses) and 192 of 200 small ones (3 ties, 5 losses). MSVC and Linux/GCC won all 40 of their full-size results. The full-size losses are minified Canada (−1.3% fresh, −2.0% reused) and prettified Marine IK (−4.4% fresh, −3.1% reused) on Linux/Clang, prettified Google Maps (fresh, −1.1%) and prettified Instruments (reused, −9.1%) on macOS/Clang, and minified Marine IK on macOS/GCC (reused, −5.9%); the tie is minified CitmCatalog on macOS/Clang (fresh). The small losses are minified Marine IK Small on MSVC (−6.7% fresh, −9.8% reused) and on macOS/GCC (fresh, −5.0%), and minified Canada Small (−15.0%) and prettified Github Events Small (−1.4%) on macOS/Clang, both fresh; the ties are prettified Google Maps Small and Instruments Small on macOS/Clang (reused) and minified Twitter Small on macOS/GCC (fresh). The largest loss is minified Canada Small on macOS/Clang (fresh, −15.0%).
- **In-order full reads are all but one win at full size.** Across 200 full-size in-order results, Jsonifier won 199 and lost 1, minified Twitter on macOS/Clang (reused, −1.4%). Every other build went 40-0-0 across the two modes.
- **Small documents read in order lose 4 of 200.** Jsonifier won 194, tied 2 and lost 4. MSVC and Linux/GCC went 40-0-0, macOS/GCC and macOS/Clang 38-1-1 and Linux/Clang 38-0-2. These documents are at most 5 KiB, so a parse is short, and the fixed per-parse costs of Jsonifier's stage 1 and document setup count for more. The losses are prettified Instruments Small on Linux/Clang (−2.8% fresh, −4.2% reused), prettified CitmCatalog Small on macOS/Clang (fresh, −3.9%) and minified Instruments Small on macOS/GCC (fresh, −1.1%). The ties are prettified Google Maps Small on macOS/Clang and minified Github Events Small on macOS/GCC, both fresh.
- **The POD tests mostly win.** Jsonifier went 46-0-4 on them. Bool, Double, Int64 and Uint64 won all 10 results each (+21.2% to +110.4%, +35.3% to +130.6%, +72.6% to +162.1% and +77.6% to +159.5%). String is the weakest: 6 wins (+2.9% to +34.4%) and 4 losses, on Linux/Clang (−26.8% fresh, −32.4% reused) and Linux/GCC (−10.1% fresh, −7.8% reused).

## 8. Streams: many documents in one buffer

Many real inputs are not one document but a sequence of them: NDJSON logs, JSON Lines exports, or documents joined by commas. simdjson handles these with `iterate_many`, which runs stage 1 over a window of the input and hands out one On Demand document at a time. `jsonifier::generic` does the same through `parser::iterateMany`, and every document it hands out is an ordinary `generic::generic_document<false>`, with re-readable values and the per-object field index from §5.

### 8.1 Design

```cpp
for (jsonifier::generic::generic_document<false> doc : parser.iterateMany(buffer)) { ... }
auto stream = parser.iterateMany<parse_options{ .newLineDelimited = false }>(buffer, batchSize);
```

- **The separator is part of the type.** `parse_options::newLineDelimited` selects it: `true` (NDJSON and other whitespace-separated streams, the `iterateMany` default) or `false` for comma-delimited streams. The two modes find document boundaries in different ways (§8.2), and the choice is made at compile time.
- **Windowed stage 1.** Stage 1 runs over one window of `batchSize` bytes (1 MiB by default), using the same indexer, and the same small-input routing, as `iterate()`. Tape offsets are relative to the window, so no single window can exceed 4 GiB, but the stream as a whole can.
- **One document per tape slice.** Each document is bound to the parser's shared cursor (§3.2), starting at its first structural. The accessors, the lazy errors and the field index work unchanged; the field index is reset per document.
- **Documents cut by the window edge.** No document is ever parsed from two windows. The next window starts at the first byte of the first document that the current window could not complete, and a document larger than a whole window returns `parse_statuses::capacity`, as in simdjson.
- **Comma-separated streams.** In comma mode, a comma between top-level documents is accepted as a separator. A leading or doubled comma is a `tape_error`, and a trailing comma is `trailing_content`. A comma that falls at the start of a new window is still consumed as a separator.
- **Reporting.** The stream exposes `truncatedBytes()` for an unfinished final document, and each iterator exposes `currentIndex()` and `source()` for the current document's offset and raw text. After an error, the stream yields that error once and then ends.
- **Lifetime.** As with simdjson, advancing the stream invalidates the previous document; the only thing that survives is a zero-copy view of an unescaped string, which points into the caller's buffer.

### 8.2 Finding where documents end

The simplest way to find each document's end is to walk its structurals and count depth before handing the document out. That bounds every later tape scan to the document, but a reader that consumes the document in order walks the same structurals again, so every in-order document pays for two passes over its part of the tape.

The whitespace-delimited mode finds boundaries without that pass:

- **A local rule marks document starts.** Inside any container, every value is preceded on the tape by `[`, `{`, `,` or `:`. So in a whitespace-delimited stream, a structural that can start a value and directly follows a closer or a scalar begins a new top-level document. No depth needs to be tracked to recognize it.
- **One short backward scan per window.** Scanning backward from the end of the window's tape, the first position that satisfies the rule is the start of the window's last document. Everything before it is complete. That last document is deferred to the next window unless this is the final window; only when a window holds a single document, or for the final document of the final window, is a depth walk used to decide completeness. The scan usually stops within a few structurals of the window's end.
- **The reader tells the stream where the document ended.** When the caller advances, the parser's state already records how far the reads went. If the cursor is still inside the document, the stream finishes the open containers from the cursor. For an in-order reader, whose cursor rests just before the closing brace, that is about one step. If the cursor is past a closed root value, it is the end. Only a document the caller never touched is skipped from its start.

Comma mode cannot use the local rule, because a top-level comma looks exactly like a comma inside a container. It keeps the up-front depth walk, and that difference is visible in the results: on the in-order corpus streams on the three x86 builds, Jsonifier's comma-separated throughput is below its own NDJSON throughput on the same records in all 18 build and stream pairs, by 4.0% to 13.0% (5.1% to 12.5% on the two Linux builds).

### 8.3 Method

The streaming benchmarks run in the same Json-Performance suite and the same run as §6 (branch `generic-parsing-main`), using the same adaptive-sampling stage. Both libraries use a 1 MiB batch, simdjson runs unthreaded (`parser.threaded = false`), and both fill the same structs through the same field-by-field readers. Each stream is read from a saved file and repeated to its target size, so every build streams the same bytes. There are 30 tests per build, in two groups:

- **Amazon Cellphones and Stream Formats.** These follow simdjson's streaming benchmarks. *Amazon Cellphones* is the `amazon_cellphones.ndjson` file from the simdjson repository (793 lines, each a 9-element array), with the same per-brand rating aggregation and the same skipped header line; *Large Amazon Cellphones* repeats it to 10 MiB, as simdjson's `large_amazon_cellphones` benchmark does. *Stream Formats* uses the `{"id", "name", "payload", "flag"}` documents with 16-byte (Small) and 4096-byte (Large) payloads, in NDJSON and comma-separated form, and sums `"id"` over the stream. simdjson generates 128 MB of these; the port repeats the first 64 documents to 16 MB so that a run fits the sampling window, so the ids cycle through 0–63. Every record here is an array or a four-key object, so this group has no reverse variant.
- **Record streams from the paper's corpus.** The main record array of six of the documents from §6 is split into one document per record, each record is re-serialized minified, and the stream is repeated to 4 MiB: Apache Builds `jobs`, CitmCatalog `performances`, Google Maps `rows`, Instruments `patterns`, Random `result` and Twitter `statuses`. Each stream runs in NDJSON and comma-separated form, both in order and with every object's keys read in reverse, using the reverse readers from §6. The other four documents are not streamed.

| Build | Stage-1 kernel | Converged |
|---|---|---|
| Windows 10.0.26200 / MSVC 19.52 | AVX2 | 30 / 30 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 30 / 30 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 30 / 30 |
| macOS 25.6 (M2 Pro, virtual) / GCC 16.2.0 | NEON | 24 / 30 |
| macOS 25.6 (M2 Pro, virtual) / Clang 23.1.6 | NEON | 28 / 30 |

The commits, hosts and convergence limits are the same as in §6. Unlike the single-document tests, the streaming tests have no reused variant: each document is read into a freshly constructed record.

### 8.4 Results

As in §7, the percentages are Jsonifier's throughput relative to simdjson On Demand.

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 6-0-0 | 12-0-0 | 12-0-0 | 30-0-0 |
| Linux / Clang | 6-0-0 | 12-0-0 | 12-0-0 | 30-0-0 |
| Linux / GCC | 6-0-0 | 12-0-0 | 12-0-0 | 30-0-0 |
| macOS / GCC | 5-1-0 | 12-0-0 | 12-0-0 | 29-1-0 |
| macOS / Clang | 6-0-0 | 12-0-0 | 12-0-0 | 30-0-0 |
| **All** | **29-1-0** | **60-0-0** | **60-0-0** | **149-1-0** |

**Amazon Cellphones and Stream Formats:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | +6.1% | +15.1% | +35.8% | +17.5% | +20.1% |
| Large Amazon Cellphones (NDJSON) | +1.9% | +7.9% | +19.1% | +17.9% | +17.8% |
| Stream Formats Small (NDJSON) | +17.8% | +16.4% | +25.5% | tie | +16.0% (n/c) |
| Stream Formats Small (comma) | +70.8% | +82.6% | +114.5% | +72.3% | +71.4% |
| Stream Formats Large (NDJSON) | +26.4% | +14.9% | +14.1% | +16.6% | +4.3% |
| Stream Formats Large (comma) | +32.4% | +17.3% | +28.6% | +22.9% | +7.3% |

**Corpus record streams, in order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +12.0% | +15.6% | +27.2% | +42.8% | +24.3% |
| Apache Builds (comma) | +18.7% | +25.4% | +46.0% | +70.2% | +29.9% |
| CitmCatalog (NDJSON) | +12.6% | +11.6% | +23.8% | +13.1% | +29.8% |
| CitmCatalog (comma) | +25.8% | +32.2% | +51.1% | +34.0% | +28.2% (n/c) |
| Google Maps (NDJSON) | +27.5% | +24.4% | +38.8% | +36.9% | +8.5% |
| Google Maps (comma) | +35.5% | +37.5% | +57.1% | +39.0% (n/c) | +10.7% |
| Instruments (NDJSON) | +39.9% | +15.0% | +17.2% | +3.6% | +28.2% |
| Instruments (comma) | +48.0% | +36.8% | +58.9% | +22.5% | +43.1% |
| Random (NDJSON) | +20.2% | +20.9% | +27.4% | +55.1% (n/c) | +52.2% |
| Random (comma) | +26.8% | +32.8% | +45.2% | +58.8% | +58.6% |
| Twitter (NDJSON) | +23.7% | +8.4% | +6.7% | +20.1% (n/c) | +17.6% |
| Twitter (comma) | +31.8% | +18.7% | +27.1% | +26.1% (n/c) | +23.5% |

**Corpus record streams, keys in reverse order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +16.5% | +13.5% | +18.0% | +43.0% | +15.3% |
| Apache Builds (comma) | +25.5% | +25.6% | +39.0% | +60.1% | +37.9% |
| CitmCatalog (NDJSON) | +25.3% | +31.0% | +38.3% | +37.8% (n/c) | +44.9% |
| CitmCatalog (comma) | +41.9% | +51.7% | +63.0% | +77.4% | +69.4% |
| Google Maps (NDJSON) | +10.8% | +8.9% | +16.3% | +17.1% | +12.5% |
| Google Maps (comma) | +14.3% | +16.6% | +30.3% | +21.5% (n/c) | +21.5% |
| Instruments (NDJSON) | +44.6% | +29.6% | +21.5% | +30.0% | +60.8% |
| Instruments (comma) | +62.5% | +52.0% | +51.8% | +78.9% | +77.2% |
| Random (NDJSON) | +48.5% | +62.3% | +78.4% | +98.1% | +103.9% |
| Random (comma) | +58.6% | +76.7% | +95.6% | +111.3% | +122.1% |
| Twitter (NDJSON) | +188.6% | +159.0% | +139.8% | +123.8% | +245.1% |
| Twitter (comma) | +195.9% | +170.7% | +146.8% | +141.2% | +258.2% |

### 8.5 What the results show

- **Amazon Cellphones and Stream Formats.** Jsonifier won 29 of the 30 results in that group and tied 1. It won Stream Formats Small comma-separated on all five builds (+70.8% to +114.5%) and as NDJSON on four (+16.0% to +25.5%), tying it on macOS/GCC, and Stream Formats Large in both forms on all five (NDJSON +4.3% to +26.4%, comma +7.3% to +32.4%). Amazon Cellphones won on all five builds (+6.1% to +35.8%), and so did Large Amazon Cellphones (+1.9% to +19.1%).
- **Four builds won every streaming test,** 30-0-0: Windows/MSVC, Linux/Clang, Linux/GCC and macOS/Clang. macOS/GCC went 29-1-0.
- **In-order corpus streams never lose.** Jsonifier won all 60 in-order corpus results.
- **Reverse order carries over from single documents to streams.** Jsonifier won all 60 reverse stream results. The margins follow object size, as in §7.11: Twitter statuses, which have many fields, give +123.8% to +258.2%, while Google Maps rows, which have few, give +8.9% to +30.3%, and Instruments sits between them (+21.5% to +78.9%).
- **MSVC again shows the largest gaps.** On the same CPU, simdjson reads Random Reverse (comma) at 368.0 MiB/s under MSVC and 492.9 MiB/s under Linux/Clang, while Jsonifier reads it at 583.6 and 871.2 MiB/s.

## 9. AVX-512 builds

Every result in §7 and §8 comes from AVX2 and NEON builds. This section repeats the whole suite, single documents and streams, on three builds that run Jsonifier's AVX-512 stage-1 kernel against simdjson's own AVX-512 kernel (`icelake`).

### 9.1 Method

- **Harness:** Json-Performance, branch `generic-parsing-avx512-main`, with the same tests, readers, allocation modes, batch size and adaptive-sampling stage as §6 and §8.3, and the same convergence limits as the x86 builds there (RSE < 5% and shift < 2.5%).
- **Hosts:** the builds ran on cloud-hosted CI runners with an AMD EPYC 9V45 (Zen 5) processor, under Linux `7.0.0-1020-azure` and Windows 10.0.26100. These are shared virtual machines, not the dedicated Core i9-14900KF of §6, which has no AVX-512.
- **Compilers:** Clang 24.0 and MSVC 19.52 are the same as in §6. GCC 16.0.1 is the runner image's compiler and is older than §6's GCC 16.2.1.
- **Commits:** BenchmarkSuite `23af44c`, Jsonifier `e7d0d31` and simdjson `6584ccc`, the same as §6's builds. All three builds ran on November 30, 2026. The stage-1 tapes of these builds match simdjson's position for position (§6, *Correctness*).

| Build | Stage-1 kernel | Converged, single documents | Converged, streams |
|---|---|---|---|
| Windows 10.0.26100 / MSVC 19.52 | AVX-512 | 328 / 330 | 28 / 30 |
| Linux 7.0.0 (Azure) / Clang 24.0 | AVX-512 | 330 / 330 | 28 / 30 |
| Linux 7.0.0 (Azure) / GCC 16.0.1 | AVX-512 | 327 / 330 | 26 / 30 |

The CPU, the operating-system images and the GCC version differ from §6, so a difference between an AVX-512 result here and the matching AVX2 result in §7 cannot be credited to the instruction set alone. Each comparison below is between the two libraries within one AVX-512 build.

### 9.2 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 20-0-0 | 20-0-0 | 16-0-4 | 19-1-0 | 19-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 159-1-5 |
| Linux / Clang | 4-0-1 | 16-1-3 | 20-0-0 | 20-0-0 | 20-0-0 | 16-0-4 | 20-0-0 | 20-0-0 | 20-0-0 | 156-1-8 |
| Linux / GCC | 5-0-0 | 17-0-3 | 20-0-0 | 20-0-0 | 18-0-2 | 17-0-3 | 20-0-0 | 19-1-0 | 19-0-1 | 155-1-9 |
| **All** | **14-0-1** | **53-1-6** | **60-0-0** | **56-0-4** | **57-1-2** | **52-0-8** | **60-0-0** | **59-1-0** | **59-0-1** | **470-3-22** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 20-0-0 | 20-0-0 | 18-0-2 | 18-0-2 | 20-0-0 | 20-0-0 | 20-0-0 | 20-0-0 | 161-0-4 |
| Linux / Clang | 4-0-1 | 19-0-1 | 20-0-0 | 20-0-0 | 20-0-0 | 17-1-2 | 20-0-0 | 20-0-0 | 20-0-0 | 160-1-4 |
| Linux / GCC | 5-0-0 | 17-2-1 | 20-0-0 | 19-0-1 | 19-0-1 | 17-0-3 | 20-0-0 | 20-0-0 | 17-1-2 | 154-3-8 |
| **All** | **14-0-1** | **56-2-2** | **60-0-0** | **57-0-3** | **57-0-3** | **54-1-5** | **60-0-0** | **60-0-0** | **57-1-2** | **475-4-16** |

**Streams:**

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 4-0-2 | 10-1-1 | 12-0-0 | 26-1-3 |
| Linux / Clang | 5-0-1 | 11-0-1 | 12-0-0 | 28-0-2 |
| Linux / GCC | 5-0-1 | 11-0-1 | 11-0-1 | 27-0-3 |
| **All** | **14-0-4** | **32-1-3** | **35-0-1** | **81-1-8** |

Each cell is wins-ties-losses.

Across the 990 single-document results (5 of them did not converge), Jsonifier won 945, tied 7 and lost 38: 470-3-22 with fresh output objects and 475-4-16 with reused ones. Across the 90 streaming results (8 of them did not converge) it won 81, tied 1 and lost 8.

### 9.3 POD tests

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Bool | +129.9% / +22.6% | +56.2% / +58.2% | +71.6% / +80.9% |
| Double | +49.0% / +73.3% | +69.9% / +65.4% | +116.1% / +128.8% |
| Int64 | +75.2% / +99.4% | +109.0% / +117.2% | +167.6% / +185.6% |
| String | +16.7% / +22.2% | −15.9% / −17.5% | +7.8% / +5.8% |
| Uint64 | +54.9% / +73.1% | +125.9% / +127.7% | +165.5% / +171.1% |

### 9.4 Documents, in order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +11.0% / +15.0% | +9.2% / +9.7% | +5.6% / +8.2% |
| Apache Builds (pretty) | +5.5% / +10.9% | +9.6% / +10.5% | +7.3% / +7.3% |
| Canada (min) | +161.2% (n/c) / +196.4% | +11.1% / +16.6% | +16.8% / +20.4% |
| Canada (pretty) | +169.7% / +200.7% | +19.4% / +16.7% | +9.8% / +12.8% |
| CitmCatalog (min) | +13.4% / +17.2% | −1.8% / +0.9% | +8.6% / +10.1% |
| CitmCatalog (pretty) | +9.3% (n/c) / +11.4% | −1.4% / −1.3% | +6.7% / +2.0% |
| Discord (min) | +14.8% / +23.8% | +12.8% / +17.4% | +3.9% / +8.6% |
| Discord (pretty) | +15.7% / +22.8% | +9.6% / +11.4% | +9.4% / +12.2% |
| Github Events (min) | +23.2% / +30.9% | +32.6% / +40.7% | +18.9% / +23.2% |
| Github Events (pretty) | +20.2% / +24.0% | +29.8% / +32.3% | +16.4% / +18.6% |
| Google Maps (min) | +13.1% / +16.1% | +15.0% / +13.6% | −3.7% / −1.3% |
| Google Maps (pretty) | +12.5% / +14.1% | +10.4% / +9.1% | +2.9% / +1.4% |
| Instruments (min) | +15.0% / +20.4% | +12.7% / +10.2% | +7.3% / +15.3% |
| Instruments (pretty) | +17.6% / +19.7% | +8.9% / +7.5% | +1.4% / +5.0% |
| Marine IK (min) | +155.2% / +171.6% | +11.6% / +18.9% | +23.5% / +25.4% |
| Marine IK (pretty) | +139.9% / +154.8% | +13.6% / +17.0% | +23.7% / +23.8% |
| Random (min) | +14.0% / +17.7% | +15.2% / +13.8% | +8.6% / +8.5% |
| Random (pretty) | +14.2% / +17.9% | +11.5% / +12.0% | +9.4% / +10.2% |
| Twitter (min) | +29.1% / +36.3% | tie / +2.2% | −5.6% / tie |
| Twitter (pretty) | +26.9% / +33.1% | −2.2% / +4.8% | −1.0% / tie |

### 9.5 Documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +46.2% / +62.4% | +83.7% / +103.0% | +59.3% / +76.2% |
| Apache Builds (pretty) | +38.9% / +55.4% | +73.1% / +94.6% | +58.0% / +71.9% |
| Canada (min) | +150.6% / +192.6% | +17.0% / +22.7% | +18.0% / +21.7% |
| Canada (pretty) | +160.2% / +188.7% | +16.7% / +17.0% | +19.2% (n/c) / +18.1% |
| CitmCatalog (min) | +70.6% / +73.6% | +109.3% / +119.3% | +102.7% / +101.8% (n/c) |
| CitmCatalog (pretty) | +65.4% / +69.5% | +98.4% / +100.3% | +89.2% / +91.2% |
| Discord (min) | +340.0% / +399.1% | +400.5% / +422.1% | +304.8% / +347.3% |
| Discord (pretty) | +295.3% / +336.4% | +351.4% / +384.4% | +307.9% / +335.0% |
| Github Events (min) | +111.4% / +117.0% | +102.5% / +112.6% | +70.9% / +80.7% |
| Github Events (pretty) | +87.6% / +101.6% | +91.8% / +104.0% | +53.7% / +58.6% |
| Google Maps (min) | +17.7% / +16.9% | +32.7% / +33.3% | +7.6% / +7.5% |
| Google Maps (pretty) | +16.8% / +15.5% | +27.6% / +26.5% | +6.9% / +10.4% |
| Instruments (min) | +214.2% / +229.4% | +217.0% / +231.3% | +156.8% / +172.4% |
| Instruments (pretty) | +201.7% / +215.9% | +190.4% / +195.8% | +128.6% / +133.4% |
| Marine IK (min) | +163.7% / +170.5% | +85.7% / +98.4% | +92.0% / +103.0% (n/c) |
| Marine IK (pretty) | +159.6% / +163.5% | +80.6% / +80.3% | +81.5% / +87.3% |
| Random (min) | +104.9% / +119.0% | +123.9% / +149.2% | +67.8% / +74.1% |
| Random (pretty) | +98.8% / +114.8% | +99.3% / +119.2% | +55.8% / +63.0% |
| Twitter (min) | +199.9% / +223.5% | +170.8% / +177.5% | +104.9% / +118.8% |
| Twitter (pretty) | +185.4% / +205.4% | +144.0% / +162.0% | +101.3% / +108.2% |

### 9.6 Documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | −7.1% / +2.8% | +19.9% / +27.1% | +17.6% / +22.2% |
| Apache Builds (pretty) | −1.7% / −1.8% | +17.6% / +20.0% | +15.8% / +13.8% |
| Canada (min) | +48.4% / +47.8% | +22.4% / +21.5% | +25.8% / +23.3% |
| Canada (pretty) | +35.1% / +45.4% | +41.3% / +23.0% | +22.5% / +13.8% |
| CitmCatalog (min) | +22.6% / +22.2% | +27.2% / +26.4% | +33.7% / +30.0% |
| CitmCatalog (pretty) | +20.1% / +21.6% | +19.7% / +22.7% | +23.6% / +22.2% |
| Discord (min) | −1.7% / −6.6% | +5.7% / +3.9% | +7.3% / +7.0% |
| Discord (pretty) | −2.1% / +2.0% | +3.6% / +9.5% | +7.2% / +13.4% |
| Github Events (min) | +29.6% / +36.7% | +24.7% / +29.8% | +18.8% / +29.0% |
| Github Events (pretty) | +23.9% / +29.6% | +23.3% / +31.8% | +15.2% / +13.1% |
| Google Maps (min) | +29.5% / +33.4% | +3.3% / +7.2% | +20.1% / +13.0% |
| Google Maps (pretty) | +29.5% / +29.8% | +4.1% / +2.1% | +4.5% / −1.0% |
| Instruments (min) | +38.6% / +43.4% | +22.0% / +21.7% | +18.9% / +29.6% |
| Instruments (pretty) | +36.6% / +37.5% | +18.0% / +21.1% | +19.5% / +19.7% |
| Marine IK (min) | +20.4% / +22.3% | +23.5% / +27.0% | +41.5% / +43.4% |
| Marine IK (pretty) | +24.3% / +24.8% | +22.7% / +23.7% | +32.3% / +34.3% |
| Random (min) | +32.2% / +37.3% | +24.2% / +26.8% | +15.7% / +17.7% |
| Random (pretty) | +31.5% / +36.9% | +22.1% / +22.2% | +7.1% / +13.4% |
| Twitter (min) | +118.5% / +141.1% | +17.4% / +20.9% | +10.6% / +15.1% |
| Twitter (pretty) | +99.9% / +102.9% | +13.6% / +17.4% | +6.7% / +5.4% |

### 9.7 Documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +2.8% / −1.6% | +15.0% / +16.0% | +15.5% / +13.6% |
| Apache Builds (pretty) | tie / −3.0% | +11.0% / +15.4% | +7.7% / +12.0% |
| Canada (min) | +16.9% / +16.1% | +20.3% / +22.2% | +20.5% / +18.1% |
| Canada (pretty) | +24.2% / +23.7% | +16.5% / +18.7% | +19.6% / +19.4% |
| CitmCatalog (min) | +27.6% / +26.1% | +20.5% / +26.2% | +14.0% / +14.1% |
| CitmCatalog (pretty) | +31.4% / +26.6% | +22.7% / +25.6% | +7.3% / +5.9% |
| Discord (min) | +44.0% / +55.9% | +48.1% / +58.8% | +44.0% / +43.0% |
| Discord (pretty) | +42.2% / +51.8% | +39.6% / +49.9% | +30.9% / +36.3% |
| Github Events (min) | +72.4% / +81.1% | +86.6% / +89.8% | +53.0% / +64.0% |
| Github Events (pretty) | +64.0% / +72.2% | +64.1% / +64.3% | +43.9% / +47.7% |
| Google Maps (min) | +18.6% / +22.9% | +15.9% / +16.4% | −5.0% / −2.5% |
| Google Maps (pretty) | +18.2% / +21.3% | +12.4% / +14.7% | −3.7% / +1.1% |
| Instruments (min) | +63.9% / +74.8% | +63.4% / +65.4% | +54.2% / +62.2% |
| Instruments (pretty) | +60.9% / +60.5% | +45.1% / +46.0% | +47.8% / +50.0% |
| Marine IK (min) | +55.9% / +55.4% | +103.6% / +106.3% | +104.2% / +107.5% |
| Marine IK (pretty) | +50.1% / +48.1% | +62.4% / +62.7% | +72.2% / +71.6% |
| Random (min) | +58.8% / +65.5% | +39.5% / +42.4% | +21.2% / +25.1% |
| Random (pretty) | +52.7% / +57.1% | +33.2% / +42.4% | +18.9% / +18.9% |
| Twitter (min) | +114.6% / +123.2% | +37.4% / +37.2% | +17.3% / +20.2% |
| Twitter (pretty) | +102.2% / +110.8% | +42.3% / +41.1% | +11.0% / +11.8% |

### 9.8 Small documents, in order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +15.6% / +21.0% | +13.6% / +11.9% | +4.4% / +3.4% |
| Apache Builds (pretty) | +13.3% / +24.0% | +5.7% / +10.0% | +4.5% / +5.4% |
| Canada (min) | +144.4% / +172.7% | +15.8% / +20.9% | +19.7% / +23.0% |
| Canada (pretty) | +157.2% / +146.2% | +14.5% / +19.5% | +18.9% / +18.3% |
| CitmCatalog (min) | +24.5% / +30.3% | −2.2% / −1.7% | +5.1% / +8.5% |
| CitmCatalog (pretty) | +22.8% / +28.9% | −4.9% / −2.4% | +1.5% / +0.5% |
| Discord (min) | −38.9% / +35.3% | +3.1% / +15.3% | +9.4% / +6.5% |
| Discord (pretty) | +5.4% / +34.4% | +4.1% / +15.3% | +0.9% / +4.0% |
| Github Events (min) | +8.9% / +11.7% | +1.3% / +1.6% | −7.1% / −4.4% |
| Github Events (pretty) | +1.6% / +6.1% | −5.1% / +2.0% | −9.4% / −13.4% |
| Google Maps (min) | +15.2% / +16.8% | +18.4% / +17.6% | +5.8% / +4.1% |
| Google Maps (pretty) | +15.4% / +15.9% | +11.2% / +12.6% | +2.9% / +1.8% |
| Instruments (min) | +14.6% / +16.8% | +10.9% / +12.1% | +12.1% / +18.5% |
| Instruments (pretty) | +12.5% / +16.3% | +4.4% / +5.2% | +2.2% / +4.3% |
| Marine IK (min) | +144.4% / +184.1% | +31.1% / +35.1% | +29.1% / +32.7% |
| Marine IK (pretty) | +137.2% / +165.2% | +27.3% / +34.6% | +22.6% / +31.4% |
| Random (min) | +14.9% / +19.2% | +10.7% / +11.9% | +12.1% / +10.8% |
| Random (pretty) | +13.9% / +17.4% | +7.4% / +15.9% | +16.9% / +13.6% |
| Twitter (min) | +22.9% / +37.1% | +3.1% / tie | +0.3% / +0.3% |
| Twitter (pretty) | +18.6% / +31.5% | −2.6% / +0.6% | −5.1% / −2.4% |

### 9.9 Small documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +64.4% / +106.4% | +120.7% / +144.5% | +83.4% / +93.9% |
| Apache Builds (pretty) | +65.8% / +94.0% | +97.8% / +112.4% | +66.7% / +78.2% |
| Canada (min) | +136.6% / +164.1% | +19.2% / +20.0% | +19.6% / +23.4% |
| Canada (pretty) | +131.5% / +154.3% | +14.4% / +19.8% | +20.5% / +21.2% |
| CitmCatalog (min) | +78.8% / +91.2% | +103.0% / +114.9% | +85.7% / +88.2% |
| CitmCatalog (pretty) | +69.8% / +4.4% | +82.4% / +90.0% | +75.1% / +78.0% |
| Discord (min) | +287.9% / +367.5% | +356.3% / +434.9% | +265.2% / +310.9% |
| Discord (pretty) | +282.9% / +371.0% | +302.5% / +350.3% | +228.2% / +258.5% |
| Github Events (min) | +40.1% / +46.7% | +35.6% / +48.8% | +14.8% / +15.5% |
| Github Events (pretty) | +27.2% / +35.2% | +27.6% / +30.1% | +7.7% / +18.6% |
| Google Maps (min) | +17.4% / +18.6% | +37.1% / +38.1% | +13.5% / +7.6% |
| Google Maps (pretty) | +13.8% / +16.3% | +23.8% / +27.0% | +6.4% / +6.3% |
| Instruments (min) | +205.5% / +222.8% | +214.5% / +217.7% | +155.9% / +161.9% |
| Instruments (pretty) | +189.9% / +203.1% | +178.9% / +182.5% | +106.7% / +129.9% |
| Marine IK (min) | +136.1% / +150.0% | +95.0% / +98.3% | +77.7% / +77.3% |
| Marine IK (pretty) | +128.1% / +142.9% | +79.0% / +82.2% | +69.8% / +72.1% |
| Random (min) | +97.5% / +118.7% | +125.0% / +153.0% | +69.3% / +76.2% |
| Random (pretty) | +89.5% / +108.1% | +111.0% / +122.9% | +57.6% / +66.9% |
| Twitter (min) | +200.5% / +216.1% | +170.9% / +181.7% | +106.7% / +106.5% |
| Twitter (pretty) | +183.3% / +198.4% | +160.7% / +166.4% | +95.9% / +97.8% |

### 9.10 Small documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +30.0% / +41.1% | +30.3% / +21.6% | +23.0% / +25.6% |
| Apache Builds (pretty) | +26.9% / +32.6% | +22.8% / +27.2% | +17.5% / +11.4% |
| Canada (min) | +40.1% / +44.7% | +28.6% / +11.7% | +29.1% / +29.4% |
| Canada (pretty) | +48.9% / +49.4% | +27.2% / +25.2% | +11.6% / +12.0% |
| CitmCatalog (min) | +59.7% / +70.1% | +17.5% / +18.6% | +26.3% / +26.8% |
| CitmCatalog (pretty) | +47.5% / +65.1% | +18.1% / +19.4% | +21.4% / +19.9% |
| Discord (min) | +22.6% / +25.8% | +14.5% / +11.3% | +16.6% / +14.3% |
| Discord (pretty) | +18.7% / +19.5% | +7.1% / +10.4% | +7.9% / +9.5% |
| Github Events (min) | +34.3% / +39.1% | +16.6% / +22.9% | +18.4% / +17.5% |
| Github Events (pretty) | +25.0% / +35.5% | +17.6% / +19.0% | +9.9% / +5.8% |
| Google Maps (min) | +26.0% / +31.6% | +13.9% / +11.3% | +19.1% / +17.2% |
| Google Maps (pretty) | +25.3% / +23.9% | +12.4% / +7.1% | +6.3% / +0.7% |
| Instruments (min) | +50.4% / +57.6% | +28.4% / +32.0% | +15.8% / +15.7% |
| Instruments (pretty) | +50.0% / +48.6% | +23.9% / +22.1% | +12.6% / +15.8% |
| Marine IK (min) | +15.0% / +19.2% | +19.0% / +18.2% | +28.7% / +20.2% |
| Marine IK (pretty) | +29.2% / +26.7% | +25.8% / +28.8% | +26.8% / +29.3% |
| Random (min) | +31.8% / +37.6% | +29.1% / +31.6% | +14.4% / +20.2% |
| Random (pretty) | +30.4% / +38.5% | +21.1% / +27.6% | +10.1% / +8.3% |
| Twitter (min) | +84.3% / +96.6% | +18.1% / +20.9% | +3.7% / +3.7% |
| Twitter (pretty) | +73.4% / +84.7% | +26.7% / +28.9% | tie / +2.2% |

### 9.11 Small documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (min) | +21.2% / +24.7% | +28.1% / +38.6% | +23.8% / +19.2% |
| Apache Builds (pretty) | +18.0% / +20.5% | +19.5% / +20.0% | +16.6% / +7.3% |
| Canada (min) | +20.5% / +19.5% | +17.3% / +16.6% | +15.4% / +15.3% |
| Canada (pretty) | +27.6% / +28.4% | +18.5% / +17.1% | +18.1% / +14.8% |
| CitmCatalog (min) | +47.0% / +54.4% | +24.8% / +29.1% | +6.8% / +15.9% |
| CitmCatalog (pretty) | +45.3% / +46.3% | +23.9% / +22.7% | +11.0% / +1.7% |
| Discord (min) | +72.5% / +94.0% | +88.2% / +94.9% | +54.9% / +57.0% |
| Discord (pretty) | +70.1% / +85.7% | +63.6% / +59.6% | +42.2% / +41.3% |
| Github Events (min) | +62.1% / +76.3% | +80.4% / +78.7% | +33.7% / +39.3% |
| Github Events (pretty) | +44.2% / +57.5% | +55.3% / +45.9% | +39.9% / +39.5% |
| Google Maps (min) | +22.7% / +24.3% | +22.7% / +19.4% | +2.4% / tie |
| Google Maps (pretty) | +23.6% / +22.6% | +12.2% / +16.4% | −4.0% / −2.6% |
| Instruments (min) | +73.1% / +74.8% | +65.9% / +72.0% | +55.7% / +47.3% |
| Instruments (pretty) | +62.2% / +63.8% | +52.8% / +54.3% | +52.2% / +55.0% |
| Marine IK (min) | +51.2% / +58.7% | +85.3% / +93.2% | +73.8% / +75.2% |
| Marine IK (pretty) | +49.8% / +57.5% | +57.5% / +59.1% | +57.0% / +56.8% |
| Random (min) | +52.7% / +66.9% | +43.5% / +49.9% | +34.0% / +30.8% |
| Random (pretty) | +52.1% / +62.0% | +34.4% / +34.4% | +24.6% / +18.8% |
| Twitter (min) | +79.7% / +82.3% | +23.4% / +20.3% | +12.6% / +10.7% |
| Twitter (pretty) | +72.6% / +78.5% | +40.8% / +34.1% | +5.0% / −0.4% |

### 9.12 Streams

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 4-0-2 | 10-1-1 | 12-0-0 | 26-1-3 |
| Linux / Clang | 5-0-1 | 11-0-1 | 12-0-0 | 28-0-2 |
| Linux / GCC | 5-0-1 | 11-0-1 | 11-0-1 | 27-0-3 |
| **All** | **14-0-4** | **32-1-3** | **35-0-1** | **81-1-8** |

**Amazon Cellphones and Stream Formats:**

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Amazon Cellphones (NDJSON) | −19.7% | +17.6% | +10.0% |
| Large Amazon Cellphones (NDJSON) | −18.0% | +10.3% | −2.8% |
| Stream Formats Small (NDJSON) | +23.4% | +4.7% (n/c) | +2.9% |
| Stream Formats Small (comma) | +79.7% | +59.0% | +88.4% |
| Stream Formats Large (NDJSON) | +16.2% | −2.1% | +10.4% (n/c) |
| Stream Formats Large (comma) | +23.5% | +2.6% | +23.4% |

**Corpus record streams, in order:**

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (NDJSON) | −18.2% | +11.2% | +4.1% |
| Apache Builds (comma) | tie | +12.3% | +8.4% |
| CitmCatalog (NDJSON) | +6.9% | +0.4% | +7.4% |
| CitmCatalog (comma) | +15.4% | +14.5% | +27.1% |
| Google Maps (NDJSON) | +9.9% | +6.0% (n/c) | +4.0% |
| Google Maps (comma) | +18.6% | +9.6% | +8.2% |
| Instruments (NDJSON) | +45.3% | +23.9% | +16.6% |
| Instruments (comma) | +56.6% | +37.0% | +41.3% |
| Random (NDJSON) | +15.1% | +10.9% | +9.6% |
| Random (comma) | +18.2% | +15.5% | +22.7% |
| Twitter (NDJSON) | +32.1% | −2.1% | −6.8% |
| Twitter (comma) | +39.0% | +4.4% | +5.0% |

**Corpus record streams, keys in reverse order:**

| Test | MSVC | Linux Clang | Linux GCC |
|---|---|---|---|
| Apache Builds (NDJSON) | +4.4% | +21.4% | +9.9% |
| Apache Builds (comma) | +15.6% | +32.5% | +12.9% |
| CitmCatalog (NDJSON) | +30.8% | +51.6% | +41.4% |
| CitmCatalog (comma) | +42.1% | +77.0% | +66.0% (n/c) |
| Google Maps (NDJSON) | +14.5% (n/c) | +12.9% | −1.9% |
| Google Maps (comma) | +18.2% (n/c) | +15.9% | +5.1% (n/c) |
| Instruments (NDJSON) | +90.0% | +69.2% | +9.9% |
| Instruments (comma) | +107.3% | +78.9% | +34.1% |
| Random (NDJSON) | +110.7% | +102.2% | +45.3% |
| Random (comma) | +115.0% | +97.9% | +63.9% (n/c) |
| Twitter (NDJSON) | +220.2% | +184.2% | +113.9% |
| Twitter (comma) | +228.7% | +183.8% | +126.1% |

### 9.13 What the results show

- **Reverse order wins on every AVX-512 build.** Jsonifier won all 240 reverse results, 80-0-0 on each build. On the documents whose objects have many fields (Discord, Twitter, Instruments) the full-size margin runs from +101.3% (Twitter pretty, Linux/GCC, fresh) to +422.1% (Discord min, Linux/Clang, reused), and the small-document margin from +95.9% to +434.9%.
- **simdjson's AVX-512 kernel does not close the reverse-order gap.** On MSVC, simdjson reads Discord Reverse (pretty, fresh) at 170.9 MiB/s and Jsonifier at 675.6 MiB/s; on Linux/Clang the figures are 206.1 and 930.0 MiB/s. simdjson's rescans are bound by how many keys it walks, not by how fast stage 1 runs, so a wider stage-1 kernel cannot shorten them.
- **Sparse reverse reads stay a strength.** Jsonifier won 114 of the 120 full-size sparse-reverse results (1 tie, 5 losses) and 116 of the 120 small ones (1 tie, 3 losses). Linux/Clang lost none of its 80 sparse-reverse results. The full-size losses are Apache Builds on MSVC, reused (−1.6% minified, −3.0% prettified), and Google Maps on Linux/GCC (minified −5.0% fresh and −2.5% reused, prettified −3.7% fresh); the tie is prettified Apache Builds on MSVC (fresh). The small losses are all on Linux/GCC: prettified Google Maps Small (−4.0% fresh, −2.6% reused) and prettified Twitter Small (reused, −0.4%); the tie is minified Google Maps Small on the same build (reused).
- **Linux/Clang loses mostly on in-order reads.** It went 316-2-12 and won all 80 of its reverse results. 10 of its 12 losses are in-order reads: 4 at full size (CitmCatalog minified fresh, −1.8%, and prettified in both runs, −1.4% and −1.3%, and prettified Twitter fresh, −2.2%) and 6 small (CitmCatalog Small in both forms and both runs, −1.7% to −4.9%, prettified Github Events Small and prettified Twitter Small, both fresh, −5.1% and −2.6%). The other 2 are String POD.
- **Linux/GCC holds the most AVX-512 losses:** 17 of the 38. 10 of them are in-order reads (4 at full size, 6 small), against none for the GCC 16.2.1 build of §7 on the 14900KF. Google Maps accounts for 8 of the 17, Twitter for 5 and Github Events Small for 4. Read in order at full size, Linux/GCC lost minified Google Maps in both runs (−3.7% and −1.3%) and Twitter in both forms fresh (−5.6% minified, −1.0% prettified), tying both reused. Its largest losses are prettified Github Events Small read in order (−9.4% fresh, −13.4% reused). Twitter wins by wide margins when read in reverse on this build (+101.3% and more), so the gap is in reading in order, not in field lookup. Because this build differs from §7's in compiler version as well as CPU, these results alone do not say which of the two is responsible.
- **String POD loses on Linux/Clang in both runs** (−15.9% fresh, −17.5% reused) and wins on MSVC and Linux/GCC in both runs (+5.8% to +22.2%). The other four POD tests won on all three builds (+22.6% to +185.6%).
- **MSVC losses are sparse reads of Apache Builds and Discord, plus one outlier.** MSVC lost 9 of its 330 single-document results. 8 are full-size sparse reads: Apache Builds read in order (minified fresh, −7.1%, prettified in both runs, −1.7% and −1.8%) and in reverse (2, reused, −1.6% and −3.0%), and Discord read in order (minified −1.7% fresh and −6.6% reused, prettified fresh −2.1%). The ninth, and the largest AVX-512 loss, is minified Discord Small read in order with fresh output objects (462 against 757 MiB/s, −38.9%, converged); reused, Jsonifier wins the same test by +35.3% (1,374 against 1,015 MiB/s), so the gap is confined to the fresh run. Its one tie is prettified Apache Builds read sparse in reverse (fresh).
- **Streams:** Jsonifier won 14 of the 18 Amazon Cellphones and Stream Formats results, including Stream Formats Large on MSVC by +16.2% (NDJSON) and +23.5% (comma-separated); MSVC lost Amazon Cellphones (−19.7%) and Large Amazon Cellphones (−18.0%), Linux/Clang lost Stream Formats Large as NDJSON (−2.1%), and Linux/GCC lost Large Amazon Cellphones (−2.8%). MSVC went 26-1-3, also losing Apache Builds read in order as NDJSON (−18.2%) and tying it comma-separated; Linux/Clang went 28-0-2, also losing Twitter read in order as NDJSON (−2.1%); Linux/GCC went 27-0-3, also losing Twitter read in order as NDJSON (−6.8%) and Google Maps read in reverse as NDJSON (−1.9%). Twitter read in reverse wins on all three builds in both forms (+113.9% to +228.7%).
- **Convergence on the cloud runners was close to §6's.** 2 of MSVC's 330 single-document results and 2 of its 30 streaming results did not converge, against 2 and 0 for the MSVC build of §6; Linux/Clang left 0 and 2 unconverged, and Linux/GCC 3 and 4.

## 10. Limitations

- **macOS/Clang and Linux/Clang hold most single-document losses:** 13 and 12 of the 34, against 5 on macOS/GCC and 2 each on MSVC and Linux/GCC. The largest single losses are Linux/Clang's String POD test (−26.8% fresh, −32.4% reused), the largest x86 losses, then macOS/Clang's prettified Canada Small read sparse in reverse (fresh, −26.8%) and minified Canada Small read sparse (fresh, −15.0%).
- **Number-heavy documents hold most of the losses.** CitmCatalog, Canada and Marine IK account for 19 of the 34: CitmCatalog 7 (4 on macOS/Clang, 2 on Linux/Clang, 1 on macOS/GCC), Canada 6 (4 on Linux/Clang, 2 on macOS/Clang) and Marine IK 6 (2 each on MSVC, Linux/Clang and macOS/GCC). The other 15 are String POD 4, Instruments 4, Google Maps 4, and Github Events, Apache Builds and Twitter 1 each.
- **Linux/GCC loses only String POD.** Both of its losses are the String POD test; every one of its document reads wins.
- **Small documents on macOS/Clang carry many of the losses.** 14 of the 34 losses are small documents (8 on macOS/Clang, 2 each on MSVC, Linux/Clang and macOS/GCC, none on Linux/GCC). At 5 KiB per document, Jsonifier's fixed per-parse cost weighs more (§7.11), and it is the next target.
- **No streaming losses.** The one streaming non-win is a tie, Stream Formats Small (NDJSON) on macOS/GCC.
- **Some results did not converge.** 20 of the 1,650 single-document results did not converge: 11 on macOS/Clang, 6 on macOS/GCC, 2 on Windows/MSVC and 1 on Linux/Clang. 8 of the 150 streaming results did not converge: 6 on macOS/GCC and 2 on macOS/Clang. Linux/GCC converged on every single-document and streaming result.
- **The AVX-512 builds ran on shared cloud runners.** §9's three builds used an AMD EPYC 9V45 on shared virtual machines, an older GCC version than §6 and different operating-system images, so their results cannot be set directly against §7's to isolate the effect of AVX-512. 5 of their 990 single-document and 8 of their 90 streaming results did not converge. Linux/GCC lost 17 of its 330 AVX-512 single-document results, most of them on Google Maps and Twitter, against 2 for the Linux/GCC build of §7.
- **The thresholds were tuned on this suite.** *T* was selected by sweeping {2, 4, 8, 16} on the full-size benchmarks, before the wrap gate, the key trail and the small documents were added, and MSVC was not swept. The wrap count of 2, the trail capacity of 16 and the direction score's limits (engage at 4, saturate at 8) were not swept.
- **Comma-separated streams still walk each document up front.** The local boundary rule in §8.2 only holds for whitespace-delimited streams, so comma mode finds each document's end with a depth walk before handing it out, and the caller then walks the same structurals again (§8.2 gives the cost). The rule also assumes the input is valid: inside a malformed container, two adjacent values with no separator would be split into separate documents, and the reader would then report the errors. Reverse reads still pay a walk from the first key to the end of the object when the stream advances, the same walk an up-front boundary pass would pay when handing the document out.
- **Streams were compared unthreaded and fresh only.** simdjson can run stage 1 for the next window on a second thread; Jsonifier has no threaded mode, so §8 compares both single-threaded. The streaming tests also have no reused-output variant.
- **A known inefficiency remains in the miss path.** A lookup for a key that doesn't exist still ends with a full escape-aware rescan of the object, even after the object is indexed. It does not affect correctness and is a candidate for follow-up work.

## 11. Conclusion

A schema-free, tape-driven parser can match simdjson On Demand on its home ground and beat it outright once the access pattern stops being strictly forward. `jsonifier::generic` keeps On Demand's shape and relaxes its single-use restriction. Four pieces make up the design:

- a stage-1 reader that writes a lone scalar or string straight to the tape and classifies a short final remainder with narrower registers;
- a shared forward cursor, so reads in document order stay cheap;
- zero-copy strings with a fixed-slot arena;
- a SIMD field index that is only built once an object has shown it needs one.

Across 1,650 single-document results on five builds, covering full-size and small documents, each read into both freshly allocated and reused output objects, Jsonifier won 1,607, tied 9 and lost 34. On reverse reads it won 398 of 400 at both sizes, and on Windows/MSVC it lost 2 of its 330 single-document results, both minified Marine IK Small read sparse. Reusing the output objects speeds up both libraries and leaves the verdicts largely unchanged (801-7-17 fresh, 806-2-17 reused). The main remaining targets are the number-heavy documents (CitmCatalog, Canada and Marine IK, with 19 of the 34 losses), small documents on macOS/Clang, and the String POD test on Linux/Clang.

The design also carries over to streams. Because each streamed document is an ordinary `generic::generic_document<false>` bound to the parser's shared cursor, `iterateMany` needed no new reading machinery, only windowing and document boundaries. Letting the reader's own cursor report where each document ended removes the up-front boundary pass for whitespace-delimited streams. Across 150 streaming results, Jsonifier won 149 and tied 1, and it won all 120 corpus record-stream results. The one non-win is Stream Formats Small (NDJSON) on macOS/GCC, a tie.

The lead holds against simdjson's own AVX-512 kernel. On three AVX-512 builds, Jsonifier won 945 of 990 single-document results, tied 7 and lost 38, won all 240 reverse results, and won 81 of 90 streaming results; a wider stage 1 does not shorten simdjson's rescans. On those builds the targets are in-order reads under Clang and GCC, which hold 20 of their 29 losses, and sparse reads of Apache Builds and Discord under MSVC, which hold 8 of that build's 9.

The main engineering lesson is in §5: an index over the whole document made the target workload 2.1–2.4x *slower*. Make the in-order read cost nothing, and only pay for an index on objects whose access pattern shows it is needed.

## 12. Dedication

This paper is dedicated to the author's Little Buddy.

## References

1. simdjson. https://github.com/simdjson/simdjson
2. Nihilai Collective Corp. "Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier." Nihilai Collective Corp, 2026.
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
