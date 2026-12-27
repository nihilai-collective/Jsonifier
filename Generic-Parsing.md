# Schema-Free, On Demand: Generic JSON Parsing in Jsonifier

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

---

## Abstract

Jsonifier's two earlier papers were about parsing JSON into known types. If the parser knows the shape of the document at compile time, it can read in a single pass and skip building a structural tape. This paper covers the opposite case: **schema-free parsing**, where the caller walks a document of unknown shape and reads only the values it wants. That is the workload simdjson's On Demand API was built for, and the one where a structural index is actually worth building.

`jsonifier::generic` is a lazy, tape-driven parser. Its API is shaped like simdjson On Demand, but it relaxes one restriction: a value can be read more than once. This paper describes the design choices that let it match or beat On Demand on its own ground:

- a stage-1 reader that writes a lone scalar or string straight to the tape and classifies a short final remainder with narrower registers;
- a forward cursor that assumes reads happen in document order;
- zero-copy string extraction;
- a SIMD field index that is only built for objects that are actually being read out of order.

The benchmark suite reads every document four ways: every field in order, every field with each object's keys in reverse, a sparse subset of fields in order, and that subset in reverse. Each document is read both at full size and as a small (≤5 KiB) copy, and every single-document test runs twice: once filling freshly allocated output objects on every iteration, and once reusing the same cleared output objects, whose buffers keep their capacity. Across five AVX2 and NEON builds, Jsonifier won 1,889 of 1,950 single-document results against simdjson On Demand, tied 33 and lost 28. On reverse-order reads it won 478 of 480.

The same parser also reads streams of many documents, such as NDJSON or comma-separated records, through `iterateMany`, the counterpart of simdjson's `iterate_many` (§8). Across the same five builds, on 34 streaming tests, Jsonifier won 166 of 170 results, tied 2 and lost 2.

The whole suite was also run on six AVX-512 builds, three on an AMD EPYC 9V45 and three on Intel Xeons, against simdjson's own AVX-512 kernel (§9). There Jsonifier won 2,280 of 2,340 single-document results, tied 20 and lost 40, won 573 of 576 reverse-order results, and won 192 of 204 streaming results.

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
- The leftover bytes at the end of the document are read as one more full register: a masked load on AVX-512, and elsewhere a register that ends at the last byte of the document, with the bytes already scanned shifted out of the mask.

Every string is checked for valid UTF-8 on both getters, but only strings that contain non-ASCII bytes pay for it. The view getter notes non-ASCII bytes while it looks for the closing quote and validates the string only if it saw any. The `std::string` getter does the same while it copies: pure-ASCII strings are copied and nothing more, and a string with non-ASCII bytes is validated once its closing quote is found. Strings that cannot be copied directly this way fall back to the library's shared bounded copier, which on AVX-512 validates each register as it unescapes and copies it, and on AVX2 and NEON validates the string's bytes before copying them.

Strings that do contain escapes are decoded into an arena. Each string's byte offset in the input maps to a fixed slot in the arena, so decoding the same value twice yields the same view. Earlier designs let the arena wrap around, which could overwrite views the caller still held; the fixed slots remove that failure.

**A GCC pitfall.** With `-funroll-loops`, GCC unrolls an un-peeled SIMD scan loop into a long prologue that runs even for short strings, which are most of the strings in the suite. The fix is to peel the first iteration by hand and handle the tail with a single extra register, as described above.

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

*The "no index" and "index after 16 skipped keys" columns come from one A/B run and the "whole-doc index" column from another; each value is the median of 3 rounds, built with the CI flags. The "vs simdjson" column compares the "index after 16 skipped keys" build against simdjson in that same run. This A/B and the sweep in §5.4 were run while the design was being worked out, on an earlier version of the suite whose documents included Random, which is not in the corpus of §6.*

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

- **A key trail per object.** The first lookup on an object scans forward from the cursor as in §3.4. When that scan misses, the object starts a trail instead of a plain wrap-around scan: it walks its keys from the start, records each key's tape offset in a 16-entry buffer, and compares as it goes. The buffers belong to the document, not to the handle: there are eight, picked by the object's depth, and each remembers which object filled it, so a handle whose buffer has since been taken over by another object starts its trail again. Later lookups compare against the recorded offsets first, without skipping any values, and extend the trail only when the key has not been seen yet. An object with more than 16 keys overflows the trail and falls back to scan-and-wrap and the field index above; the trail also handles escaped keys by decoding only the recorded keys that contain an escape.
- **A direction score per document.** The document keeps one saturating counter from 0 to 8. A lookup that lands before the point where it resumed adds one, and one that lands ahead of it subtracts one. At 4 or more, a resumed lookup searches the part of the object before the cursor first and only then scans forward, so a reader that consistently asks for keys in reverse no longer pays a failed forward scan per lookup. Reads in document order keep the score at 0 and never take this path.

The trail and the field index therefore split objects by size rather than overlap. An object with at most 16 keys stays on its trail: it never wraps, so it never counts toward the two-wrap gate of §5.5 and never reaches the index, whatever *T* is. Only an object that overflows the trail falls back to scan-and-wrap, and only then do its wraps and skipped keys count toward the gate. In the measured code the index thus serves only objects with more than 16 keys, and *T* acts as a floor within that group. The §5.4 sweep ran before the trail existed, which is when *T* = 8 could still index objects of 9 to 16 keys.

## 6. Methodology

- **Harness:** Json-Performance [5], branch `generic-parsing-main`, using the adaptive-sampling benchmark stage.
- **Tests:** 5 POD tests, plus 12 documents (Apache Builds, Canada, CitmCatalog, Discord, Github Events, Google Maps, Instruments, Marine IK, Mesh, Semantic Scholar, Twitter and Update Center) each run in minified and prettified form under four access patterns, at two sizes. Every document test runs twice (see *Allocation* below), as does the String POD test; the other four POD tests have no buffers to reuse and run once. That gives 198 single-document results per build at full size and another 192 for the small documents.
  - **In order:** every field, keys requested in document order.
  - **Reverse:** every field, with every object's keys requested in reverse document order.
  - **Sparse:** a few fields from each record of the document's main arrays (for example a status's text, retweet count and user screen name in Twitter, or each performance's id, start and venue code in CitmCatalog); every other value is skipped by each library.
  - **Sparse reverse:** the same subset, requested in reverse document order.
- **Document sizes:** the full-size tests read the corpus documents as they are (from 11.8 KB for Google Maps up to 8.6 MB for Semantic Scholar, minified). The *Small* tests read a truncated copy of each document: every array, and every object keyed by numbers, is cut to the same number of elements, and that number is the largest one that keeps the minified document at or under 5 KiB. The prettified small documents are the same values printed with indentation. Small documents put more weight on per-document setup, stage 1's fixed costs and the first lookups into each object, and less on steady-state throughput.
- **Allocation: fresh and reused.** Every document test, and String POD, runs twice for both libraries. In the **fresh** run, each iteration fills a newly constructed output struct, so every string, vector and nested object it holds is allocated again on every parse. In the **reused** run (`(Reused)` in the harness), one output struct lives across iterations and is cleared before each one, so its strings and vectors keep their capacity and the parse writes into buffers that are already allocated. In both runs each library keeps one parser for the whole test, so its tape, string buffer and other internal buffers are reused, as a long-running application would reuse them. The streaming tests (§8) run fresh only.
- **Readers:** the reverse and sparse readers are hand-written mirrors of the in-order readers. Both libraries fill the same structs through the same field-by-field traversal. The in-order and sparse readers use each library's ordered lookup (`findField`, `find_field`), and the reverse and sparse-reverse readers use its unordered lookup (`findFieldUnordered`, `find_field_unordered`).
- **Correctness:** the stage-1 structural tape Jsonifier builds for each of 29 full-size single-document inputs (the 12 documents in both forms and the 5 POD inputs) was compared position by position with simdjson's, read directly from upstream simdjson's internal stage-1 parser after `stage1()`, with no fork or patch. All 4,312,236 positions match on each of the 5 AVX2 and NEON builds (`correctness-validation-main`, Jsonifier `0dbf0aa`, December 27, 2026) and on the 3 AVX-512 builds (`correctness-validation-avx512-main`, Jsonifier `7a2065d`, December 26, 2026), all against simdjson `75070390e`. The tape checks ran on cloud-hosted CI runners, not on the benchmark hosts: their Linux builds report cloud kernels (`7.0.0-1024-azure`, and `7.0.0-1021-aws` for the AVX-512 Linux/GCC check), and the harness does not record their CPU model. Their compilers are the benchmark builds', except that Linux/GCC is 16.2.0 there against 16.2.1 on the 14900KF.
- **Convergence:** a result counts as converged only if its retained epoch meets the RSE and mean-shift limits; non-converged results stay in the tallies and are marked (n/c) in the tables. 119 of the 1,950 single-document results and 38 of the 170 streaming results did not converge, almost all of them on macOS (see §10). The x86 builds used RSE < 5% and shift < 2.5%. The NEON builds ran on virtualized Apple M1 hosts and used RSE < 10% and shift < 5%.
- **Integer parsing:** on every build except Windows/MSVC, Jsonifier reads integers with a SWAR parser ported from void-numerics, which consumes digits in 8-, 4-, 2- and 1-byte chunks instead of one at a time. The MSVC build uses an unrolled, bounds-checked digit parser instead. On the same CPU, Jsonifier reads Int64 at 677.8 MiB/s under MSVC against 686.7 MiB/s under Linux/Clang, and Uint64 at 629.7 against 689.4 MiB/s; simdjson reads Int64 at 383.7 against 397.4 MiB/s and Uint64 at 360.0 against 389.1 MiB/s.
- **Builds:**

| Build | Stage-1 kernel | Converged, full size | Converged, small | Converged, total |
|---|---|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 197 / 198 | 192 / 192 | 389 / 390 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 197 / 198 | 192 / 192 | 389 / 390 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 198 / 198 | 192 / 192 | 390 / 390 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 162 / 198 | 172 / 192 | 334 / 390 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 165 / 198 | 164 / 192 | 329 / 390 |

Every build ran Jsonifier `0dbf0aa` and simdjson `75070390e`. Linux/Clang, Linux/GCC and macOS/Clang ran BenchmarkSuite `e9bab72`, and Windows/MSVC and macOS/GCC ran `0f2e7b7`. Each build compiles one stage-1 tier, chosen at configure time (§3.5), and the table lists the kernel each build ran. The x86 builds ran on an Intel Core i9-14900KF. The builds ran on December 26 and 27, 2026, and the results were published to `generic-parsing-main`.

## 7. Results

The percentages below are Jsonifier's throughput relative to simdjson On Demand. "tie" means Welch's t-test could not separate the two; "(n/c)" marks a value that did not converge, and it stays in the tallies. In the per-test tables, each cell gives the **fresh** result first and the **reused** result second; a POD cell with one value ran fresh only.

### 7.1 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / Clang | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 197-0-0 |
| Linux / GCC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 24-0-0 | 23-0-1 | 22-0-2 | 193-1-3 |
| macOS / GCC | 5-0-0 | 23-1-0 | 24-0-0 | 20-1-3 | 21-3-0 | 22-0-2 | 24-0-0 | 19-5-0 | 22-2-0 | 180-12-5 |
| macOS / Clang | 5-0-0 | 23-1-0 | 24-0-0 | 21-2-1 | 24-0-0 | 24-0-0 | 23-1-0 | 20-0-4 | 23-0-1 | 187-4-6 |
| **All** | **25-0-0** | **118-2-0** | **120-0-0** | **113-3-4** | **117-3-0** | **117-1-2** | **119-1-0** | **110-5-5** | **115-2-3** | **954-17-14** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| Linux / Clang | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-0-0 |
| Linux / GCC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 192-0-1 |
| macOS / GCC | 1-0-0 | 23-1-0 | 24-0-0 | 21-2-1 | 21-3-0 | 24-0-0 | 23-0-1 | 20-2-2 | 19-3-2 | 176-11-6 |
| macOS / Clang | 1-0-0 | 22-1-1 | 24-0-0 | 22-0-2 | 24-0-0 | 24-0-0 | 24-0-0 | 21-2-1 | 19-2-3 | 181-5-7 |
| **All** | **5-0-0** | **117-2-1** | **120-0-0** | **115-2-3** | **117-3-0** | **120-0-0** | **119-0-1** | **113-4-3** | **109-5-6** | **935-16-14** |


Each cell is wins-ties-losses.

Across all 1,950 single-document results (119 of them did not converge; see §10), Jsonifier won 1,889, tied 33 and lost 28: 954-17-14 with fresh output objects and 935-16-14 with reused ones.

- **Reverse order is almost all wins at both sizes.** Across fresh and reused runs, Jsonifier won all 240 full-size reverse results and 238 of the 240 small ones. The two exceptions are both minified small documents on macOS: a loss on Semantic Scholar Small under GCC (reused, −33.2%) and a tie on Google Maps Small under Clang (fresh).
- **Windows/MSVC and Linux/Clang won all 390 of their single-document results,** and Linux/GCC went 385-1-4. The two macOS builds went 356-23-11 (GCC) and 368-9-13 (Clang), and they hold 24 of the 28 losses.
- **Reusing the output objects helps both libraries and changes few verdicts.** Comparing each test's reused run with its fresh run, the median speedup from reuse is 7.7–16.5% for Jsonifier and 6.6–11.4% for simdjson, depending on the build. Jsonifier's margin over simdjson moves by a median +1.0 percentage points on macOS/Clang, +1.9 on Linux/Clang, +2.3 on Linux/GCC, +4.9 on MSVC and +5.0 on macOS/GCC. On MSVC, Discord Reverse (min) goes from +186.6% to +230.6%, and Apache Builds (min) from +18.1% to +24.8%.

### 7.2 POD tests

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Bool | +74.4% | +34.6% | +85.7% | +9.2% | +79.1% |
| Double | +60.1% | +51.7% | +57.3% | +58.0% | +66.1% |
| Int64 | +76.6% | +72.8% | +104.6% | +96.3% (n/c) | +70.0% |
| String | +23.3% / +120.8% | +51.9% / +83.2% | +42.4% / +79.3% | +127.8% / +260.8% | +33.8% / +52.0% (n/c) |
| Uint64 | +74.9% | +77.2% | +116.6% | +119.6% | +359.8% |

### 7.3 Documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +18.1% / +24.8% | +21.2% / +29.1% | +28.1% / +37.5% | +54.3% / +97.9% | +59.0% / tie |
| Apache Builds (pretty) | +14.9% / +23.3% | +18.4% / +25.3% | +23.8% / +31.7% | +17.3% / +67.4% | +37.3% / +31.6% |
| Canada (min) | +46.1% / +57.0% | +8.2% / +10.0% | +17.9% / +20.2% | +22.0% (n/c) / +19.8% | +36.8% / +51.8% |
| Canada (pretty) | +45.2% / +51.5% | +7.2% / +9.1% | +18.2% / +22.4% | +62.0% (n/c) / +73.3% (n/c) | +41.8% / +11.7% (n/c) |
| CitmCatalog (min) | +9.9% / +18.2% | +25.2% / +25.9% | +16.0% / +18.4% | +3.7% / tie (n/c) | +7.5% / +11.2% |
| CitmCatalog (pretty) | +10.2% / +19.1% | +19.9% / +20.7% | +13.3% / +16.2% | +10.1% / +48.6% | +14.1% / +13.0% |
| Discord (min) | +25.3% / +38.1% | +36.7% / +52.2% | +35.6% / +48.0% | +40.6% / +56.0% | +40.8% / +50.6% |
| Discord (pretty) | +23.8% / +35.5% | +27.1% / +41.6% | +25.1% / +34.1% | +49.0% / +53.7% | +26.3% / +29.4% |
| Github Events (min) | +20.8% / +32.8% | +37.6% / +45.1% | +30.9% / +40.0% | +61.5% / +83.5% | +55.2% / +33.4% |
| Github Events (pretty) | +18.5% / +26.5% | +29.9% / +36.8% | +24.4% / +30.8% | +41.2% / +46.6% (n/c) | +55.1% (n/c) / +60.0% |
| Google Maps (min) | +27.3% / +31.4% | +28.3% / +32.4% | +27.5% / +29.8% | +34.7% / +44.7% | +15.7% / +21.5% |
| Google Maps (pretty) | +33.9% / +42.8% | +24.0% / +26.2% | +17.9% / +18.2% | +17.6% / +25.0% | +11.8% / −8.5% |
| Instruments (min) | +30.0% / +33.5% | +36.5% / +40.2% | +25.1% / +27.3% | +24.3% / +55.0% | +22.1% / +18.8% (n/c) |
| Instruments (pretty) | +21.7% / +26.2% | +29.6% / +30.7% | +20.4% / +21.5% | +9.0% / +24.0% | +6.0% / +4.8% |
| Marine IK (min) | +23.0% / +22.7% | +8.1% / +8.2% | +4.9% / +3.7% | tie (n/c) / +22.6% (n/c) | +20.7% / +22.9% |
| Marine IK (pretty) | +23.3% / +24.5% | +6.2% / +6.6% | +8.7% / +8.6% | +21.0% / +42.1% | +24.3% / +20.6% |
| Mesh (min) | +36.4% / +31.8% | +26.7% / +24.1% | +28.8% / +27.3% | +92.1% / +43.1% | +44.5% / +33.5% |
| Mesh (pretty) | +33.7% / +28.6% | +23.5% / +19.6% | +23.6% / +21.7% | +24.2% (n/c) / +53.2% | +24.9% / +34.9% |
| Semantic Scholar (min) | +12.3% / +16.4% | +8.0% / +12.6% | +11.3% / +16.3% | +19.1% (n/c) / +25.0% | +19.1% / +29.4% |
| Semantic Scholar (pretty) | +11.1% / +17.9% | +8.7% / +8.9% | +8.2% / +11.9% | +14.3% (n/c) / +16.6% | +15.9% / +18.5% |
| Twitter (min) | +31.0% / +40.7% | +21.0% / +27.1% | +12.3% / +22.2% | +36.4% / +37.4% | +18.7% (n/c) / +34.6% (n/c) |
| Twitter (pretty) | +28.9% / +36.8% | +4.6% / +13.1% | +7.2% / +22.6% | +26.7% / +48.4% | +20.8% / +59.3% (n/c) |
| Update Center (min) | +16.5% / +22.3% | +15.1% / +19.0% | +12.7% / +16.3% | +36.8% / +43.8% | tie / +12.0% |
| Update Center (pretty) | +12.4% / +14.9% | +11.5% / +13.1% | +6.5% / +7.9% | +24.6% (n/c) / +27.5% | +72.5% / +34.8% |

### 7.4 Documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +40.7% / +55.9% | +57.3% / +78.9% | +58.8% / +78.3% | +75.1% / +153.4% | +60.5% (n/c) / +77.8% |
| Apache Builds (pretty) | +35.1% / +48.8% | +53.9% / +69.7% | +56.6% / +73.5% | +72.3% / +62.2% | +69.9% / +88.6% |
| Canada (min) | +46.3% / +52.5% | +11.2% / +11.5% | +19.9% / +23.3% | +33.8% (n/c) / +51.8% | +47.0% (n/c) / +53.1% |
| Canada (pretty) | +44.6% / +52.4% | +11.0% / +11.7% | +22.2% / +27.4% | +49.2% / +56.3% | +42.2% (n/c) / +36.8% |
| CitmCatalog (min) | +43.4% / +44.2% | +62.1% / +66.8% | +61.3% / +66.5% | +84.8% (n/c) / +44.6% | +85.5% / +81.2% |
| CitmCatalog (pretty) | +45.3% / +44.4% | +59.2% / +62.5% | +58.4% / +62.5% | +72.8% (n/c) / +74.1% | +79.5% / +77.3% |
| Discord (min) | +186.6% / +230.6% | +278.3% / +318.0% | +254.8% / +288.1% | +328.0% / +358.1% | +362.4% / +485.3% |
| Discord (pretty) | +183.7% / +217.8% | +242.7% / +271.4% | +231.8% / +254.6% | +242.0% / +436.6% | +331.2% / +328.2% |
| Github Events (min) | +82.6% / +107.8% | +109.5% / +127.3% | +97.3% / +112.5% | +101.5% / +118.6% (n/c) | +182.5% (n/c) / +179.6% (n/c) |
| Github Events (pretty) | +75.2% / +92.5% | +87.7% / +102.5% | +79.1% / +90.7% | +83.7% / +92.4% | +143.9% / +152.9% |
| Google Maps (min) | +21.0% / +23.7% | +17.7% / +19.0% | +10.2% / +11.0% | +64.8% / +43.8% | +20.2% / +18.4% |
| Google Maps (pretty) | +16.1% / +17.1% | +11.8% / +16.0% | +4.4% / +5.4% | +29.0% (n/c) / +25.4% | +10.2% / +28.6% |
| Instruments (min) | +174.2% / +187.6% | +190.8% / +192.0% | +147.1% / +153.3% | +115.8% / +147.6% | +251.2% (n/c) / +249.7% |
| Instruments (pretty) | +162.1% / +173.6% | +169.5% / +173.1% | +118.7% / +124.2% | +124.3% / +133.2% | +209.6% / +203.5% |
| Marine IK (min) | +67.1% / +70.8% | +53.8% / +57.8% | +53.5% / +57.3% | +106.8% (n/c) / +87.3% (n/c) | +126.6% (n/c) / +98.4% (n/c) |
| Marine IK (pretty) | +67.7% / +71.5% | +54.2% / +56.6% | +58.9% / +58.6% | +85.5% / +117.8% (n/c) | +127.2% (n/c) / +132.5% (n/c) |
| Mesh (min) | +66.9% / +65.8% | +66.8% / +66.1% | +67.2% / +67.1% | +101.9% / +88.5% | +110.2% / +86.9% |
| Mesh (pretty) | +65.1% / +60.9% | +62.4% / +61.1% | +63.0% / +63.3% | +72.2% / +90.9% | +90.1% / +58.3% |
| Semantic Scholar (min) | +31.5% (n/c) / +39.4% | +36.8% / +43.4% | +32.0% / +38.2% | +28.9% / +65.4% (n/c) | +31.9% (n/c) / +79.5% (n/c) |
| Semantic Scholar (pretty) | +25.5% / +31.9% | +30.3% (n/c) / +36.1% | +23.4% / +28.1% | +20.7% / +27.5% (n/c) | +50.2% / +34.4% (n/c) |
| Twitter (min) | +141.2% / +158.0% | +135.6% / +146.4% | +109.0% / +116.5% | +126.1% / +119.7% (n/c) | +198.7% (n/c) / +206.1% (n/c) |
| Twitter (pretty) | +117.2% / +130.5% | +120.7% / +125.9% | +85.3% / +91.6% | +92.2% / +91.1% | +193.3% / +159.4% (n/c) |
| Update Center (min) | +69.1% / +81.1% | +77.7% / +93.8% | +65.7% / +78.5% | +104.4% (n/c) / +163.6% | +120.2% / +108.9% (n/c) |
| Update Center (pretty) | +60.1% / +69.1% | +65.1% / +74.4% | +55.7% / +65.2% | +41.5% (n/c) / +45.8% | +138.5% / +123.4% |

### 7.5 Documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +37.5% / +60.6% | +30.2% / +35.7% | +40.0% / +50.9% | +43.8% / +104.2% | +63.8% / +54.0% |
| Apache Builds (pretty) | +39.1% / +56.7% | +30.3% / +34.5% | +28.5% / +42.9% | +62.4% / +68.9% | +18.8% / +16.6% |
| Canada (min) | +18.1% / +19.9% | +20.6% / +21.2% | +22.5% / +22.0% | +13.7% / +6.9% | +27.8% / +29.7% |
| Canada (pretty) | +24.0% / +23.4% | +10.3% / +10.3% | +26.1% / +23.1% | +22.2% / +35.2% | +20.4% / −10.4% |
| CitmCatalog (min) | +7.1% / +7.8% | +14.8% / +14.6% | +5.1% / +4.7% | +18.3% / +11.0% | +12.0% / +8.0% |
| CitmCatalog (pretty) | +13.5% / +12.7% | +8.8% / +10.1% | +11.5% / +11.9% | tie / tie | +5.6% / +7.6% |
| Discord (min) | +11.2% / +16.5% | +17.3% / +15.9% | +12.9% / +17.6% | +58.2% / +15.1% (n/c) | +18.2% / +31.7% |
| Discord (pretty) | +10.4% / +17.2% | +10.2% / +11.3% | +11.7% / +10.6% | +44.8% / +25.5% | +18.7% / +13.0% |
| Github Events (min) | +21.8% / +29.4% | +23.5% / +26.8% | +23.2% / +25.9% | +33.4% / +40.3% | tie / +9.5% |
| Github Events (pretty) | +16.9% / +21.1% | +16.6% / +16.2% | +15.8% / +14.2% | +25.4% / +37.6% | +19.5% / +26.6% |
| Google Maps (min) | +29.0% / +32.5% | +21.3% / +19.3% | +8.6% / +8.9% | −25.5% (n/c) / +14.7% | +14.2% / +15.6% |
| Google Maps (pretty) | +34.2% / +35.4% | +20.4% / +20.2% | +12.9% / +13.6% | −19.9% / +22.9% | +5.0% / +6.0% |
| Instruments (min) | +16.7% / +26.4% | +25.3% / +25.0% | +13.4% / +14.0% | +21.5% / tie | +8.8% / +8.9% |
| Instruments (pretty) | +19.4% / +19.5% | +15.9% / +15.3% | +14.6% / +14.6% | +20.8% / +12.0% | −2.7% / −1.5% |
| Marine IK (min) | +6.5% / +6.5% | +17.8% / +17.4% | +10.4% / +11.0% | −13.2% / −6.6% | +18.5% (n/c) / +16.7% |
| Marine IK (pretty) | +15.7% / +19.5% | +6.2% / +7.2% | +13.1% / +13.3% | +23.4% / +6.9% | tie (n/c) / +7.0% |
| Mesh (min) | +32.1% / +23.4% | +28.5% / +24.1% | +24.9% / +20.6% | +40.3% / +32.0% | +25.3% / +22.6% |
| Mesh (pretty) | +26.6% / +17.4% | +22.1% / +17.4% | +20.2% / +15.4% | +31.0% / +20.8% | +23.8% / +21.1% |
| Semantic Scholar (min) | +14.5% / +16.4% | +10.5% / +10.5% | +5.8% / +8.0% | +12.3% / +12.2% | +37.2% / +43.7% |
| Semantic Scholar (pretty) | +10.9% / +11.8% | +2.7% / +3.3% | +7.5% / +7.0% | +4.0% / +15.1% (n/c) | +30.4% (n/c) / +35.4% |
| Twitter (min) | +64.8% / +68.8% | +24.1% / +23.7% | +20.7% / +20.2% | +103.3% / +39.9% | +21.7% / +69.8% |
| Twitter (pretty) | +53.5% / +57.4% | +14.2% / +14.4% | +14.1% / +15.0% | +11.0% (n/c) / +14.1% | +34.8% / +19.9% |
| Update Center (min) | +22.5% / +27.6% | +13.2% / +13.4% | +14.6% / +15.9% | +18.8% / +13.5% | +79.2% (n/c) / +39.2% |
| Update Center (pretty) | +15.4% / +18.1% | +8.3% / +12.1% | +9.8% / +11.9% | +32.4% / +16.8% | +27.6% / +39.4% |

### 7.6 Documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +17.0% / +23.8% | +20.0% / +24.2% | +24.0% / +28.2% | +43.8% / +74.8% (n/c) | +21.3% / +32.9% |
| Apache Builds (pretty) | +13.4% / +17.7% | +13.8% / +15.1% | +15.5% / +19.3% | +91.0% / +61.8% | +23.6% / +19.2% |
| Canada (min) | +10.2% / +10.2% | +14.0% / +13.7% | +18.3% / +17.0% | +28.7% / +43.4% | +29.2% / +58.6% |
| Canada (pretty) | +17.6% / +12.4% | +7.1% / +7.6% | +18.2% / +18.8% | +17.2% / tie | +13.8% (n/c) / +9.6% |
| CitmCatalog (min) | +6.7% / +6.0% | +7.0% / +6.2% | +0.4% / +0.7% | tie / +32.4% | +9.5% / +7.0% |
| CitmCatalog (pretty) | +9.1% / +8.9% | +2.7% / +3.4% | +4.7% / +4.3% | +12.7% / tie | +8.3% / +10.8% |
| Discord (min) | +36.0% / +46.4% | +35.7% / +44.3% | +40.2% / +48.4% | +64.9% (n/c) / +27.2% | +93.3% / +95.5% |
| Discord (pretty) | +29.1% / +38.6% | +29.1% / +32.2% | +33.7% / +41.4% | +41.8% / +55.2% | +80.5% / +37.4% |
| Github Events (min) | +40.0% / +46.7% | +45.1% / +45.5% | +36.9% / +39.3% | +31.3% / +51.3% | +54.3% / +46.8% |
| Github Events (pretty) | +34.7% / +39.5% | +34.1% / +36.3% | +26.4% / +30.0% | +37.3% / +48.8% (n/c) | +43.8% / +48.5% |
| Google Maps (min) | +13.5% / +22.3% | +9.2% / +11.2% | +4.6% / +5.4% | +7.2% / +22.3% | +10.1% / +23.3% |
| Google Maps (pretty) | +17.6% / +20.8% | +7.1% / +7.7% | +0.6% / +0.7% | +4.7% / +36.7% | +4.1% / +10.7% |
| Instruments (min) | +42.8% / +46.0% | +42.8% / +44.8% | +25.4% / +28.0% | +17.1% / +14.4% (n/c) | +38.0% / +47.6% |
| Instruments (pretty) | +30.9% / +35.3% | +33.0% / +34.5% | +24.6% / +25.5% | +19.6% / +34.1% | +17.5% / +25.2% |
| Marine IK (min) | +27.4% / +18.4% | +43.7% / +42.2% | +32.7% / +32.6% | +23.7% / +26.1% | +50.3% (n/c) / +53.7% |
| Marine IK (pretty) | +33.8% / +29.8% | +32.1% / +28.7% | +32.3% / +32.5% | +24.9% / +46.7% | +44.4% / +49.2% |
| Mesh (min) | +31.6% / +23.1% | +28.9% / +23.6% | +23.4% / +20.2% | +24.8% / +20.8% | +23.0% / +23.4% |
| Mesh (pretty) | +26.8% / +18.5% | +23.6% / +18.1% | +19.2% / +15.6% | +41.2% / +39.8% | +24.5% / +21.4% |
| Semantic Scholar (min) | +25.8% / +28.7% | +20.3% / +21.0% | +17.3% / +18.4% | tie (n/c) / +37.2% | +62.1% / +58.0% |
| Semantic Scholar (pretty) | +21.9% / +24.4% | +16.8% / +17.7% | +21.3% / +20.9% | +28.8% / +17.0% | +47.3% / +57.4% |
| Twitter (min) | +56.8% / +60.3% | +34.6% / +34.7% | +32.0% / +32.5% | +47.1% / +32.0% | +51.6% / +37.4% (n/c) |
| Twitter (pretty) | +47.6% / +49.0% | +22.8% / +23.4% | +23.5% / +23.7% | +27.1% / +29.2% | +128.3% / +55.4% (n/c) |
| Update Center (min) | +18.4% / +22.6% | +11.9% / +16.2% | +14.9% / +17.4% | +15.7% / +27.9% | +29.5% (n/c) / +18.4% |
| Update Center (pretty) | +13.8% / +15.4% | +7.4% / +10.0% | +7.7% / +7.1% | tie (n/c) / tie (n/c) | +81.9% / +60.1% |

### 7.7 Small documents, in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +9.4% / +25.6% | +24.4% / +32.3% | +24.4% / +35.0% | −45.8% / +52.9% | +13.6% (n/c) / +14.7% |
| Apache Builds (pretty) | +6.8% / +25.1% | +19.9% / +25.7% | +14.9% / +24.2% | +35.0% / +69.5% | +95.1% / +19.9% |
| Canada (min) | +35.0% / +44.2% | +9.3% / +14.0% | +22.6% / +28.2% | −10.6% (n/c) / +31.7% | +36.2% / +32.5% |
| Canada (pretty) | +34.7% / +41.6% | +10.1% / +9.9% | +21.7% / +24.0% | +26.3% / +34.3% | +44.4% / +19.8% |
| CitmCatalog (min) | +15.8% / +20.5% | +12.4% / +13.2% | +13.4% / +13.3% | +12.7% / +41.9% | +54.4% (n/c) / +12.1% |
| CitmCatalog (pretty) | +16.2% / +18.3% | +8.4% / +7.2% | +10.4% / +8.1% | +40.1% / +27.1% | +47.0% / +14.5% |
| Discord (min) | +18.7% / +40.7% | +17.0% / +32.1% | +17.8% / +33.1% | +79.1% / +59.4% | +36.0% (n/c) / +52.9% |
| Discord (pretty) | +14.7% / +33.6% | +9.1% / +22.0% | +7.8% / +18.7% | +31.5% / +85.1% | +6.7% / +25.4% |
| Github Events (min) | +16.9% / +24.7% | +15.9% / +18.6% | +12.9% / +14.8% | +29.4% / +31.7% | +45.1% / +27.1% |
| Github Events (pretty) | +13.5% / +17.9% | +11.5% / +12.5% | +4.8% / +2.1% | +17.4% / +18.0% | +30.5% / +19.0% (n/c) |
| Google Maps (min) | +35.6% / +52.1% | +31.5% / +28.7% | +27.5% / +29.4% | +33.0% / +35.7% | +4.6% / +31.1% |
| Google Maps (pretty) | +36.4% / +51.9% | +20.9% / +22.7% | +15.9% / +17.4% | +17.6% / +22.6% | +25.9% / +9.1% |
| Instruments (min) | +28.4% / +32.1% | +29.3% / +31.3% | +20.5% / +21.8% | +28.5% / +38.5% | +38.8% (n/c) / +20.3% |
| Instruments (pretty) | +22.0% / +23.2% | +21.3% / +21.2% | +12.2% / +12.2% | +22.7% / +9.6% | +34.2% / +12.4% |
| Marine IK (min) | +37.7% / +45.9% | +21.9% / +24.9% | +22.9% / +25.4% | +23.5% / +63.6% | +57.3% / +63.1% |
| Marine IK (pretty) | +38.2% / +46.9% | +22.3% / +25.8% | +21.3% / +23.7% | +32.1% / +22.4% | +47.3% / +43.5% |
| Mesh (min) | +72.8% / +39.6% | +21.1% / +12.2% | +28.2% / +18.4% | +84.5% (n/c) / +40.3% (n/c) | +50.3% / +20.5% |
| Mesh (pretty) | +68.9% / +37.1% | +16.3% / +10.9% | +20.0% / +15.5% | +39.1% / +13.3% | +32.8% / +25.0% |
| Semantic Scholar (min) | +21.7% / +27.8% | +12.1% / +16.6% | +18.5% / +22.5% | +29.9% / +37.4% | +176.0% (n/c) / +24.9% |
| Semantic Scholar (pretty) | +17.7% / +22.0% | +12.7% / +12.0% | +11.7% / +15.4% | +56.0% / +34.6% | +14.0% / +7.5% |
| Twitter (min) | +24.3% / +33.1% | +20.6% / +22.7% | +19.7% / +23.9% | +33.5% / +46.8% | +10.3% / +35.6% |
| Twitter (pretty) | +20.8% / +27.6% | +13.5% / +13.9% | +5.7% / +11.9% | +31.9% / +36.6% | +15.3% / +33.5% |
| Update Center (min) | +13.5% / +29.5% | +2.7% / +15.8% | +5.7% / +18.6% | +30.1% / +51.2% | +17.9% / +37.9% (n/c) |
| Update Center (pretty) | +8.5% / +20.7% | +2.6% / +11.1% | tie / +1.1% | +36.1% / +36.3% | +24.5% / +22.4% |

### 7.8 Small documents, keys in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +48.8% / +79.4% | +76.3% / +90.2% | +68.3% / +82.4% | +65.2% / +132.9% | +72.0% / +98.4% |
| Apache Builds (pretty) | +44.7% / +67.7% | +65.1% / +79.9% | +56.1% / +73.7% | +90.8% / +110.7% | +74.9% (n/c) / +89.7% |
| Canada (min) | +36.2% / +43.0% | +10.2% / +13.9% | +22.6% / +27.6% | +38.5% / +42.9% | +37.2% / +38.7% |
| Canada (pretty) | +36.6% / +40.7% | +7.5% / +11.5% | +22.2% / +26.9% | +15.6% / +38.3% | +34.1% / +35.5% |
| CitmCatalog (min) | +48.2% / +51.7% | +63.2% / +67.8% | +54.7% / +62.0% | +46.5% / +74.0% | +111.1% / +88.1% |
| CitmCatalog (pretty) | +41.9% / +48.7% | +57.7% / +59.3% | +47.3% / +52.0% | +54.7% / +75.3% | +48.7% / +66.9% |
| Discord (min) | +173.1% / +240.3% | +245.0% / +287.4% | +208.0% / +242.3% | +318.2% / +281.0% | +364.7% / +461.0% |
| Discord (pretty) | +160.9% / +221.5% | +211.3% / +250.1% | +184.2% / +221.4% | +240.8% / +258.9% | +315.8% / +350.6% |
| Github Events (min) | +22.0% / +26.0% | +28.9% / +32.2% | +22.1% / +24.2% | +22.1% / +64.6% | +41.1% / +47.6% |
| Github Events (pretty) | +16.4% / +20.8% | +19.2% / +21.8% | +14.1% / +16.0% | +18.2% (n/c) / +36.4% | +31.6% / +49.2% |
| Google Maps (min) | +22.8% / +27.4% | +17.2% / +16.7% | +9.8% / +11.8% | +49.4% / +27.6% | tie / +20.7% |
| Google Maps (pretty) | +14.0% / +16.5% | +11.4% / +12.0% | +2.9% / +4.7% | +27.2% / +11.8% (n/c) | +9.6% / +8.6% (n/c) |
| Instruments (min) | +146.6% / +157.5% | +187.2% / +193.0% | +129.3% / +131.2% | +120.0% (n/c) / +169.6% | +214.2% / +244.9% |
| Instruments (pretty) | +141.3% / +157.2% | +170.7% / +175.1% | +111.2% / +112.9% | +170.6% (n/c) / +181.7% | +259.4% (n/c) / +158.8% |
| Marine IK (min) | +59.4% / +66.3% | +57.9% / +59.9% | +60.0% / +64.3% | +45.4% / +97.1% | +90.1% / +102.6% |
| Marine IK (pretty) | +59.1% / +64.6% | +49.7% / +54.0% | +56.1% / +59.9% | +15.7% / +60.9% (n/c) | +116.3% / +85.0% (n/c) |
| Mesh (min) | +82.4% / +65.0% | +44.0% / +43.0% | +50.7% / +51.2% | +111.4% (n/c) / +32.9% | +49.9% / +51.3% |
| Mesh (pretty) | +78.1% / +61.0% | +39.4% / +38.8% | +47.1% / +41.0% | +60.8% / +60.6% | +65.3% / +132.5% |
| Semantic Scholar (min) | +58.5% / +71.6% | +69.6% / +77.7% | +58.8% / +64.7% | +45.9% / −33.2% | +96.2% / +94.6% |
| Semantic Scholar (pretty) | +52.5% / +65.0% | +53.8% / +64.6% | +37.4% / +44.0% | +78.0% / +89.4% (n/c) | +69.9% / +90.7% |
| Twitter (min) | +113.0% / +123.4% | +130.3% / +134.2% | +86.3% / +95.5% | +101.8% / +109.9% | +205.4% / +210.8% |
| Twitter (pretty) | +97.8% / +106.9% | +103.6% / +112.8% | +69.7% / +74.1% | +81.5% / +90.4% | +203.8% / +209.8% |
| Update Center (min) | +48.6% / +66.4% | +49.5% / +64.7% | +49.4% / +60.8% | +62.5% / +74.7% | +118.6% / +83.5% |
| Update Center (pretty) | +38.2% / +56.1% | +38.8% / +52.4% | +33.7% / +43.9% | +45.4% / +65.5% | +80.0% (n/c) / +72.8% |

### 7.9 Small documents, sparse fields in order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +37.1% / +54.6% | +26.9% / +30.3% | +35.7% / +39.3% | +77.0% (n/c) / +90.2% | +18.7% / +29.5% |
| Apache Builds (pretty) | +31.2% / +46.2% | +22.0% / +23.0% | +28.6% / +36.4% | +12.0% / +220.8% | +9.0% / −62.9% |
| Canada (min) | +15.4% / +20.4% | +17.8% / +21.0% | +22.5% / +27.9% | +33.1% / +28.3% | +13.2% / +30.1% |
| Canada (pretty) | +16.9% / +18.2% | +14.3% / +16.6% | +18.0% / +27.0% | +39.1% / +33.3% | +5.4% / +11.9% |
| CitmCatalog (min) | +23.4% / +27.5% | +19.1% / +21.6% | +11.8% / +8.2% | +27.0% / +35.5% | +6.4% / +19.3% |
| CitmCatalog (pretty) | +27.4% / +27.3% | +11.7% / +11.7% | +15.8% / +10.4% | tie / +5.2% | −1.1% / +223.2% |
| Discord (min) | +10.2% / +19.9% | +4.5% / +11.9% | +9.7% / +11.1% | +34.2% / +25.2% | +25.5% / +50.0% |
| Discord (pretty) | +5.8% / +12.1% | +6.6% / +6.4% | +10.8% / +11.4% | +19.8% / +23.5% | +1.9% / +16.6% |
| Github Events (min) | +37.2% / +31.8% | +11.2% / +10.0% | +15.9% / +13.8% | +19.6% / +7.4% | +24.2% (n/c) / +14.4% |
| Github Events (pretty) | +16.4% / +19.5% | +9.2% / +15.0% | +13.5% / +16.7% | tie / +44.6% | +11.1% / +5.6% |
| Google Maps (min) | +19.1% / +24.5% | +10.7% / +12.8% | +6.2% / +7.6% | tie / −3.8% | +15.0% / +16.4% |
| Google Maps (pretty) | +22.7% / +26.8% | +14.8% / +15.2% | +11.5% / +9.2% | +32.1% / +14.1% | +8.0% / +17.5% |
| Instruments (min) | +16.4% / +15.9% | +15.0% / +14.8% | +6.5% / +10.8% | tie / +22.3% | +58.8% / +62.5% (n/c) |
| Instruments (pretty) | +12.0% / +11.5% | +10.3% / +13.9% | +8.9% / +10.4% | +12.2% / tie | +36.3% (n/c) / tie |
| Marine IK (min) | +5.4% / +7.4% | +9.5% / +7.8% | +6.3% / +5.0% | tie / −7.3% | −3.6% / tie |
| Marine IK (pretty) | +26.1% / +27.0% | +6.4% / +7.8% | +12.5% / +12.6% | +27.2% / +23.3% | +20.2% (n/c) / +18.1% |
| Mesh (min) | +104.8% / +31.6% | +28.5% / +17.9% | +32.4% / +18.8% | +12.7% / +12.8% | +67.6% / +11.4% |
| Mesh (pretty) | +98.5% / +25.8% | +31.3% / +17.3% | +28.2% / +12.0% | +44.3% / tie | +17.9% (n/c) / +5.5% |
| Semantic Scholar (min) | +28.5% / +32.9% | +8.4% / +12.3% | +4.2% / +11.4% | +12.2% / +15.8% | +20.2% / +21.5% |
| Semantic Scholar (pretty) | +18.8% / +29.1% | +4.6% / +4.1% | −3.9% / +3.3% | +18.1% / +16.1% | +12.4% / +1.1% |
| Twitter (min) | +31.2% / +33.4% | +5.6% / +8.2% | +11.6% / +8.7% | +28.7% (n/c) / +19.5% | +42.5% / +27.7% |
| Twitter (pretty) | +21.7% / +25.8% | +4.5% / +7.7% | +7.2% / +7.1% | +16.2% / +19.9% | −6.7% / +6.1% |
| Update Center (min) | +25.4% / +30.8% | +10.7% / +13.4% | +20.1% / +17.1% | +29.2% / +21.5% | +30.1% / +30.7% |
| Update Center (pretty) | +12.5% / +15.7% | +9.0% / +9.0% | +11.1% / +13.0% | +26.7% / +20.7% | −59.7% / +29.2% |

### 7.10 Small documents, sparse fields in reverse order

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (min) | +15.1% / +21.1% | +12.4% / +11.4% | +18.3% / +22.1% | +34.6% / +186.0% (n/c) | +13.0% / −6.1% |
| Apache Builds (pretty) | +8.0% / +19.4% | +8.1% / +7.2% | +8.6% / +14.3% | +25.6% (n/c) / +13.6% | +192.6% / tie |
| Canada (min) | +7.6% / +7.5% | +10.0% / +9.1% | +9.6% / +22.6% | +20.1% / +13.2% | +13.1% / +47.2% (n/c) |
| Canada (pretty) | +10.7% / +12.7% | +11.3% / +12.6% | +13.2% / +20.9% | +23.5% / +22.7% | −64.1% / +10.6% |
| CitmCatalog (min) | +13.9% / +17.9% | +11.3% / +12.4% | +6.1% / +8.3% | tie / +21.2% | +22.0% / +22.0% |
| CitmCatalog (pretty) | +14.6% / +21.2% | +4.9% / +4.7% | +5.2% / +6.0% | +41.2% / −59.8% | +35.0% / +9.1% |
| Discord (min) | +38.1% / +49.6% | +39.8% / +47.2% | +35.8% / +38.5% | +58.2% / +47.4% (n/c) | +89.1% / +91.9% |
| Discord (pretty) | +31.2% / +38.5% | +24.2% / +29.3% | +22.1% / +32.7% | +30.9% / +45.9% | +201.5% / +60.6% |
| Github Events (min) | +34.1% / +39.0% | +23.1% / +28.8% | +14.3% / +13.4% | tie / +51.9% (n/c) | +25.5% / +16.5% |
| Github Events (pretty) | +29.9% / +36.6% | +20.2% / +23.8% | +10.1% / +16.6% | +31.2% / +27.2% | +21.1% / +53.0% |
| Google Maps (min) | +7.3% / +14.2% | +1.2% / +0.7% | +3.4% / +5.8% | +16.4% (n/c) / tie | +11.6% / tie (n/c) |
| Google Maps (pretty) | +14.4% / +17.3% | +5.7% / +3.9% | −1.8% / −0.6% | +18.4% / −4.9% | +16.7% / +3.5% |
| Instruments (min) | +24.1% / +35.1% | +36.4% / +44.8% | +19.9% / +23.7% | +21.1% / +51.2% | +48.5% (n/c) / +71.5% (n/c) |
| Instruments (pretty) | +24.5% / +33.0% | +30.3% / +32.6% | +11.0% / +19.1% | +13.1% / +9.8% | +195.8% (n/c) / +30.1% (n/c) |
| Marine IK (min) | +26.8% / +27.1% | +54.2% / +58.8% | +35.0% / +39.4% | +24.3% / +37.2% | +32.7% / +58.0% (n/c) |
| Marine IK (pretty) | +33.6% / +32.1% | +37.3% / +38.1% | +35.2% / +33.0% | +42.8% (n/c) / tie | +27.3% / −12.9% |
| Mesh (min) | +97.4% / +23.8% | +31.7% / +15.5% | +33.8% / +14.7% | +19.2% / +15.9% (n/c) | +31.3% / +249.3% |
| Mesh (pretty) | +81.0% / +16.6% | +33.8% / +14.9% | +28.9% / +12.2% | +25.9% / tie (n/c) | +23.0% / −5.7% (n/c) |
| Semantic Scholar (min) | +43.7% / +53.7% | +23.0% / +24.9% | +12.7% / +14.5% | +22.0% / +35.2% | +32.7% / +86.1% |
| Semantic Scholar (pretty) | +31.7% / +43.4% | +15.3% / +14.4% | +5.5% / +8.2% | +24.8% / +22.9% | +47.8% / +34.9% |
| Twitter (min) | +25.9% / +29.6% | +17.9% / +23.1% | +13.0% / +14.8% | +39.9% / +44.9% | +34.6% / +17.9% (n/c) |
| Twitter (pretty) | +21.0% / +19.1% | +14.3% / +14.0% | +10.5% / +10.7% | +17.6% / +29.7% | +5.3% / +4.6% |
| Update Center (min) | +20.1% / +27.0% | +11.1% / +6.4% | +10.7% / +11.9% | +27.1% / +33.1% | +24.9% / +36.0% (n/c) |
| Update Center (pretty) | +12.2% / +16.3% | +3.4% / +4.2% | −2.4% / +0.9% | +28.1% / +14.9% | +9.0% (n/c) / +14.5% |

### 7.11 What the results show

- **Reverse order is where the design pays off.** On documents whose objects have many fields (Discord, Twitter, Instruments), simdjson has to rescan for every out-of-order key, and Jsonifier is 1.9x to 5.9x as fast at full size: +85.3% (Twitter pretty, Linux/GCC, fresh) up to +485.3% (Discord min, macOS/Clang, reused). The small documents show the same pattern, from +69.7% to +461.0%, because a 5 KiB Discord or Instruments document still holds objects with dozens of keys. On documents made of small objects (Canada, Google Maps) there is little to rescan, and the full-size margin runs from +4.4% (prettified Google Maps on Linux/GCC, fresh) to +64.8% (minified Google Maps on macOS/GCC, fresh). That matches the cost model in §5: the map only pays off when there are many skipped keys to index.
- **Sparse reads hold most of the losses.** 24 of the 28 losses are sparse reads, in order or in reverse, and 20 of those 24 are on macOS. There is less for Jsonifier to win on them, since both libraries skip most of the document.
- **Sparse reads in order.** Jsonifier won 228 of 240 full-size results (5 ties, 7 losses) and 223 of 240 small ones (9 ties, 8 losses). Every full-size loss is on macOS: minified and prettified Google Maps (fresh, −25.5% without converging and −19.9%) and minified Marine IK (−13.2% fresh, −6.6% reused) under GCC, and prettified Instruments (−2.7% fresh, −1.5% reused) and prettified Canada (reused, −10.4%) under Clang. The one small loss on x86 is prettified Semantic Scholar Small on Linux/GCC (fresh, −3.9%).
- **Sparse reads in reverse.** Jsonifier won 234 of 240 full-size results and tied the other 6, all on macOS/GCC. On the small documents it won 224, tied 7 and lost 9: 3 on Linux/GCC (prettified Google Maps Small in both runs, −1.8% and −0.6%, and prettified Update Center Small, fresh, −2.4%), 2 on macOS/GCC and 4 on macOS/Clang.
- **The largest losses are single runs on macOS.** Prettified Canada Small read sparse in reverse (fresh, −64.1%), prettified Apache Builds Small read sparse (reused, −62.9%) and prettified Update Center Small read sparse (fresh, −59.7%), all on macOS/Clang, and prettified CitmCatalog Small read sparse in reverse on macOS/GCC (reused, −59.8%). Each converged, and in each case Jsonifier won the same test in the other allocation mode, so the loss does not repeat between the two runs. We have not found the cause, and these are shared virtual machines.
- **In-order full reads.** Jsonifier won 235 of 240 full-size results, tied 4 and lost 1 (prettified Google Maps on macOS/Clang, reused, −8.5%). On the small documents it won 237 of 240, tied 1 and lost 2, both on macOS/GCC with fresh output objects: minified Apache Builds Small (−45.8%) and minified Canada Small (−10.6%, not converged).
- **MSVC against Clang on the same CPU.** simdjson's rescans are slower under MSVC: Discord Reverse (pretty, fresh) runs at 250.6 MiB/s on MSVC against 287.1 MiB/s on Linux/Clang. Jsonifier reads the same test at 711.0 and 983.9 MiB/s.
- **The POD tests all win.** Jsonifier went 30-0-0 on them: Bool by +9.2% to +85.7%, Double by +51.7% to +66.1%, Int64 by +70.0% to +104.6%, Uint64 by +74.9% to +359.8% and String by +23.3% to +260.8%.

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

Comma mode cannot use the local rule, because a top-level comma looks exactly like a comma inside a container. It keeps the up-front depth walk, and that difference is visible in the results: on the in-order corpus streams on the three AVX2 builds, Jsonifier's comma-separated throughput is below its own NDJSON throughput on the same records in all 21 build and stream pairs, by 4.0% to 13.0%.

### 8.3 Method

The streaming benchmarks run in the same Json-Performance suite and the same run as §6 (branch `generic-parsing-main`), using the same adaptive-sampling stage. Both libraries use a 1 MiB batch, simdjson runs unthreaded (`parser.threaded = false`), and both fill the same structs through the same field-by-field readers. Each stream is read from a saved file and repeated to its target size, so every build streams the same bytes. There are 34 tests per build, in two groups:

- **Amazon Cellphones and Stream Formats.** These follow simdjson's streaming benchmarks. *Amazon Cellphones* is the `amazon_cellphones.ndjson` file from the simdjson repository (793 lines, each a 9-element array), with the same per-brand rating aggregation and the same skipped header line; *Large Amazon Cellphones* repeats it to 10 MiB, as simdjson's `large_amazon_cellphones` benchmark does. *Stream Formats* uses the `{"id", "name", "payload", "flag"}` documents with 16-byte (Small) and 4096-byte (Large) payloads, in NDJSON and comma-separated form, and sums `"id"` over the stream. simdjson generates 128 MB of these; the port repeats the first 64 documents to 16 MB so that a run fits the sampling window, so the ids cycle through 0–63. Every record here is an array or a four-key object, so this group has no reverse variant.
- **Record streams from the paper's corpus.** The main record array of seven of the documents from §6 is split into one document per record, each record is re-serialized minified, and the stream is repeated until it holds at least 4 MiB: Apache Builds `jobs`, CitmCatalog `performances`, Google Maps `rows`, Instruments `patterns`, the top-level array of Semantic Scholar, Twitter `statuses` and the values of Update Center's `plugins` object. Each stream runs in NDJSON and comma-separated form, both in order and with every object's keys read in reverse, using the reverse readers from §6. The other five documents are not streamed.

| Build | Stage-1 kernel | Converged |
|---|---|---|
| Windows 10.0.26300 / MSVC 19.52 | AVX2 | 34 / 34 |
| Linux 7.0.0 / Clang 24.0 | AVX2 | 34 / 34 |
| Linux 7.0.0 / GCC 16.2.1 | AVX2 | 34 / 34 |
| macOS 25.6 (M1, virtual) / GCC 16.2.0 | NEON | 20 / 34 |
| macOS 25.6 (M1, virtual) / Clang 23.1.8 | NEON | 10 / 34 |

The commits, hosts, and convergence limits are the same as in §6. Unlike the single-document tests, the streaming tests have no reused variant: each document is read into a freshly constructed record.

### 8.4 Results

As in §7, the percentages are Jsonifier's throughput relative to simdjson On Demand.

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| Windows / MSVC | 4-0-2 | 14-0-0 | 14-0-0 | 32-0-2 |
| Linux / Clang | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| Linux / GCC | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| macOS / GCC | 6-0-0 | 13-1-0 | 14-0-0 | 33-1-0 |
| macOS / Clang | 6-0-0 | 13-1-0 | 14-0-0 | 33-1-0 |
| **All** | **28-0-2** | **68-2-0** | **70-0-0** | **166-2-2** |

**Amazon Cellphones and Stream Formats:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | −2.0% | +12.6% | +23.9% | +14.4% | +47.2% (n/c) |
| Large Amazon Cellphones (NDJSON) | −4.6% | +1.0% | +15.2% | +20.5% | +27.4% (n/c) |
| Stream Formats Small (NDJSON) | +15.7% | +12.6% | +12.4% | +20.5% (n/c) | +26.1% (n/c) |
| Stream Formats Small (comma) | +79.2% | +82.9% | +103.5% | +128.1% (n/c) | +53.8% (n/c) |
| Stream Formats Large (NDJSON) | +8.3% | +2.0% | +5.0% | +24.8% | +5.7% |
| Stream Formats Large (comma) | +14.8% | +8.5% | +12.9% | +39.6% | +46.1% (n/c) |

**Corpus record streams, in order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +26.5% | +25.5% | +31.4% | +74.8% | +43.7% (n/c) |
| Apache Builds (comma) | +34.0% | +35.5% | +43.0% | +43.8% (n/c) | +6.2% (n/c) |
| CitmCatalog (NDJSON) | +15.9% | +22.8% | +9.6% | tie (n/c) | +20.4% (n/c) |
| CitmCatalog (comma) | +28.3% | +40.5% | +34.3% | +22.9% (n/c) | +25.7% (n/c) |
| Google Maps (NDJSON) | +44.9% | +35.3% | +22.0% | +39.7% | +15.4% (n/c) |
| Google Maps (comma) | +51.7% | +45.3% | +38.7% | +41.3% | +30.4% (n/c) |
| Instruments (NDJSON) | +45.3% | +39.9% | +23.8% | +20.1% | tie |
| Instruments (comma) | +63.6% | +53.7% | +62.1% | +35.0% (n/c) | +37.1% |
| Semantic Scholar (NDJSON) | +11.8% | +8.4% | +9.9% | +20.0% (n/c) | +3.5% (n/c) |
| Semantic Scholar (comma) | +15.3% | +11.0% | +21.9% | +27.6% | +34.5% (n/c) |
| Twitter (NDJSON) | +34.9% | +12.7% | +9.5% | +28.9% | +35.8% (n/c) |
| Twitter (comma) | +46.4% | +28.8% | +34.7% | +61.7% | +30.2% |
| Update Center (NDJSON) | +17.4% | +17.8% | +13.7% | +35.6% | +41.2% (n/c) |
| Update Center (comma) | +25.3% | +25.6% | +26.7% | +41.0% (n/c) | +32.9% |

**Corpus record streams, keys in reverse order:**

| Test | MSVC | Linux Clang | Linux GCC | macOS GCC | macOS Clang |
|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +16.8% | +18.5% | +19.4% | +30.6% (n/c) | +18.6% |
| Apache Builds (comma) | +32.1% | +32.7% | +36.8% | +43.5% (n/c) | +28.1% (n/c) |
| CitmCatalog (NDJSON) | +21.1% | +31.4% | +28.9% | +33.2% | +94.9% (n/c) |
| CitmCatalog (comma) | +36.5% | +51.9% | +51.0% | +48.4% | +48.2% (n/c) |
| Google Maps (NDJSON) | +16.2% | +16.3% | +5.9% | +51.3% (n/c) | +22.9% (n/c) |
| Google Maps (comma) | +22.9% | +22.9% | +18.2% | +30.5% (n/c) | +37.5% (n/c) |
| Instruments (NDJSON) | +48.4% | +35.9% | +33.6% | +30.1% (n/c) | +49.2% |
| Instruments (comma) | +70.2% | +55.3% | +68.5% | +61.4% | +72.7% (n/c) |
| Semantic Scholar (NDJSON) | +67.8% | +81.1% | +72.0% | +67.0% | +114.2% |
| Semantic Scholar (comma) | +76.4% | +93.7% | +80.1% | +97.2% | +136.0% (n/c) |
| Twitter (NDJSON) | +154.6% | +149.2% | +113.3% | +119.4% | +225.8% |
| Twitter (comma) | +165.7% | +160.9% | +130.2% | +132.0% | +149.2% (n/c) |
| Update Center (NDJSON) | +75.7% | +87.3% | +76.8% | +79.8% (n/c) | +98.4% |
| Update Center (comma) | +85.0% | +98.2% | +87.6% | +56.4% | +95.2% (n/c) |

### 8.5 What the results show

- **Amazon Cellphones and Stream Formats.** Jsonifier won 28 of the 30 results in that group. Both losses are on Windows/MSVC: Amazon Cellphones (−2.0%) and Large Amazon Cellphones (−4.6%). The other four builds won both, by +1.0% to +47.2%. Stream Formats Small won on all five builds in both forms (NDJSON +12.4% to +26.1%, comma +53.8% to +128.1%), and so did Stream Formats Large (NDJSON +2.0% to +24.8%, comma +8.5% to +46.1%).
- **In-order corpus streams never lose.** Jsonifier won 68 of the 70 in-order corpus results and tied 2, both NDJSON on macOS: CitmCatalog under GCC and Instruments under Clang.
- **Reverse order carries over from single documents to streams.** Jsonifier won all 70 reverse stream results. The margins follow object size, as in §7.11: Twitter statuses, which have many fields, give +113.3% to +225.8%, while Google Maps rows, which have few, give +5.9% to +51.3%, and Instruments sits between them (+30.1% to +72.7%).
- **MSVC against Clang, again.** On the same CPU, simdjson reads Twitter Reverse (comma) at 322.5 MiB/s under MSVC and 404.6 MiB/s under Linux/Clang, while Jsonifier reads it at 856.7 and 1055.6 MiB/s.

## 9. AVX-512 builds

Every result in §7 and §8 comes from AVX2 and NEON builds. This section repeats the whole suite, single documents and streams, on six builds that run Jsonifier's AVX-512 stage-1 kernel against simdjson's own AVX-512 kernel (`icelake`): three compilers on an AMD processor and the same three on Intel ones.

### 9.1 Method

- **Harness:** Json-Performance, branches `generic-parsing-avx512-amd-main` and `generic-parsing-avx512-intel-main`, with the same tests, readers, allocation modes, batch size and adaptive-sampling stage as §6 and §8.3, and the same convergence limits as the x86 builds there (RSE < 5% and shift < 2.5%).
- **Hosts:** the builds ran on cloud-hosted CI runners. The three AMD builds used an EPYC 9V45 (Zen 5), under Linux `7.0.0-1024-azure` and Windows 10.0.26100. The two Intel Linux builds used a Xeon 6975P-C under Linux `7.0.0-1021-aws`, and the Intel Windows build used a different processor, a Xeon Platinum 8573C, under Windows 10.0.26100. These are shared virtual machines, not the dedicated Core i9-14900KF of §6, which has no AVX-512.
- **Compilers:** Clang 24.0, GCC 16.2.0 and MSVC 19.52, against GCC 16.2.1 for the Linux/GCC build of §6.
- **Reruns:** none. The CI workflow runs the suite once per build, so these tallies do not carry the selection described in §6.
- **Commits:** BenchmarkSuite `e9bab72`, Jsonifier `7a2065d` and simdjson `75070390e`. The library code of `7a2065d` is identical to that of §6's `0dbf0aa`. All six builds ran on December 26, 2026. The stage-1 tapes Jsonifier's AVX-512 kernels build match simdjson's position for position (§6, *Correctness*).

| Build | Stage-1 kernel | Converged, single documents | Converged, streams |
|---|---|---|---|
| AMD Windows / MSVC | AVX-512 | 376 / 390 | 27 / 34 |
| AMD Linux / Clang | AVX-512 | 379 / 390 | 30 / 34 |
| AMD Linux / GCC | AVX-512 | 384 / 390 | 32 / 34 |
| Intel Windows / MSVC | AVX-512 | 370 / 390 | 29 / 34 |
| Intel Linux / Clang | AVX-512 | 390 / 390 | 34 / 34 |
| Intel Linux / GCC | AVX-512 | 390 / 390 | 34 / 34 |

The CPUs and the operating-system images differ from the AVX2 builds, so a difference between an AVX-512 result here and the matching AVX2 result in §7 cannot be credited to the instruction set alone. The same holds between the AMD and Intel builds, which differ in more than the vendor. Each comparison below is between the two libraries within one build.

### 9.2 Summary

**Fresh output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-1 | 22-1-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 194-1-2 |
| AMD Linux / Clang | 5-0-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 195-1-1 |
| AMD Linux / GCC | 5-0-0 | 23-1-0 | 24-0-0 | 22-1-1 | 23-0-1 | 17-0-7 | 23-0-1 | 22-1-1 | 22-1-1 | 181-4-12 |
| Intel Windows / MSVC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 24-0-0 | 23-0-1 | 23-0-1 | 194-0-3 |
| Intel Linux / Clang | 4-0-1 | 23-0-1 | 24-0-0 | 23-0-1 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 193-1-3 |
| Intel Linux / GCC | 5-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 22-1-1 | 23-0-1 | 24-0-0 | 22-2-0 | 23-1-0 | 191-4-2 |
| **All** | **28-0-2** | **139-2-3** | **144-0-0** | **141-1-2** | **140-2-2** | **134-1-9** | **143-0-1** | **139-3-2** | **140-2-2** | **1148-11-23** |

**Reused output objects:**

| Build | POD | In order | Reverse | Sparse | Sparse reverse | Small, in order | Small, reverse | Small, sparse | Small, sparse reverse | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| AMD Windows / MSVC | 1-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 192-1-0 |
| AMD Linux / Clang | 1-0-0 | 22-1-1 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 191-1-1 |
| AMD Linux / GCC | 1-0-0 | 22-0-2 | 23-1-0 | 23-1-0 | 24-0-0 | 21-0-3 | 23-0-1 | 23-1-0 | 21-0-3 | 181-3-9 |
| Intel Windows / MSVC | 1-0-0 | 24-0-0 | 24-0-0 | 24-0-0 | 23-1-0 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 191-1-1 |
| Intel Linux / Clang | 1-0-0 | 23-0-1 | 24-0-0 | 23-0-1 | 23-0-1 | 24-0-0 | 24-0-0 | 24-0-0 | 23-0-1 | 189-0-4 |
| Intel Linux / GCC | 1-0-0 | 23-1-0 | 24-0-0 | 24-0-0 | 22-0-2 | 24-0-0 | 24-0-0 | 23-1-0 | 23-1-0 | 188-3-2 |
| **All** | **6-0-0** | **137-3-4** | **143-1-0** | **142-1-1** | **140-1-3** | **140-0-4** | **143-0-1** | **142-2-0** | **139-1-4** | **1132-9-17** |

**Streams:**

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-2 | 12-2-0 | 14-0-0 | 30-2-2 |
| AMD Linux / Clang | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| AMD Linux / GCC | 6-0-0 | 13-0-1 | 12-0-2 | 31-0-3 |
| Intel Windows / MSVC | 3-1-2 | 14-0-0 | 14-0-0 | 31-1-2 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 13-0-1 | 33-0-1 |
| **All** | **30-1-5** | **81-2-1** | **81-0-3** | **192-3-9** |

Each cell is wins-ties-losses.

Across the 2,340 single-document results (51 of them did not converge), Jsonifier won 2,280, tied 20 and lost 40: 1,148-11-23 with fresh output objects and 1,132-9-17 with reused ones. The AMD builds went 1,134-11-25 and the Intel builds 1,146-9-15. Across the 204 streaming results (18 of them did not converge) it won 192, tied 3 and lost 9.

### 9.3 POD tests

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Bool | +64.3% | +56.2% | +95.5% | +62.5% | +62.8% | +40.9% |
| Double | +47.1% | +55.6% | +95.1% | +46.2% | +49.7% | +44.9% |
| Int64 | −17.4% | +103.1% | +192.1% | +68.2% | +92.1% | +110.8% |
| String | +26.9% / +103.0% | +8.9% / +37.4% | +29.2% / +49.8% | +5.0% / +61.5% | −3.2% / +23.9% | +2.7% / +10.3% |
| Uint64 | +78.2% | +85.8% | +213.7% | +73.0% | +102.4% | +125.9% |

### 9.4 Documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | tie / +9.8% | +16.4% / +24.9% | +8.5% / +7.2% | +13.4% / +33.9% | +22.6% / +33.2% | +18.8% / +28.1% |
| Apache Builds (pretty) | +9.1% / +12.7% | +17.8% / +28.1% | +1.5% / +7.5% | +19.7% / +36.0% | +22.4% / +32.1% | +17.2% / +25.7% |
| Canada (min) | +176.3% / +210.8% (n/c) | +7.0% / +5.0% | +11.9% / +16.2% | +43.8% (n/c) / +53.1% | +6.6% / +8.2% | +17.8% / +21.5% |
| Canada (pretty) | +168.8% / +193.9% | +8.5% / +10.8% | +9.5% / +13.3% | +41.2% / +46.2% (n/c) | +7.4% / +8.2% | +17.3% / +20.5% |
| CitmCatalog (min) | +11.9% / +16.1% | −2.3% / −1.9% | +5.0% / +9.0% | +22.7% / +22.1% | +13.2% / +13.9% | +15.1% / +15.8% |
| CitmCatalog (pretty) | +13.7% / +13.9% | +7.4% / +6.1% | +5.8% / +9.6% | +16.5% / +17.6% | +10.2% / +9.7% | +11.4% / +11.6% |
| Discord (min) | +26.0% / +29.6% | +30.0% / +42.1% | +4.6% / +6.6% | +26.7% / +42.0% | +31.0% / +40.1% | +11.7% / +17.8% |
| Discord (pretty) | +27.3% / +17.5% | +25.4% / +33.0% | +5.6% / +1.8% | +23.8% / +31.9% | +23.7% / +30.5% | +13.7% / +16.1% |
| Github Events (min) | +32.5% / +45.4% | +41.9% / +52.4% | +26.2% / +30.4% | +30.5% / +44.5% | +36.8% / +48.8% | +29.7% / +36.4% |
| Github Events (pretty) | +31.6% / +41.1% | +37.4% / +48.4% | +22.0% / +23.8% | +26.4% / +40.3% | +31.7% / +39.6% | +25.7% / +30.5% |
| Google Maps (min) | +19.2% / +20.2% | +31.3% / +33.2% | +2.3% / +4.8% | +28.3% / +33.8% | +27.9% / +29.1% | +19.1% / +22.8% |
| Google Maps (pretty) | +15.8% / +25.7% | +28.1% / +28.4% | +1.2% / +2.7% | +22.6% / +29.0% | +22.6% / +25.5% | +15.5% / +18.8% |
| Instruments (min) | +12.0% / +19.5% | +40.7% / +38.7% | +6.4% / +14.7% | +30.6% / +34.9% | +33.2% / +36.4% | +4.8% / +5.4% |
| Instruments (pretty) | +19.4% / +19.9% | +26.4% / +31.2% | +8.6% / +9.8% | +23.6% / +28.2% | +25.8% / +28.7% | +1.0% / tie |
| Marine IK (min) | +66.7% (n/c) / +89.4% | +7.0% / +7.3% | +14.2% / +8.0% | +24.5% / +24.6% | −4.2% / −4.9% | +6.1% / +7.9% |
| Marine IK (pretty) | +79.8% (n/c) / +83.0% | +7.2% / +6.4% | +13.0% / +13.7% | +34.0% / +27.0% | +2.3% / +2.5% | +8.3% / +8.3% |
| Mesh (min) | +110.9% / +101.0% | +27.4% / +21.5% | +24.5% / +22.7% | +35.9% / +31.1% | +25.1% / +21.7% | +26.2% / +20.4% |
| Mesh (pretty) | +97.0% / +99.5% | +25.8% / +20.3% | +24.8% / +25.2% | +37.5% / +29.9% | +24.0% / +21.2% | +24.1% / +18.1% |
| Semantic Scholar (min) | +23.0% (n/c) / tie (n/c) | +3.4% (n/c) / +7.3% (n/c) | +3.0% (n/c) / +7.2% | +16.0% (n/c) / +23.9% | +10.0% / +13.5% | +8.4% / +11.6% |
| Semantic Scholar (pretty) | −16.3% (n/c) / +6.0% (n/c) | +8.8% (n/c) / tie (n/c) | +12.6% (n/c) / −1.8% | +14.0% / +14.3% | +5.6% / +8.6% | +4.0% / +6.3% |
| Twitter (min) | +18.8% / +34.4% | +6.5% / +18.3% | +10.1% / +9.5% | +22.6% / +28.7% | +27.3% / +29.9% | +16.7% / +17.7% |
| Twitter (pretty) | +22.7% / +29.0% | +10.3% / +18.1% | +7.9% / +10.3% | +17.0% / +18.3% | +13.2% / +20.1% | +8.1% / +13.6% |
| Update Center (min) | +10.0% / +18.5% | +9.5% / +16.0% | +6.5% / +9.5% | +20.0% / +22.7% | +16.5% / +20.5% | +10.8% / +11.4% |
| Update Center (pretty) | +9.3% / +8.4% | +4.6% / +11.8% | tie / −5.0% | +15.8% / +18.2% | +11.2% / +12.9% | +5.2% / +4.7% |

### 9.5 Documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +53.7% / +71.7% | +86.2% / +101.8% | +61.0% / +74.2% | +40.5% / +61.9% | +62.3% / +87.5% | +63.5% / +82.8% |
| Apache Builds (pretty) | +49.5% / +71.7% | +76.2% / +90.1% | +65.3% / +76.5% | +39.7% / +59.9% | +63.9% / +80.5% | +63.9% / +80.3% |
| Canada (min) | +164.3% / +176.7% | +10.8% / +12.6% | +4.2% (n/c) / +23.8% | +43.3% / +56.2% | +9.9% / +11.9% | +21.2% / +25.2% |
| Canada (pretty) | +159.9% / +181.6% | +10.8% / +15.7% (n/c) | +17.1% / +25.7% | +42.2% (n/c) / +53.5% (n/c) | +11.8% / +14.3% | +21.9% / +25.8% |
| CitmCatalog (min) | +60.2% / +63.7% | +90.7% / +100.3% | +82.9% / +99.5% | +66.8% (n/c) / +62.9% (n/c) | +58.1% / +61.2% | +66.4% / +70.6% |
| CitmCatalog (pretty) | +53.7% / +62.4% | +87.0% / +89.0% | +93.8% / +102.1% | +51.5% / +52.4% | +60.7% / +62.7% | +69.3% / +73.1% |
| Discord (min) | +307.5% / +336.9% | +392.4% / +412.3% | +280.3% / +299.9% | +198.5% / +236.7% | +256.6% / +280.3% | +227.4% / +247.5% |
| Discord (pretty) | +301.1% / +322.9% | +352.4% / +384.1% | +303.1% / +316.6% | +176.4% / +210.1% | +226.8% / +246.1% | +222.5% / +242.2% |
| Github Events (min) | +91.3% / +121.8% | +99.0% / +112.3% | +59.9% / +72.2% | +83.2% / +108.8% | +104.3% / +121.0% | +91.1% / +109.5% |
| Github Events (pretty) | +83.4% / +102.8% | +90.0% / +102.0% | +60.5% / +65.4% | +71.5% / +88.6% | +91.8% / +108.2% | +84.5% / +100.2% |
| Google Maps (min) | +14.9% / +16.1% | +25.3% / +31.8% | +2.8% / tie | +19.2% / +22.8% | +10.6% / +11.5% | +5.0% / +5.1% |
| Google Maps (pretty) | +6.0% / +12.5% | +16.6% / +23.6% | +0.7% / +0.5% | +14.8% / +15.7% | +7.5% / +8.2% | +2.7% / +3.9% |
| Instruments (min) | +187.1% / +202.2% | +201.7% / +206.8% | +129.9% / +131.8% | +175.4% / +194.8% | +173.1% / +174.7% | +151.2% / +156.0% |
| Instruments (pretty) | +177.9% / +190.9% | +160.6% / +177.9% | +118.5% / +129.3% | +136.3% / +152.5% | +154.2% / +157.2% | +146.4% / +146.1% |
| Marine IK (min) | +142.8% / +162.3% | +75.5% / +82.7% | +98.6% (n/c) / +86.3% | +73.1% (n/c) / +75.5% (n/c) | +59.7% / +62.2% | +73.9% / +77.4% |
| Marine IK (pretty) | +139.3% (n/c) / +143.8% | +65.3% (n/c) / +78.8% (n/c) | +82.1% / +87.4% | +79.6% / +88.5% (n/c) | +69.3% / +72.4% | +71.9% / +74.9% |
| Mesh (min) | +130.8% / +147.2% | +85.7% / +91.6% | +86.5% / +81.1% | +76.9% / +74.0% (n/c) | +68.2% / +69.8% | +68.8% / +66.3% |
| Mesh (pretty) | +139.0% / +137.9% | +84.5% / +85.9% | +87.2% / +88.7% | +77.3% / +73.2% | +71.9% / +69.4% | +70.5% / +66.4% |
| Semantic Scholar (min) | +36.8% (n/c) / +50.1% (n/c) | +22.0% (n/c) / +35.1% (n/c) | +22.0% / +21.0% (n/c) | +23.7% (n/c) / +41.0% | +33.3% / +41.1% | +28.5% / +34.9% |
| Semantic Scholar (pretty) | +45.9% / +43.7% (n/c) | +33.4% (n/c) / +32.6% (n/c) | +6.4% / +10.7% (n/c) | +29.8% (n/c) / +33.4% (n/c) | +25.2% / +30.0% | +21.5% / +25.5% |
| Twitter (min) | +174.7% / +191.7% | +138.8% / +151.3% | +102.9% / +109.7% | +145.3% / +163.8% | +119.3% / +123.4% | +103.9% / +115.4% |
| Twitter (pretty) | +162.1% / +181.5% | +131.0% / +131.6% | +92.5% / +89.5% | +127.6% / +145.5% | +102.6% / +108.3% | +93.1% / +101.0% |
| Update Center (min) | +90.3% / +105.5% | +83.0% / +103.7% | +75.0% / +90.3% | +77.2% / +97.9% | +78.4% / +91.7% | +65.8% / +74.7% |
| Update Center (pretty) | +74.1% / +89.9% (n/c) | +67.9% / +77.6% | +57.1% / +71.5% | +63.2% (n/c) / +71.7% | +62.1% / +72.9% | +63.3% / +70.8% |

### 9.6 Documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +12.6% / +8.8% | +27.6% / +28.8% | +15.5% / +18.3% | +29.1% / +46.7% | +27.2% / +39.9% | +34.0% / +40.0% |
| Apache Builds (pretty) | +17.5% / +21.9% | +31.0% / +42.9% | +15.0% / +12.2% | +29.6% / +44.1% | +31.7% / +39.3% | +26.9% / +26.7% |
| Canada (min) | +44.4% / +42.9% | +40.1% / +46.5% | +12.3% / +17.9% | +42.5% / +39.5% | +6.9% / +6.2% | +18.4% / +17.6% |
| Canada (pretty) | +50.7% / +44.8% | +34.3% / +42.1% | +21.5% / +21.6% | +17.1% / +16.1% | +9.9% / +10.2% | +12.2% / +12.2% |
| CitmCatalog (min) | +29.5% / +27.4% | +21.0% / +20.0% | +29.9% / +36.1% | +28.0% / +27.4% | +15.3% / +14.5% | +11.1% / +12.0% |
| CitmCatalog (pretty) | +35.7% / +45.0% | +30.7% / +27.5% | +37.3% / +24.1% | +6.3% / +6.6% | +14.9% / +15.0% | +12.5% / +12.3% |
| Discord (min) | +8.0% / +6.8% | +9.5% / +12.5% | −2.1% / +2.1% | +13.1% / +21.0% | +8.5% / +13.9% | +5.7% / +9.3% |
| Discord (pretty) | +15.9% / +12.2% | +10.0% / +13.9% | +1.6% / +1.0% | +13.6% / +21.6% | +11.5% / +13.4% | +6.1% / +9.1% |
| Github Events (min) | +30.5% / +35.5% | +20.3% / +16.5% | +16.6% / +19.3% | +21.8% / +34.1% | +23.1% / +22.9% | +23.9% / +28.1% |
| Github Events (pretty) | +40.7% / +36.4% | +31.4% / +29.7% | +19.8% / +17.2% | +18.4% / +25.4% | +16.0% / +16.2% | +17.6% / +17.7% |
| Google Maps (min) | +20.5% / +18.2% | +28.7% / +8.7% | tie / tie | +16.8% / +19.3% | +11.1% / +11.9% | +8.2% / +10.4% |
| Google Maps (pretty) | +35.4% / +29.6% | +25.0% / +44.3% | +10.2% / +3.1% | +23.2% / +23.4% | +13.3% / +18.4% | +7.5% / +9.8% |
| Instruments (min) | +22.4% / +36.7% | +28.8% / +29.2% | +17.3% / +7.1% | +41.4% / +50.7% | +16.4% / +16.5% | +14.8% / +14.7% |
| Instruments (pretty) | +34.4% / +38.9% | +24.1% / +29.4% | +13.1% / +16.6% | +33.7% / +42.2% | +18.2% / +18.4% | +10.7% / +10.5% |
| Marine IK (min) | +29.7% / +28.0% | +55.7% / +50.5% | +52.1% / +50.1% | +26.4% / +26.8% | −8.9% / −9.4% | +2.7% / +4.8% |
| Marine IK (pretty) | +10.3% / +10.4% | +44.1% / +41.8% | +37.7% / +39.9% | +19.6% / +19.3% | +10.2% / +11.0% | +17.6% / +17.5% |
| Mesh (min) | +52.0% / +35.8% | +40.4% / +33.0% | +29.5% / +24.0% | +37.2% / +26.4% | +29.4% / +20.0% | +19.0% / +10.3% |
| Mesh (pretty) | +36.7% / +32.9% | +35.5% / +28.4% | +24.7% / +23.1% | +33.7% / +18.0% | +26.3% / +17.8% | +17.7% / +8.5% |
| Semantic Scholar (min) | +20.1% / +21.2% | +19.5% / +21.6% | +4.2% / +5.4% | +13.0% / +13.8% | +15.8% / +16.3% | +13.5% / +15.2% |
| Semantic Scholar (pretty) | +21.1% / +22.7% | +12.7% / +16.7% | +12.6% / +12.8% | +9.4% / +11.6% | +10.5% / +11.7% | +9.1% / +9.7% |
| Twitter (min) | +43.6% / +46.9% | +24.7% / +27.9% | +21.8% / +21.0% | +25.8% / +29.3% | +24.5% / +26.1% | +17.4% / +18.6% |
| Twitter (pretty) | +41.9% / +38.1% | +27.1% / +27.8% | +22.3% / +20.8% | +12.9% / +12.2% | +16.9% / +18.2% | +9.8% / +11.0% |
| Update Center (min) | +37.2% / +39.5% | +29.0% / +35.0% | +20.7% / +29.1% | +24.5% / +30.7% | +23.3% / +30.8% | +15.1% / +19.9% |
| Update Center (pretty) | +29.0% / +33.9% | +23.7% / +27.1% | +18.8% / +23.0% | +18.4% / +24.2% | +21.9% / +22.8% | +12.5% / +13.4% |

### 9.7 Documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +9.2% / +2.0% | +16.1% / +21.8% | +10.1% / +8.7% | +14.1% / +21.5% | +15.0% / +20.3% | +12.2% / +16.4% |
| Apache Builds (pretty) | +4.2% / +3.4% | +13.1% / +18.2% | −1.5% / +10.0% | +14.2% / +19.8% | +9.9% / +12.4% | +8.7% / +12.2% |
| Canada (min) | +28.8% / +35.4% | +33.7% / +34.1% | +17.1% / +24.9% | +40.8% / +40.8% | +4.2% / +7.0% | +14.2% / +12.8% |
| Canada (pretty) | +39.6% / +39.7% | +31.5% / +35.0% | +16.6% / +11.7% | +12.1% / +12.2% | +7.2% / +7.9% | +8.5% / +5.7% |
| CitmCatalog (min) | +19.5% / +17.7% | +15.5% / +17.1% | +11.3% / +7.5% | +1.8% / tie | tie / −0.3% | +4.6% / +5.0% |
| CitmCatalog (pretty) | +25.2% / +29.1% | +14.9% / +16.3% | +14.4% / +15.9% | +2.7% / +2.7% | +2.1% / +2.6% | +4.8% / +4.6% |
| Discord (min) | +38.3% (n/c) / +55.4% | +47.5% / +54.3% | +16.8% / +11.5% | +29.5% / +42.6% | +44.8% / +59.8% | +24.5% / +30.7% |
| Discord (pretty) | +38.8% / +49.2% | +41.5% / +51.7% | +24.1% / +24.1% | +26.2% / +34.7% | +37.4% / +48.2% | +21.9% / +27.0% |
| Github Events (min) | +71.6% / +78.4% | +71.2% / +68.0% | +44.9% / +54.7% | +43.6% / +52.8% | +39.8% / +42.0% | +44.3% / +47.8% |
| Github Events (pretty) | +64.1% / +72.8% | +60.0% / +62.2% | +44.7% / +47.0% | +31.7% / +38.2% | +34.4% / +36.8% | +32.9% / +33.4% |
| Google Maps (min) | +20.8% / +18.7% | +7.7% / +7.6% | +5.1% / +6.0% | +15.3% / +16.1% | +4.4% / +4.2% | tie / −6.0% |
| Google Maps (pretty) | +19.7% / +21.7% | +9.4% / +15.8% | +9.4% / +4.6% | +14.6% / +17.5% | +4.7% / +6.7% | −5.2% / −3.8% |
| Instruments (min) | +59.0% / +61.0% | +53.4% / +55.1% | +25.4% / +28.6% | +46.8% / +54.9% | +37.9% / +40.1% | +28.6% / +31.8% |
| Instruments (pretty) | +45.5% / +46.7% | +37.4% / +36.9% | +33.9% / +36.8% | +27.9% / +35.5% | +27.8% / +31.4% | +20.0% / +18.8% |
| Marine IK (min) | +63.2% / +56.7% | +78.9% / +76.0% | +70.5% / +68.3% | +56.7% / +55.7% | +44.8% / +44.4% | +44.3% / +45.4% |
| Marine IK (pretty) | +46.4% / +45.5% (n/c) | +63.8% / +59.4% | +64.9% / +63.6% | +40.0% / +39.5% | +39.0% / +38.9% | +43.6% / +44.0% |
| Mesh (min) | +38.6% / +35.7% | +30.9% / +26.7% | +28.7% / +24.1% | +37.9% / +26.7% | +24.6% / +16.9% | +17.4% / +10.1% |
| Mesh (pretty) | +41.6% / +31.2% | +31.0% / +24.7% | +29.3% / +24.2% | +34.2% / +21.6% | +22.3% / +15.3% | +15.7% / +8.2% |
| Semantic Scholar (min) | +66.8% / +76.6% | +33.5% / +35.9% | +22.5% / +28.8% | +34.4% / +38.5% | +30.3% / +32.8% | +30.1% / +32.5% |
| Semantic Scholar (pretty) | +71.1% / +68.4% | +29.4% / +33.6% | +33.5% / +28.5% | +23.8% / +27.8% | +24.0% / +24.4% | +20.5% / +22.0% |
| Twitter (min) | +59.8% / +67.5% | +42.4% / +44.8% | +24.3% / +23.2% | +43.7% / +46.9% | +30.8% / +31.8% | +34.2% / +33.5% |
| Twitter (pretty) | +40.7% / +48.0% | +41.0% / +41.4% | +21.9% / +26.5% | +29.0% / +29.5% | +26.0% / +26.2% | +24.5% / +24.7% |
| Update Center (min) | +41.8% / +49.6% | +25.9% / +31.9% | +25.4% / +23.3% | +16.4% / +19.1% | +23.3% / +29.0% | +9.4% / +8.0% |
| Update Center (pretty) | +36.3% / +46.6% | +27.2% / +29.1% | +10.3% / +17.0% | +11.2% / +12.3% | +19.1% / +22.8% | +3.2% / +4.2% |

### 9.8 Small documents, in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +22.4% / +28.6% | +20.2% / +29.7% | +5.4% / +1.6% | +19.1% / +38.3% | +19.9% / +32.3% | +15.4% / +26.6% |
| Apache Builds (pretty) | +17.1% / +30.1% | +14.3% / +18.8% | +6.9% / +1.5% | +17.3% / +32.6% | +14.3% / +23.7% | +12.2% / +19.2% |
| Canada (min) | +134.8% / +157.4% | +8.6% / +9.1% | +17.0% / +20.1% | +37.6% / +47.3% | +12.1% / +13.9% | +17.9% / +23.2% |
| Canada (pretty) | +122.2% / +155.4% | +6.7% / +7.5% | +7.2% / +25.8% | +37.2% / +42.9% | +13.7% / +13.2% | +21.8% / +23.4% |
| CitmCatalog (min) | +32.5% / +35.7% | +2.1% / +1.9% | +6.7% / +6.2% | −10.8% (n/c) / +14.2% | +9.7% / +13.4% | +16.3% / +16.7% |
| CitmCatalog (pretty) | +26.7% / +29.7% | +2.4% / +4.0% | +7.3% / +4.0% | +7.2% / +16.5% | +1.9% / +5.8% | +12.8% / +14.7% |
| Discord (min) | +15.3% / +39.6% | +15.2% / +25.9% | −2.6% / +4.2% | +18.8% / +46.8% | +17.0% / +30.0% | +6.4% / +13.4% |
| Discord (pretty) | +11.7% / +24.0% | +12.5% / +16.7% | −7.1% / +1.5% | +13.4% / +30.7% | +12.4% / +23.6% | +4.9% / +16.6% |
| Github Events (min) | +23.3% / +27.9% | +13.3% / +17.1% | −4.1% / −6.5% | +11.7% / +20.2% | +21.3% / +31.2% | +11.5% / +15.6% |
| Github Events (pretty) | +16.8% / +19.3% | +2.4% / +8.7% | −2.8% / −2.6% | +11.3% / +22.8% | +16.3% / +18.2% | +5.8% / +8.2% |
| Google Maps (min) | +22.2% / +28.5% | +26.6% / +30.6% | +11.0% / +8.2% | +23.1% / +30.7% | +23.6% / +26.2% | +17.1% / +14.4% |
| Google Maps (pretty) | +18.3% / +18.0% | +29.5% / +37.0% | +1.7% / +3.5% | +27.8% / +32.0% | +23.0% / +23.3% | +13.2% / +10.6% |
| Instruments (min) | +19.9% / +18.8% | +37.0% / +46.9% | +8.1% / +11.2% | +28.0% / +34.5% | +22.9% / +25.3% | +5.8% / +6.8% |
| Instruments (pretty) | +19.2% / +17.4% | +20.8% / +29.2% | +11.3% / +12.8% | +26.5% / +20.3% | +16.6% / +20.6% | +4.7% / +5.0% |
| Marine IK (min) | +110.1% / +129.7% | +16.5% / +23.3% | +27.0% / +23.4% | +41.4% / +51.1% | +17.5% / +20.9% | +24.3% / +27.5% |
| Marine IK (pretty) | +114.7% / +129.2% | +26.2% / +28.1% | +23.1% / +23.0% | +39.8% / +51.5% | +23.0% / +21.9% | +18.1% / +19.7% |
| Mesh (min) | +288.9% / +156.6% | +21.1% / +14.0% | +25.7% / +24.7% | +56.5% / +31.9% | +19.0% / +16.1% | +19.0% / +16.0% |
| Mesh (pretty) | +164.5% / +146.9% | +17.9% / +10.6% | +25.2% / +25.8% | +61.4% / +28.4% | +13.1% / +9.1% | +15.1% / +12.5% |
| Semantic Scholar (min) | +13.6% / +21.9% | +11.9% / +14.3% | −3.7% / −1.0% | +16.7% / −37.2% | +12.5% / +12.8% | +13.9% / +15.2% |
| Semantic Scholar (pretty) | +11.7% / +14.8% | +5.2% / +8.2% | −1.1% / +0.9% | +96.4% / +18.2% | +13.9% / +17.2% | +6.1% / +4.2% |
| Twitter (min) | +25.4% / +30.9% | +6.3% / +12.8% | +0.9% / +4.4% | +17.4% / +38.0% | +12.0% / +20.6% | +4.2% / +8.2% |
| Twitter (pretty) | +17.9% / +25.9% | +4.0% / +8.4% | +1.7% / +0.8% | +14.9% / +29.2% | +10.1% / +15.8% | +2.8% / +5.1% |
| Update Center (min) | +24.6% / +33.5% | +11.4% / +26.1% | +9.1% / +13.6% | +14.9% / +27.2% | +8.1% / +20.6% | +5.3% / +12.2% |
| Update Center (pretty) | +19.8% / +27.0% | tie / +18.1% | −1.4% / +4.3% | +17.0% / +25.6% | +6.8% / +15.9% | −3.0% / +6.1% |

### 9.9 Small documents, keys in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +77.7% / +101.5% | +103.8% / +123.0% | +66.7% / +89.3% | +50.6% / +75.4% | +70.1% / +80.3% | +71.2% / +81.4% |
| Apache Builds (pretty) | +72.9% / +106.0% | +96.2% / +118.6% | +79.3% / +85.6% | +48.8% / +72.9% | +62.0% / +68.8% | +61.6% / +82.4% |
| Canada (min) | +134.9% / +147.8% | +11.4% / +15.3% | +21.5% / +21.1% | +34.0% / +47.0% | +13.3% / +15.2% | +17.6% / +21.7% |
| Canada (pretty) | +127.9% / +139.5% | +14.5% / +17.0% | +17.1% / +24.2% | +33.6% / +38.5% | +15.0% / +15.4% | +21.4% / +24.6% |
| CitmCatalog (min) | +75.6% / +88.4% | +87.4% / +99.0% | +79.1% / +88.8% | +45.5% / +59.8% | +52.1% / +55.9% | +57.2% / +60.5% |
| CitmCatalog (pretty) | +69.1% / +76.5% | +77.2% / +77.6% | +70.5% / +71.1% | +41.1% / +53.7% | +47.2% / +47.9% | +53.6% / +60.6% |
| Discord (min) | +257.4% / +345.9% | +330.4% / +362.3% | +231.9% / +258.5% | +184.9% / +259.9% | +208.5% / +237.0% | +186.9% / +212.9% |
| Discord (pretty) | +108.8% / +329.5% | +300.4% / +338.4% | +225.8% / +273.9% | +181.7% / +223.1% | +178.1% / +203.0% | +183.2% / +209.6% |
| Github Events (min) | +34.0% / +36.9% | +35.5% / +40.8% | +11.3% / +9.8% | +28.4% / +34.8% | +36.9% / +37.5% | +20.9% / +24.4% |
| Github Events (pretty) | +30.3% / +34.4% | +23.7% / +29.4% | +7.0% / +12.7% | +16.4% / +12.7% | +22.0% / +25.4% | +18.8% / +15.6% |
| Google Maps (min) | +23.2% / +18.0% | +26.9% / +27.4% | +3.7% / +6.8% | +18.8% / +27.4% | +8.1% / +8.4% | +6.4% / +9.9% |
| Google Maps (pretty) | +10.9% / +16.6% | +15.9% / +18.2% | −2.5% / −4.2% | +11.2% / +8.9% | +7.5% / +7.9% | +3.2% / +5.5% |
| Instruments (min) | +184.5% / +198.4% | +195.9% / +196.0% | +136.6% / +124.8% | +165.5% / +168.4% | +151.9% / +162.0% | +144.9% / +144.6% |
| Instruments (pretty) | +172.5% / +185.5% | +181.0% / +196.8% | +123.3% / +115.7% | +129.3% / +132.8% | +139.7% / +147.3% | +141.6% / +153.8% |
| Marine IK (min) | +136.6% / +156.5% | +82.7% / +78.9% | +84.7% / +95.8% | +62.7% / +70.4% | +56.7% / +60.7% | +60.5% / +63.0% |
| Marine IK (pretty) | +137.2% / +142.3% | +76.7% / +82.9% | +83.8% / +81.3% | +61.3% / +72.2% | +52.6% / +59.9% | +48.7% / +52.5% |
| Mesh (min) | +175.5% / +152.8% | +58.0% / +64.4% | +59.9% / +66.1% | +78.8% / +59.4% | +47.3% / +48.0% | +47.3% / +45.8% |
| Mesh (pretty) | +165.6% / +160.1% | +56.9% / +54.6% | +54.1% / +61.0% | +68.4% / +47.3% | +39.0% / +37.2% | +40.8% / +37.5% |
| Semantic Scholar (min) | +107.9% / +112.4% | +78.5% / +89.4% | +38.3% / +43.7% | +65.4% / +88.0% | +71.6% / +69.7% | +56.3% / +68.0% |
| Semantic Scholar (pretty) | +89.2% / +112.8% | +66.2% / +81.8% | +29.2% / +32.0% | +62.0% / +75.5% | +58.6% / +59.6% | +46.0% / +51.2% |
| Twitter (min) | +163.3% / +179.5% | +131.1% / +128.2% | +76.4% / +78.2% | +124.0% / +131.1% | +98.9% / +101.3% | +76.8% / +84.1% |
| Twitter (pretty) | +161.1% / +172.2% | +116.4% / +112.8% | +65.2% / +69.9% | +118.7% / +122.4% | +86.1% / +93.2% | +75.4% / +82.2% |
| Update Center (min) | +87.7% / +107.4% | +67.6% / +80.0% | +46.9% / +57.5% | +56.8% / +69.7% | +39.7% / +52.1% | +34.0% / +47.1% |
| Update Center (pretty) | +82.0% / +99.5% | +48.6% / +64.7% | +41.5% / +50.4% | +45.5% / +43.4% | +31.6% / +44.3% | +39.6% / +42.8% |

### 9.10 Small documents, sparse fields in order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +31.1% / +33.6% | +26.5% / +28.4% | +15.6% / +11.1% | +31.8% / +46.4% | +23.0% / +28.1% | +32.9% / +43.3% |
| Apache Builds (pretty) | +29.5% / +36.3% | +28.7% / +32.6% | +14.1% / +11.8% | −29.0% / +43.5% | +18.4% / +28.4% | +26.4% / +27.6% |
| Canada (min) | +27.5% / +35.5% | +34.6% / +38.7% | +6.8% / +13.7% | +29.7% / +30.5% | +11.8% / +14.6% | +19.6% / +25.4% |
| Canada (pretty) | +52.8% / +62.8% | +37.3% / +35.8% | +11.4% / +17.9% | +23.7% / +25.8% | +13.9% / +14.0% | +19.9% / +20.9% |
| CitmCatalog (min) | +42.6% / +43.1% | +20.3% / +24.2% | +20.5% / +29.0% | +24.6% / +30.9% | +15.7% / +18.8% | +26.8% / +22.8% |
| CitmCatalog (pretty) | +39.0% / +42.0% | +17.4% / +21.2% | +20.9% / +20.3% | +4.7% / +12.3% | +13.5% / +15.6% | +25.4% / +22.9% |
| Discord (min) | +33.5% / +36.3% | +17.7% / +22.2% | +2.0% / +5.6% | +15.7% / +21.5% | +12.2% / +15.6% | +7.9% / +5.7% |
| Discord (pretty) | +32.1% / +36.8% | +19.1% / +14.2% | +7.1% / +10.6% | +14.9% / +17.5% | +15.2% / +21.8% | +4.7% / tie |
| Github Events (min) | +30.5% / +36.1% | +19.4% / +19.4% | +4.2% / +7.1% | +30.2% / +26.1% | +25.5% / +33.3% | +25.0% / +27.5% |
| Github Events (pretty) | +36.1% / +46.6% | +22.4% / +23.1% | +7.4% / +9.7% | +21.9% / +28.1% | +17.5% / +22.2% | +16.3% / +21.0% |
| Google Maps (min) | +18.6% / +24.3% | +33.5% / +40.3% | +0.6% / +2.4% | +14.9% / +14.8% | +2.4% / +6.7% | +9.3% / +9.5% |
| Google Maps (pretty) | +35.0% / +32.5% | +55.0% / +57.3% | +5.1% / +4.4% | +23.3% / +27.4% | +12.8% / +13.5% | +6.1% / +5.7% |
| Instruments (min) | +44.6% / +53.3% | +35.1% / +33.4% | +5.3% / +5.6% | +29.9% / +40.4% | +10.6% / +15.7% | +12.8% / +14.8% |
| Instruments (pretty) | +36.6% / +49.2% | +28.4% / +33.3% | +15.1% / +12.5% | +24.0% / +28.1% | +10.2% / +12.2% | +5.4% / +10.5% |
| Marine IK (min) | +20.3% / +27.9% | +35.4% / +42.2% | +28.4% / +26.0% | +18.3% / +19.7% | +11.5% / +17.5% | +13.3% / +14.0% |
| Marine IK (pretty) | +16.5% / +20.9% | +42.6% / +41.0% | +35.4% / +36.0% | +18.5% / +14.6% | +12.1% / +17.2% | +15.7% / +15.7% |
| Mesh (min) | +183.7% / +53.8% | +51.3% / +32.0% | +30.6% / +25.8% | +129.3% / +18.2% | +19.8% / +8.5% | +25.4% / +10.6% |
| Mesh (pretty) | +152.0% / +43.1% | +41.9% / +25.2% | +32.5% / +26.7% | +94.6% / +8.4% | +15.6% / +8.6% | +22.0% / +9.7% |
| Semantic Scholar (min) | +36.9% / +46.6% | +25.5% / +24.9% | −1.0% / tie | +6.2% / +14.7% | +7.4% / +9.9% | +2.2% / +7.0% |
| Semantic Scholar (pretty) | +32.2% / +39.3% | +19.4% / +16.1% | +8.4% / +12.0% | +6.1% / +4.5% | +1.5% / +5.3% | +1.4% / +1.5% |
| Twitter (min) | +34.2% / +35.5% | +20.8% / +22.0% | +2.4% / +9.1% | +12.0% / +11.7% | +5.1% / +5.7% | tie / +2.8% |
| Twitter (pretty) | +29.8% / +27.6% | +16.2% / +18.9% | tie / +3.7% | +4.5% / +2.4% | +3.7% / +6.3% | tie / +3.1% |
| Update Center (min) | +50.9% / +58.1% | +24.0% / +30.2% | +21.7% / +19.8% | +19.4% / +24.9% | +13.2% / +16.6% | +18.0% / +25.2% |
| Update Center (pretty) | +48.9% / +59.0% | +15.8% / +19.2% | +15.5% / +16.4% | +8.4% / +18.6% | +12.7% / +17.7% | +17.1% / +17.4% |

### 9.11 Small documents, sparse fields in reverse order

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (min) | +15.4% / +24.9% | +17.6% / +24.7% | +8.2% / +1.0% | +10.1% / +21.4% | +12.2% / +12.9% | +16.1% / +22.8% |
| Apache Builds (pretty) | +22.7% / +17.2% | +11.6% / +16.6% | −2.3% / −1.1% | +9.0% / +22.9% | +4.6% / +6.6% | +15.7% / +16.2% |
| Canada (min) | +27.3% / +32.2% | +26.3% / +30.7% | tie / −1.5% | −39.4% (n/c) / +124.4% (n/c) | +7.3% / −1.4% | +13.4% / +15.1% |
| Canada (pretty) | +44.8% / +38.1% | +30.1% / +35.0% | +15.5% / +18.2% | +114.9% / +92.7% (n/c) | +6.5% / +5.6% | +11.9% / +14.1% |
| CitmCatalog (min) | +43.0% / +51.8% | +24.8% / +27.0% | +4.0% / −1.2% | +11.2% / +4.8% | +2.0% / +2.5% | +10.9% / +13.5% |
| CitmCatalog (pretty) | +36.6% / +46.8% | +18.0% / +16.9% | +12.1% / +13.0% | +12.3% / +7.3% | +0.8% / +3.3% | +9.0% / +9.9% |
| Discord (min) | +67.9% / +92.7% | +76.5% / +68.2% | +24.6% / +30.9% | +43.4% / +59.0% | +44.9% / +52.2% | +31.5% / +34.0% |
| Discord (pretty) | +64.2% / +78.5% | +64.7% / +71.0% | +37.6% / +46.4% | +30.5% / +40.8% | +35.7% / +44.0% | +26.4% / +25.8% |
| Github Events (min) | +66.2% / +74.1% | +36.9% / +48.6% | +21.8% / +31.1% | +33.0% / +30.2% | +34.8% / +40.6% | +38.8% / +35.9% |
| Github Events (pretty) | +54.7% / +70.3% | +36.5% / +35.9% | +28.9% / +31.7% | +18.5% / +19.8% | +25.4% / +28.9% | +24.1% / +23.2% |
| Google Maps (min) | +16.6% / +18.3% | +8.5% / +12.3% | +6.6% / +9.6% | +9.6% / +17.0% | +3.4% / +4.0% | +4.6% / +2.0% |
| Google Maps (pretty) | +19.8% / +23.0% | +10.1% / +14.6% | +4.5% / +7.2% | +16.1% / +16.1% | +3.4% / +8.6% | tie / tie |
| Instruments (min) | +78.4% / +83.0% | +53.6% / +63.6% | +29.4% / +30.2% | +35.0% / +44.4% | +28.4% / +36.0% | +30.0% / +35.5% |
| Instruments (pretty) | +59.6% / +58.1% | +33.5% / +39.9% | +35.2% / +34.4% | +23.7% / +25.7% | +20.3% / +25.5% | +23.0% / +18.1% |
| Marine IK (min) | +51.8% / +39.6% | +58.9% / +48.9% | +53.0% / +74.3% | +45.5% / +52.0% (n/c) | +23.7% / +23.0% | +35.1% / +39.2% |
| Marine IK (pretty) | +56.3% / +57.0% | +56.9% / +54.5% | +53.2% / +52.3% | +17.8% / +23.0% | +27.7% / +24.5% | +33.3% / +34.7% |
| Mesh (min) | +181.4% / +48.8% | +41.3% / +21.6% | +32.8% / +21.4% | +102.5% / +17.7% | +19.5% / +7.6% | +19.7% / +4.3% |
| Mesh (pretty) | +164.5% / +49.8% | +36.1% / +19.6% | +30.8% / +23.2% | +95.8% / +17.4% | +13.6% / +7.3% | +16.8% / +1.3% |
| Semantic Scholar (min) | +86.0% / +108.0% | +45.9% / +55.6% | +17.4% / +21.8% | +38.7% / +37.9% | +18.1% / +22.8% | +13.8% / +16.5% |
| Semantic Scholar (pretty) | +77.3% / +88.1% | +39.5% / +42.9% | +18.6% / +20.2% | +16.9% / +16.6% | +12.8% / +15.3% | +7.4% / +9.4% |
| Twitter (min) | +50.0% / +55.5% | +29.8% / +32.6% | +2.5% / +10.3% | +28.2% / +23.0% | +10.9% / +13.7% | +11.5% / +11.0% |
| Twitter (pretty) | +36.4% / +46.4% | +27.2% / +25.9% | +6.6% / +7.0% | +19.1% / +11.9% | +10.1% / +10.5% | +8.4% / +8.5% |
| Update Center (min) | +61.8% / +68.6% | +28.7% / +24.8% | +16.4% / +17.4% | +15.6% / +19.2% | +17.1% / +18.3% | +20.6% / +18.3% |
| Update Center (pretty) | +59.0% / +54.5% | +21.6% / +16.9% | +13.4% / +12.2% | +7.2% / +6.3% | +10.3% / +12.0% | +14.7% / +16.5% |

### 9.12 Streams

| Build | simdjson's benchmarks W-T-L | Corpus, in order W-T-L | Corpus, reverse W-T-L | Total W-T-L |
|---|---|---|---|---|
| AMD Windows / MSVC | 4-0-2 | 12-2-0 | 14-0-0 | 30-2-2 |
| AMD Linux / Clang | 6-0-0 | 14-0-0 | 14-0-0 | 34-0-0 |
| AMD Linux / GCC | 6-0-0 | 13-0-1 | 12-0-2 | 31-0-3 |
| Intel Windows / MSVC | 3-1-2 | 14-0-0 | 14-0-0 | 31-1-2 |
| Intel Linux / Clang | 5-0-1 | 14-0-0 | 14-0-0 | 33-0-1 |
| Intel Linux / GCC | 6-0-0 | 14-0-0 | 13-0-1 | 33-0-1 |
| **All** | **30-1-5** | **81-2-1** | **81-0-3** | **192-3-9** |

**Amazon Cellphones and Stream Formats:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Amazon Cellphones (NDJSON) | −1.9% | +18.2% | +17.9% | −2.9% | +16.0% | +32.1% |
| Large Amazon Cellphones (NDJSON) | −5.2% | +7.7% | +4.0% | tie | +20.0% | +36.7% |
| Stream Formats Small (NDJSON) | +11.8% | +2.8% (n/c) | +6.7% (n/c) | +17.9% | +9.3% | +7.7% |
| Stream Formats Small (comma) | +61.7% | +91.8% | +92.0% | +78.4% (n/c) | +114.9% | +117.0% |
| Stream Formats Large (NDJSON) | +27.3% | +2.5% | +25.0% | −3.5% | −4.3% | +12.9% |
| Stream Formats Large (comma) | +41.1% | +6.0% | +33.6% | +3.2% | +3.8% | +18.7% |

**Corpus record streams, in order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +11.3% | +26.7% | +5.7% | +28.3% | +31.3% | +21.1% |
| Apache Builds (comma) | +20.7% | +32.8% | +14.4% | +40.2% (n/c) | +42.5% | +39.4% |
| CitmCatalog (NDJSON) | tie | +8.4% | +5.4% | +10.2% | +9.4% | +13.6% |
| CitmCatalog (comma) | +20.1% (n/c) | +19.8% | +27.7% | +20.8% | +29.1% | +39.6% |
| Google Maps (NDJSON) | +29.0% | +15.1% | −0.8% | +35.6% (n/c) | +23.8% | +15.8% |
| Google Maps (comma) | +25.5% (n/c) | +27.3% | +13.4% | +46.0% (n/c) | +34.8% | +32.9% |
| Instruments (NDJSON) | +31.4% | +46.2% | +12.2% | +54.4% | +36.8% | +12.4% |
| Instruments (comma) | +49.3% | +53.8% | +33.8% | +66.9% | +61.3% | +55.3% |
| Semantic Scholar (NDJSON) | tie | +6.1% (n/c) | +1.6% | +15.9% | +7.7% | +8.4% |
| Semantic Scholar (comma) | +10.9% | +24.9% (n/c) | +7.1% | +14.3% | +15.8% | +16.4% |
| Twitter (NDJSON) | +24.7% | +6.4% | +1.0% | +25.0% | +13.9% | +6.7% |
| Twitter (comma) | +35.4% | +22.4% | +21.7% | +30.4% | +34.8% | +36.4% |
| Update Center (NDJSON) | +8.2% (n/c) | +14.4% | +2.2% | +19.8% | +13.2% | +5.9% |
| Update Center (comma) | +18.1% (n/c) | +20.7% | +14.1% | +26.2% | +26.2% | +17.4% |

**Corpus record streams, keys in reverse order:**

| Test | AMD MSVC | AMD Linux Clang | AMD Linux GCC | Intel MSVC | Intel Linux Clang | Intel Linux GCC |
|---|---|---|---|---|---|---|
| Apache Builds (NDJSON) | +12.3% | +18.4% | +4.7% | +21.4% | +22.0% | +15.9% |
| Apache Builds (comma) | +15.2% (n/c) | +36.2% | +22.1% | +37.5% | +39.5% | +34.2% |
| CitmCatalog (NDJSON) | +31.9% (n/c) | +44.5% | +44.6% | +20.0% | +23.9% | +35.0% |
| CitmCatalog (comma) | +39.8% | +64.0% | +69.1% | +35.6% | +44.4% | +60.5% |
| Google Maps (NDJSON) | +11.0% | +10.6% | −14.2% | +10.2% | +4.0% | −1.7% |
| Google Maps (comma) | +10.1% | +15.8% | −5.0% | +19.5% | +12.3% | +10.4% |
| Instruments (NDJSON) | +78.3% | +53.6% | +17.8% | +43.3% | +34.4% | +25.0% |
| Instruments (comma) | +147.7% | +75.5% | +39.3% | +54.9% | +58.8% | +57.3% |
| Semantic Scholar (NDJSON) | +82.6% | +81.8% | +57.9% | +77.0% (n/c) | +79.8% | +73.9% |
| Semantic Scholar (comma) | +85.7% (n/c) | +119.6% (n/c) | +69.3% (n/c) | +87.5% | +91.7% | +83.2% |
| Twitter (NDJSON) | +197.4% | +132.8% | +105.3% | +170.7% | +125.7% | +119.8% |
| Twitter (comma) | +204.5% | +134.5% | +117.8% | +168.3% | +138.4% | +134.3% |
| Update Center (NDJSON) | +85.4% | +91.3% | +79.1% | +81.2% | +82.0% | +78.9% |
| Update Center (comma) | +105.3% | +103.9% | +93.9% | +90.8% | +93.9% | +92.3% |

### 9.13 What the results show

- **Reverse order wins almost everywhere.** Jsonifier won 573 of the 576 reverse results. Five of the six builds won all 96 of theirs; AMD Linux/GCC lost prettified Google Maps Small in both runs (−2.5% fresh, −4.2% reused) and tied minified Google Maps (reused). On the documents whose objects have many fields (Discord, Twitter, Instruments) the full-size margin runs from +89.5% (Twitter pretty, AMD Linux/GCC, reused) to +412.3% (Discord min, AMD Linux/Clang, reused), and the small-document margin from +65.2% to +362.3%.
- **simdjson's AVX-512 kernel does not close the reverse-order gap.** On AMD Linux/Clang, simdjson reads Discord Reverse (pretty, fresh) at 211.1 MiB/s and Jsonifier at 954.8 MiB/s; on Intel Linux/Clang the figures are 229.8 and 751.0 MiB/s. simdjson's rescans are bound by how many keys it walks, not by how fast stage 1 runs, so a wider stage-1 kernel cannot shorten them.
- **AMD Linux/GCC holds 21 of the 40 losses.** 10 are small documents read in order: Github Events Small in both forms and both runs (−2.6% to −6.5%), Semantic Scholar Small (minified in both runs, prettified fresh, −1.0% to −3.7%), Discord Small in both forms (fresh, −2.6% and −7.1%) and prettified Update Center Small (fresh, −1.4%). Its other 11 are 2 full-size in-order reads (prettified Update Center, −5.0%, and Semantic Scholar, −1.8%, both reused), 2 reverse reads and 7 sparse ones. None is larger than 7.1%.
- **The same compiler on Intel loses 4 results,** 3 of them Google Maps read sparse in reverse (−3.8% to −6.0%) and one prettified Update Center Small read in order (fresh, −3.0%). It won Github Events Small in every pattern and both runs.
- **Clang loses minified Marine IK on Intel and minified CitmCatalog on AMD.** Intel Linux/Clang lost 7 results: minified Marine IK read in order (−4.2% fresh, −4.9% reused) and sparse (−8.9% and −9.4%), String POD (fresh, −3.2%), and two sparse-reverse reads by −1.4% or less. AMD Linux/Clang lost only minified CitmCatalog read in order (−2.3% fresh, −1.9% reused).
- **MSVC has the fewest losses and the largest.** It lost 2 results on AMD and 4 on Intel. On AMD they are Int64 POD (−17.4%) and prettified Semantic Scholar read in order (fresh, −16.3%, not converged). On Intel they are minified Canada Small read sparse in reverse (fresh, −39.4%, not converged), minified Semantic Scholar Small read in order (reused, −37.2%), prettified Apache Builds Small read sparse (fresh, −29.0%) and minified CitmCatalog Small read in order (fresh, −10.8%, not converged). Jsonifier won each of the document tests in the other allocation mode.
- **POD.** Jsonifier won 34 of the 36 POD results, losing Int64 on AMD Windows/MSVC and String (fresh) on Intel Linux/Clang.
- **Streams:** Jsonifier won 192 of 204. On simdjson's own benchmarks it went 30-1-5: MSVC lost Amazon Cellphones on both processors (−1.9% on AMD, −2.9% on Intel) and Large Amazon Cellphones on AMD (−5.2%), tying it on Intel, and Stream Formats Large as NDJSON lost on Intel under MSVC (−3.5%) and Linux/Clang (−4.3%). The corpus streams went 162-2-4, and all 4 losses are Google Maps under GCC: read in order as NDJSON on AMD (−0.8%), and read in reverse on AMD (−14.2% NDJSON, −5.0% comma) and on Intel (−1.7% NDJSON). Twitter read in reverse wins on all six builds in both forms (+105.3% to +204.5%).
- **Convergence.** The two Intel Linux builds converged on every result. The other four left 6 to 20 of their 390 single-document results and 2 to 7 of their 34 streaming results unconverged.

## 10. Limitations

- **macOS holds most single-document losses:** 13 on Clang and 11 on GCC, of 28, with the other 4 on Linux/GCC. 20 of the 28 are small documents, where Jsonifier's fixed per-parse cost weighs more.
- **Google Maps and Marine IK lose the most.** Across the five builds of §7, Google Maps has 7 losses and Marine IK 5, of 28; Apache Builds and Canada have 3 each, and no other document more than 2. On the AVX-512 builds, Semantic Scholar has 7 of the 40, and CitmCatalog and Google Maps 5 each.
- **Many macOS results did not converge.** 119 of the 1,950 single-document results did not converge: 61 on macOS/Clang, 56 on macOS/GCC and 1 each on Windows/MSVC and Linux/Clang. 38 of the 170 streaming results did not converge: 24 on macOS/Clang and 14 on macOS/GCC. The macOS hosts are shared virtual machines, and their numbers are the least reliable in this paper.
- **The AVX-512 builds ran on shared cloud runners.** §9's six builds used shared virtual machines with three different processors, so their results cannot be set directly against §7's to isolate the effect of AVX-512. 51 of their 2,340 single-document and 18 of their 204 streaming results did not converge.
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

Across 1,950 single-document results on five AVX2 and NEON builds, covering full-size and small documents, Jsonifier won 1,889, tied 33 and lost 28. On reverse reads it won 478 of 480 at both sizes. Reusing the output objects speeds up both libraries and leaves the verdicts largely unchanged (954-17-14 fresh, 935-16-14 reused). The main remaining targets are sparse reads of small documents and the macOS builds.

The design also carries over to streams. Because each streamed document is an ordinary `generic::generic_document<false>` bound to the parser's shared cursor, `iterateMany` needed no new reading machinery, only windowing and document boundaries. Letting the reader's own cursor report where each document ended removes the up-front boundary pass for whitespace-delimited streams. Across 170 streaming results, Jsonifier won 166, tied 2 and lost 2, and it lost none of the 140 corpus record-stream results. Both losses are the Amazon Cellphones streams on Windows/MSVC.

The lead holds against simdjson's own AVX-512 kernel, on builds that were run once. On three AMD and three Intel builds, Jsonifier won 2,280 of 2,340 single-document results, tied 20 and lost 40, won 573 of 576 reverse results, and won 192 of 204 streaming results; a wider stage 1 does not shorten simdjson's rescans. On those builds the main target is GCC on AMD, which holds 21 of the 40 losses, about half of them small documents read in order.

The main engineering lesson is in §5: an index over the whole document made the target workload 2.1–2.4x *slower*. Make the in-order read cost nothing, and only pay for an index on objects whose access pattern shows it is needed.

## 12. Dedication

This paper is dedicated to the author's Little Buddy.

## References

1. simdjson. https://github.com/simdjson/simdjson
2. Nihilai Collective Corp. "Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier." Nihilai Collective Corp, 2026.
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
