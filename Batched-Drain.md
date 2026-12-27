# Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

---

## Abstract

Structural indexing, the transformation of raw JSON text into a compact tape of structural character positions, has been the foundational pass of every high-performance JSON parser since simdjson established the SIMD two-stage paradigm in 2019. This paper documents the architecture of Jsonifier's stage-1 implementation and contrasts it point-by-point against simdjson's generic stage 1 (json_structural_indexer.h, master branch, retrieved July 2026). We identify six architectural divergences: (1) a batched bit-drain that decouples mask production from tape emission; (2) an AVX-512 compress drain that is the batched architecture's native drain rather than an override retrofitted into a word-interleaved one; (3) per-compiler step geometry ranging from 128 bytes to 512 bytes per iteration; (4) UTF-8 validation confined to string bytes and moved out of stage 1, on AVX-512 fused register-by-register into the loop that unescapes the string, where simdjson validates the entire buffer in stage 1, as filler work on every block its scan loads; (5) a compile-time minified specialization that deletes whitespace classification from the scan entirely; and (6) precomputed popcount accumulation replacing incremental tail advancement. For short inputs, a lone-value scan writes a single scalar's tape with no vector work, and a width-tiered tail classifies a final remainder of at most 32 bytes with narrower registers and no scan loop at all. We further argue that validation placement should follow access patterns: Jsonifier deliberately places unescaped-control-character validation in stage 2, where string bytes are already resident in registers, rather than in stage 1, and we present full conformance results across an 8-configuration test matrix as evidence that this placement loses no correctness. Benchmarks across eleven platform/compiler combinations (five AVX2/NEON, three AVX-512 on AMD and three on Intel) give 296 wins, 9 ties and 14 losses against simdjson over 319 tests, with all 87 AVX2 tests and all 87 AMD tests won. A structural-tape comparison across eight builds confirms that both libraries emit identical structural positions, 4,312,236 per build, with zero mismatches. Every benchmark and every correctness check in this paper ran against the same Jsonifier library code.

---

## 1. Introduction

In 2019, Langdale and Lemire [1] demonstrated that JSON parsing need not be a byte-at-a-time state machine. simdjson's two-stage architecture (a SIMD-heavy first pass that locates every structural character and validates UTF-8, followed by a second pass that materializes values using the resulting index) established the design vocabulary that every subsequent high-performance parser has worked within. Jsonifier is no exception: its stage 1 is a direct descendant of that lineage. The odd-backslash escape-resolution arithmetic, the prefix-XOR in-string masking, the pseudo-structural character definition, and the lookup4 UTF-8 validation tables all trace their ancestry to simdjson, and Jsonifier's source acknowledges this debt explicitly.

This paper is not about the shared foundation. It is about the divergences: the places where Jsonifier's stage 1 departs from simdjson's design, why those departures were made, and what they are worth empirically. Some of the divergences are microarchitectural (how bit masks are drained to the tape), some are build-system-level (per-compiler tuning of loop geometry), and one is philosophical (where in the pipeline validation belongs). Together they produce a stage 1 that wins the large majority of head-to-head benchmark comparisons across eleven platform/compiler combinations, emits a structural tape identical to simdjson's on every tested document, and passes the complete JSON conformance suite in all eight of Jsonifier's tested parse-option configurations.

The scope of this paper is stage 1 only: the pass that consumes raw bytes and produces the structural index tape. The overall fused parse architecture, on-demand key handling, out-of-order key resolution, and stage-2 value materialization are covered in the companion paper, "Two Stages, On Demand" [5]. Where a design decision in stage 1 only makes sense in light of a stage-2 property, we state the property and defer the details.

The remainder of this paper proceeds as follows. Section 2 briefly establishes the shared foundation to make the divergences legible. Sections 3 through 8 present the six divergences in order of impact: the batched drain (§3), the AVX-512 compress drain (§4), per-compiler step geometry (§5), UTF-8 validation confined to string bytes (§6), the minified specialization (§7), and tape accounting (§8). Section 9 presents a case study in validation placement, namely the placement of control-character validation in stage 2 rather than stage 1, with conformance results. Section 10 presents AVX2 and NEON benchmark results and structural-tape equivalence against simdjson. Section 11 does the same for AVX-512, where the compress drain of §4 runs. Section 12 states limitations honestly. Section 13 concludes.

---

## 2. Shared Foundation

Both parsers define stage 1's job identically: given a buffer of bytes, emit the position of every *pseudo-structural* character. A character is pseudo-structural if it is a structural operator (`{`, `}`, `[`, `]`, `:`, `,`), a quote delimiting a string, or the first character of a scalar token (a number, `true`, `false`, or `null`); that is, a scalar character whose predecessor is whitespace, a structural character, or a closing quote. Everything inside strings is opaque to stage 1 except for the machinery needed to know *where the strings are*.

That machinery is the string-scanning core, and it is where the two implementations are most alike, because the underlying arithmetic is close to canonical. Backslash escape resolution uses the odd-bits trick: given a 64-bit mask of backslash positions, the expression

```cpp
JSONIFIER_INLINE uint64_t nextEscapeAndTerminalCodeImpl(const uint64_t potentialEscape) noexcept {
	static constexpr uint64_t oddBits{ 0xAAAAAAAAAAAAAAAAULL };
	const uint64_t maybeEscaped              = potentialEscape << 1;
	const uint64_t maybeEscapedAndOddBits    = maybeEscaped | oddBits;
	const uint64_t evenSeriesCodesAndOddBits = maybeEscapedAndOddBits - potentialEscape;
	return evenSeriesCodesAndOddBits ^ oddBits;
}
```

computes, in four scalar operations with a single carry-propagating subtraction, which characters are escaped by an odd-length run of preceding backslashes. A one-bit `nextIsEscaped` carry threads runs of backslashes across 64-bit word boundaries. Jsonifier's `rope_detector::nextEscapeAndTerminalCode` is structurally the same computation as simdjson's `json_string_scanner`, including the zero-backslash fast path that consumes only the carry.

In-string masking uses prefix XOR over the mask of unescaped quotes: every byte position between an opening and closing quote receives a 1 bit. On x86, Jsonifier computes this with a carry-less multiply against all-ones (`_mm_clmulepi64_si128`), the same PCLMULQDQ trick simdjson uses. On NEON targets with the cryptographic extension, the same product comes from a polynomial multiply (`vmull_p64`). Without it, and in the scalar fallback, a six-step Hillis-Steele XOR scan (`bitmask ^= bitmask << 1; ... << 32;`) produces the identical result. Jsonifier keeps the complement of that mask, the bytes *outside* strings, and a sign-extension of its final bit (`static_cast<int64_t>(outsideString) >> 63`) carries the state to the next word.

One structural refinement worth noting even in this "shared" section: on x86, Jsonifier's `rope_detector::next` branches on whether the word contains any quotes at all:

```cpp
return quotes ? finishNext() : finishNextNoQuotes();
```

The no-quote path skips the prefix-XOR entirely, simply propagating `prevOutsideString`. For documents with long quote-free stretches (numeric arrays such as canada.json), this deletes the carry-less multiply from the majority of iterations. The branch is well-predicted precisely because such documents are homogeneous. Two targets do without it and always compute the prefix XOR: AVX-512 builds made on Intel processors, and NEON.

The UTF-8 validation tables are likewise shared ancestry: the three-shuffle lookup4 classification (byte1High, byte1Low, byte2High) with saturating-subtraction continuation checks is simdjson's algorithm. Jsonifier replicates the 16-entry tables to full register width (16, 32, or 64 bytes) at compile time via constexpr generator lambdas, so the same table constants serve SSE, AVX2, AVX-512, NEON, and SVE2 without per-ISA table definitions. Where the *placement* of validation differs, §6 covers it.

Having established what is shared, everything that follows is divergence.

---

## 3. Divergence 1: The Batched Drain

The single largest architectural difference between the two stage-1 implementations is *when tape emission happens relative to mask production*.

### 3.1 simdjson: interleaved word-granular drain

simdjson's inner loop [2] processes 128 bytes per step as two 64-byte blocks. For each block, `json_structural_indexer::next` computes the structural mask, then immediately calls `bit_indexer::write` on the *previous* iteration's mask: a one-iteration software pipeline. `write` is the drain: it early-exits on a zero mask, popcounts, then extracts indices via a stepped unroll (`write_indexes_stepped` with STEP=4 up to a threshold of 24 set bits, falling back to a scalar loop beyond). Each extraction iteration is a serial dependency chain: trailing-zero count, store, clear-lowest-bit, repeat. Mask production and tape emission are interleaved at 64-bit-word granularity throughout the entire parse.

The consequence is that the drain's serial chain sits directly on the critical path between consecutive scan iterations. simdjson's in-source performance notes describe the mitigation: pipe two inputs at once so the scan of block N+1 can proceed while the drain of block N executes. This works, but it caps the overlap window at exactly one block, and it hard-codes that pipelining decision into the structure of the code.

### 3.2 Jsonifier: batch, then drain

Jsonifier separates the two phases completely. `processBlocks` runs the scan for up to `simdBlocksPerStep` consecutive 64-byte blocks, 2, 4 or 8 blocks (128 to 512 bytes) depending on the target (§5), since the unrolled `if constexpr` chain supports at most 8 blocks per step. It stores each block's structural mask and its popcount into two stack arrays:

```cpp
array<uint64_t, simdBlocksPerStep> bitsArr;
array<uint64_t, simdBlocksPerStep> cntsArr;
processBlocksImpl<0>(bitsArr, cntsArr, blockPtr, ...);
processBlocksImpl<1>(bitsArr, cntsArr, blockPtr, ...);
...
add_tape_values<make_integer_sequence<simdBlocksPerStep>>::impl(bitsArr, cntsArr, tape + tapeCount, stepBaseIndex);
```

Only after the entire step's masks exist does `add_tape_values` drain them all, with a fold expression walking the lanes. Each lane's position on the tape is worked out beforehand from the counts, by `laneOffsets`, a small tree of adds. The generic (non-AVX-512) drain, the one every target in §10's sweep executes, is:

```cpp
template<bool gateQuotes = true> JSONIFIER_INLINE static void impl(const array<uint64_t, blocksPerStep>& __restrict bitsArr,
	const array<uint64_t, blocksPerStep>& __restrict cnts, write_structural_index_ptr tape, size_type strIdx) noexcept {
	const array<uint64_t, blocksPerStep> offsets{ laneOffsets(cnts) };
	(drainLane<indices, gateQuotes>(bitsArr, cnts, tape + offsets[tag<indices>{}], strIdx), ...);
}
```

(The AVX-512 `add_tape_values` of §4, selected by `#if JSONIFIER_AVX512` in `simd/add_tape_values.hpp`, has the same fold over the lanes and the same `laneOffsets` call. Its `impl` also builds two registers once per step and passes them to every lane.)

The performance argument is about the out-of-order window. Each lane's drain is still a serial tzcnt/blsr chain internally, but *adjacent lanes' chains are independent of each other*: lane 3's extraction does not consume lane 2's extracted values, only its precomputed count for the offset, and all counts were computed during the scan phase. A modern out-of-order core can therefore overlap the drain chains of multiple lanes with each other, and overlap the entire drain phase with the loads and shuffles of the *next* step's scan, without the source code dictating a fixed pipeline depth. Where simdjson hand-schedules a two-block pipeline, Jsonifier hands the scheduler a wide field of independent work and lets the hardware find the overlap.

The batch structure also creates the precondition for the AVX-512 result in the next section: with masks and counts materialized in arrays, the drain becomes a pluggable unit that can be replaced wholesale per ISA, rather than a routine welded into the scan loop.

---

## 4. Divergence 2: The AVX-512 Compress Drain in a Batched Context

In May 2022, Lemire published "Fast bitset decoding using Intel AVX-512" [4] and opened simdjson issue #1812 [3], proposing that the AVX-512 kernel's index extraction be rebuilt around the compress instructions rather than scalar tzcnt loops. simdjson's AVX-512 kernel realizes this: its generic stage 1 keeps the scalar stepped drain as the default and exposes the `SIMDJSON_GENERIC_JSON_STRUCTURAL_INDEXER_CUSTOM_BIT_INDEXER` hook, through which the AVX-512 kernel substitutes a compress-based `bit_indexer::write`. Both libraries therefore use compress-instruction extraction on AVX-512; the technique itself is Lemire's, and this paper claims no priority on it.

The divergence is *where the technique sits in the surrounding architecture*, and it is a direct corollary of §3. In simdjson, the compress drain is a kernel-specific override slotted into a drain that remains interleaved with the scan at 64-bit-word granularity: `write` is still invoked per word from within `next`, still popcounts at drain time, and still advances the tail incrementally, with the compress instructions replacing only the innermost extraction loop of that structure. In Jsonifier, the batched-drain separation makes the compress path the structurally native drain: an entire step's masks and popcounts already exist in `bitsArr`/`cntsArr` when the drain begins, so the compress extraction runs over all lanes back-to-back, its per-lane tape offsets are sums of counts computed during the scan phase, and none of its branches depend on drain-time work. The per-lane drain is:

```cpp
template<uint64_t index> JSONIFIER_INLINE static void drainLane(const __m512i compressionMask, const __m512i strIdxVec,
	const array<uint64_t, blocksPerStep>& __restrict bitsArr, const array<uint64_t, blocksPerStep>& __restrict cnts, write_structural_index_ptr tape) noexcept {
	uint64_t bits{ bitsArr[tag<index>{}] };
	const uint64_t count{ cnts[tag<index>{}] };
	static constexpr int32_t bitTotal{ static_cast<int32_t>(index * 64ull) };
	const __m512i indexes{ _mm512_maskz_compress_epi8(bits, compressionMask) };
	const __m512i startIndexLocal{ _mm512_add_epi32(strIdxVec, _mm512_set1_epi32(bitTotal)) };
	__m512i t0{ _mm512_cvtepu8_epi32(_mm512_castsi512_si128(indexes)) };
	_mm512_storeu_si512(tape, _mm512_add_epi32(t0, startIndexLocal));
	if (count > 16) [[unlikely]] {
		const __m512i t1{ widenTier<1>(indexes) };
		_mm512_storeu_si512(tape + 16, _mm512_add_epi32(t1, startIndexLocal));
		if (count > 32) { /* tiers 2 and 3, gated the same way */ }
	}
}
```

The mechanism: a 512-bit register holds the identity byte sequence 0..63. The caller, `impl`, builds that register and the broadcast step base `strIdxVec` once per step and passes both to every lane, so each lane adds only its compile-time `bitTotal` offset. `_mm512_maskz_compress_epi8`, masked by the structural bitmask, compacts the byte indices of every set bit to the front of the register in one instruction. The compacted bytes are then widened to 32-bit indices sixteen at a time (`_mm512_cvtepu8_epi32` for the first sixteen, and for the rest `widenTier`, a single `_mm512_maskz_permutexvar_epi8` where VBMI is available), offset by the block's base position, and stored directly to the tape. There is no tzcnt, no blsr, no per-bit loop and no early exit for an empty mask anywhere in the hot path; the entire 64-bit mask drains in a handful of vector instructions whose count depends only on the popcount quartile, not on the popcount itself.

The count-gating (`count > 16`, `> 32`, `> 48`) deserves a note: real-world JSON rarely exceeds 16 structural characters per 64 bytes. Densely structural content, such as minified arrays of small numbers, approaches one structural per 2 bytes only pathologically; typical documents (twitter.json, citm_catalog.json) sit well under the first gate. The branches are therefore heavily biased and cheap, and the common case executes exactly one compress, one widen, one add, one store per 64-byte block.

The extraction technique is common to both libraries on AVX-512: simdjson's icelake `bit_indexer::write` and Jsonifier's `drainLane` are nearly instruction-identical in the extraction body, down to the same 0..63 identity constant, the same compress → widen → add → store sequence, and the same 16/32/48 count gating, as both descend from the same 2022 blog post. This convergence is not a weakness of the comparison but its controlled variable: with the instruction sequence held essentially constant on both sides, any measured difference in drain throughput is attributable to the surrounding architecture rather than to extraction: batched versus word-interleaved invocation, scan-phase counts versus drain-time `count_ones`, precomputed lane offsets versus incremental `tail += count`. End-to-end stage-1 deltas carry more than the drain, though: the scan window (128 to 512 B per step depending on the compiler, against simdjson's 128 B, §5), the minified specialization of §7 on minified input, and, on AMD builds, the quote-free path that skips in-string mask work on blocks containing no quotes all differ as well, so those deltas bound the drain architecture's contribution rather than isolate it. Jsonifier's contribution is that context: a drain phase already decoupled from the scan, already batched across the step, and already fed by scan-phase counts, into which compress extraction fits without a hook, an override macro, or any per-word re-entry into the scan loop. Adjacent lanes' compress/widen/store sequences are independent and free to overlap in the out-of-order window, and the count-gating branches consume values computed an entire phase earlier.

---

## 5. Divergence 3: Per-Compiler Step Geometry

simdjson compiles one generic `step<128>`, two 64-byte blocks per iteration, for every compiler, on every ISA. The 128-byte figure was chosen, per the in-source performance notes, to soak available execution capacity on the microarchitectures of the time, and it is a reasonable universal default.

Jsonifier rejects the premise that a universal default exists. The step geometry, meaning how many 64-byte blocks are scanned per batch and (in the scalar-extraction fallback) how deep the stepped index writer unrolls, is selected per (ISA × compiler) pair at compile time:

| ISA | Clang | GCC | MSVC/other |
|---|---|---|---|
| AVX-512 | 8 blocks (512 B) | 4 blocks (256 B) | 2 blocks (128 B) |
| AVX2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| AVX/SSE | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| SVE2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| NEON | 4 blocks, tape step 2 | 4 blocks, tape step 4 | 4 blocks, tape step 2 |

(Values from `simd/simd_config.hpp`, which defines `simdBlocksPerStep` and `simdTapeStep` directly in a per-ISA `#if` chain; only the AVX-512 and NEON cells branch on the compiler. AVX-512 has no tape-step cell because its drain is the fully vectorized compress path of §4, which has no stepped scalar writer to tune.)

The rationale is empirical rather than theoretical: the fully-unrolled scan body of §3 places materially different register-allocation and scheduling demands on each compiler, and the widest cell shows it most. On AVX-512, Clang sustains 8-block steps, GCC peaks at 4 and MSVC at 2. Every other ISA takes 4 blocks under every compiler, and the stepped tape writer bursts 2 indices everywhere except NEON under GCC, where it bursts 4. Each cell is the winner of a parameter sweep over blocks per step and tape step on the benchmark suite, so the table is tuned to this suite and other workloads may prefer other cells.

The spread is widest precisely where the vectors are widest. simdjson's icelake kernel classifies each 64-byte block as a single 512-bit chunk and retains the universal `index<128>` step, so on its widest ISA exactly two vector registers of scan work separate consecutive drains. Jsonifier's AVX-512 step batches 8 such blocks (512 B) between drain phases under Clang, 4 (256 B) under GCC and 2 (128 B) under MSVC, where it matches simdjson's step exactly. The same ISA and the same source span a 4x range of scan window, set by the compiler alone.

A step is the widest batch, not the only one. `drainCascade<simdBlocksPerStep>` runs full steps while the remaining input covers one, then halves the batch and repeats down to a single block, so the part of a document past its last full step is still scanned in batched blocks rather than one block at a time. Only a final partial block reaches the remainder path of §8.

The geometry constants gate `if constexpr` chains resolved at instantiation, so the divergence costs nothing at run time; it encodes the position that the compiler is part of the microarchitecture.

The sweeps reported in §10 and §11 ran with exactly this table: every AVX2 and NEON build scanned 4 blocks (256 B) per step, and the AVX-512 builds, AMD and Intel alike, scanned 8, 4 and 2 blocks under Clang, GCC and MSVC. Short inputs run through the same reader (§8.1), so the POD-type tests use the same geometry as the documents. On AVX-512 the cross-compiler variance (§11.2) therefore combines each compiler's code generation with the step it was tuned to.

### 5.1 Selecting the tier at build time

Jsonifier compiles exactly one instruction-set tier per build, and the tier is chosen when CMake configures the project. At configure time, voided-hw-detection builds and runs a small detector program on the build machine. On x86 it reads CPUID leaves 1, 7 and 0x80000001 and checks XCR0 with `xgetbv`, so AVX, AVX2 and AVX-512 count only when the operating system saves their registers; AVX-512 additionally needs F, BW and VBMI2 together. On ARM it reads `HWCAP` on Linux and `sysctl` on macOS. The detector's output is stored in the CMake cache, so it runs on the first configure of a build directory, not on every configure or build. CMake keeps the highest detected tier (AVX-512, then AVX2, then AVX on x86; SVE2 when its vector length is known, otherwise NEON on ARM) as `JSONIFIER_SIMD_TIER`, writes the selected feature bits into `simd/jsonifier_cpu_instructions.hpp`, and attaches the matching compiler flags to every translation unit that links Jsonifier. Setting `JSONIFIER_SIMD_TIER` at configure time builds a lower tier than the one detected. Setting `JSONIFIER_CPU_INSTRUCTIONS` replaces the detected feature bits, which is how cross-compiled builds pick their target; without it, a cross-compile skips detection and gets the NEON backend on an ARM64 target or the scalar fallback on any other. `simd/simd_config.hpp` then selects the backend from the feature macros with a plain `#if` chain, and a `static_assert` stops the build if the detected register width disagrees with the selected backend's. The whole library is then compiled once for that tier. `jsonifier_core` is a single class that inherits its parser, serializer, validator, minifier, prettifier and generic iterator through CRTP, so every call is a direct, inlinable call into code built for that ISA. There is no CPUID read, no cached backend value and no per-call check.

simdjson takes the opposite position for its core and DOM API. It compiles one kernel per ISA and dispatches through virtual functions: `implementation` exposes `create_dom_parser_implementation`, `minify` and `validate_utf8` as virtuals, and `dom_parser_implementation` declares `parse`, `stage1`, `stage2` and `parse_string` pure virtual. Its On Demand front end, the closer comparison for Jsonifier, is mostly fixed at compile time. Stage 1 and string unescaping are still dispatched at run time, but the On Demand code itself is compiled for the builtin implementation that the compiler flags select, and its documentation notes that the On Demand API "has limited runtime dispatch support" and recommends compiling for a specific x64 target.

The reason for one tier per build is inlining. Compiling several tiers into one binary needs per-function target attributes (`#pragma GCC target`, `#pragma clang attribute`), and those apply only to functions defined inside the region. A force-inlined, tier-specific callable passed to a standard-library template, such as the contexts Jsonifier hands to `std::basic_string::resize_and_overwrite`, is then called from code compiled at the baseline, and GCC and Clang reject that. Keeping `resize_and_overwrite` and the force-inlining is worth more than shipping several tiers in one binary, and a single tier per build keeps both. The cost is portability: a binary needs its configured tier on every machine that runs it, so a binary for mixed hardware is configured for the lowest tier it must support.

---

## 6. Divergence 4: UTF-8 Validation Confined to String Bytes

Both parsers descend from the same lookup4 validation algorithm (§2). The divergence is *whether whole-buffer validation belongs in stage 1 at all*, and *which bytes the validator needs to see*.

simdjson validates the entire input buffer during stage 1: `json_structural_indexer::next` calls `checker.check_next_input(in)` on every 64-byte block (under the default-enabled SIMDJSON_UTF8VALIDATION guard), deliberately positioned as filler work for pipeline slack between the scan's serial segments, with `checker.check_eof()` finalizing the incomplete-sequence carry at the end of the document. Every byte of the input, string or not, passes through the UTF-8 checker, as a pass separate from string unescaping.

Jsonifier does not validate UTF-8 as a stage-1 pass at all. It validates the bytes of a string when the parser reads that string, and nothing else. The check cannot be disabled, and it lives in `string_cascade.hpp`, next to the code that copies and unescapes strings. How closely it is tied to that code depends on the target.

On AVX-512 it is part of the copy-and-unescape loop itself:

```cpp
cascade_validator<width> validator{ state };
while (static_cast<uint64_t>(contentEnd - src) >= width) {
	const simd_register_t<width> values{ lane::load(src) };
	validator.checkRegister(values);
	simd::storeU(values, dst);
	const uint64_t stopMask{ lane::stops(values, quotes, slashes, spaces) };
	if (stopMask != 0) {
		const uint64_t offset{ static_cast<uint64_t>(std::countr_zero(stopMask)) };
		src += offset;
		dst += offset;
		if (validator.hardErrors() || !cascade_unescaper::impl(src, contentEnd, dst)) [[unlikely]] {
			return nullptr;
		}
		validator.reset();
		continue;
	}
	src += width;
	dst += width;
}
validator.flush();
```

A single stop mask (backslash, quote, or any byte below 0x20) is built from the register the loop has just loaded and stored to the output, and `validator.checkRegister(values)` consumes that same load, so a plain register of string content is validated with no additional memory traffic. When the register contains a backslash, the errors found so far are checked before the escape is processed; an escape sequence is pure ASCII, so the validator is then reset and the scan resumes after it. `cascade_unescaper` rejects anything at the stop position that is not a valid escape, which is how a raw control character fails the parse. The last partial register is read with a masked load that zeroes the bytes past the end of the string, and goes through the same steps.

On AVX2 and NEON the two jobs are separate loops over the same string. `cascade_exact_validation` first runs the validator over the string's bytes, 32 at a time on AVX2 and 16 on NEON, with the last partial register padded with spaces, and only then does a second loop copy and unescape them. The bytes are loaded twice, but they are still only the string's bytes.

The fused parser of the companion paper [5] has a cheaper case in front of both. It has to scan for the closing quote anyway, and that one scan also notes whether it passed a backslash or a non-ASCII byte. A plain ASCII string is then copied with no range check at all, a string with non-ASCII bytes and no escapes is validated and copied, and only a string with an escape takes the paths above.

The validator itself, `utf8_register_validator`, is deliberately register-granular rather than block-granular: its unit of work is `sizeof(simd_type)` bytes (16, 32, or 64 depending on target), matching the width the string loops operate at, not a fixed 64-byte block independent of ISA:

```cpp
JSONIFIER_INLINE void checkRegister(simd_type input) noexcept {
	if (simd::isAscii(input)) {
		error              = simd::opOr(error, incompleteRegister);
		prevInput          = input;
		incompleteRegister = simd_type{};
		return;
	}
	touched = true;
	const simd_type sc{ checkSpecialCases(input, simd::opPrev<15>(input, prevInput)) };
	error = simd::opOr(error, simd::opXor(simd::opAnd(mustBe23Continuation(simd::opPrev<14>(input, prevInput), simd::opPrev<13>(input, prevInput)), maskNibble01()), sc));
	prevInput          = input;
	incompleteRegister = simd::opSubs(input, incompleteMax());
}
```

(`maskNibble01()` and `incompleteMax()` load register constants: a 0x80 broadcast and the width-appropriate tail of the `isIncompleteMax` table.) The ASCII fast path, the lookup4 special-case classification (`checkSpecialCases`), the 2-3-byte continuation check, and the incomplete-sequence carry via `isIncompleteMax` are all structurally the same lookup4 machinery as §2's shared ancestry; the divergence is exclusively in what unit of work the validator is built to consume and where it is invoked from, not in the underlying byte-classification algorithm.

### 6.1 Validation Across Width Transitions

The loops above run at one register width, but not every string loop does. When the parser has to find a string's end itself, it can step through several widths on the way: a string is scanned with 16-byte registers, then 32, then 64 where the target has them, or in the opposite order, and any multi-byte sequence can straddle the point where one width hands over to the next. A validator whose carry state (`prevInput`, `incompleteRegister`) is a register of one fixed width cannot survive that: naively resetting it at each width transition would sever the incomplete-sequence carry exactly where it is needed. The same question comes up at one width, between a main loop and the separate code that handles its tail.

The resolution follows from an observation about the lookup4 algorithm itself: the continuation checks consume at most the trailing three bytes of the previous register (`opPrev<15/14/13>`, alignr operations pulling 1, 2, and 3 tail bytes respectively), and the incomplete-sequence carry is fully determined by whether those same trailing bytes begin an unterminated sequence (≥ 0xC0 in the last position, ≥ 0xE0 in the second-to-last, ≥ 0xF0 in the third-to-last). The width-agnostic validation state is therefore three bytes, one incomplete flag, and one sticky error bit:

```cpp
struct utf8_validation_state {
	uint8_t prevBytes[3];
	bool prevIncomplete;
	bool error;
};
```

Each loop constructs a local, register-resident `utf8_register_validator` seeded from this state (the three carried bytes placed in the tail positions of a zeroed register are semantically indistinguishable from carrying the previous full register, regardless of what width that register was), runs its hot loop with the validator entirely in registers exactly as described above, and flushes back to the state (one store, three scalar compares, one reduction) only when the loop exits, and only if it saw a non-ASCII byte or was handed a non-ASCII carry; an all-ASCII run skips the flush. The per-register cost within each width is unchanged from the single-width design. The flush's incomplete-flag computation applies the position-dependent thresholds above (the last carried byte against 0xC0, the second-to-last against 0xE0, the third-to-last against 0xF0), so the carry re-seeded into the next width is exactly the carry the register-resident `incompleteRegister` would have held. Copy construction and assignment of the register validator are explicitly deleted, converting any accidental duplication of in-flight carry state into a compile error rather than a silently reseeded validator with stale carry bytes.

The consequence is that validation coverage is continuous across every transition: a 4-byte UTF-8 sequence whose lead byte lands in the last register of one loop and whose continuations land in the first register of the next is validated correctly, and a sequence truncated by the true end of the string is caught by the incomplete carry. The width-transition test family exercises both directions of this edge: multi-byte sequences deliberately straddling a transition (which must pass), and dangling lead bytes in each of the three carry positions at a transition followed by pure-ASCII content (which must fail, because the ASCII fast path's only cross-boundary guard is the seeded incomplete carry, making the flush thresholds load-bearing). simdjson's fixed 64-byte-block checker has no analogous problem to solve, since its stage-1 pass is width-homogeneous by construction, and that is precisely the point: validating strings of any length in registers of several widths requires the carry state to be width-portable, and three bytes suffice.

### 6.2 The Accounting

The difference is which bytes are checked. simdjson's stage-1 loop loads every 64-byte block of the buffer to build the structural index, and its validator rides on those loads as filler work for pipeline slack, so it also covers punctuation, whitespace, and numeric content. Jsonifier's validator sees only string content: on AVX-512 it rides on the unescaping loop's loads, and on AVX2 and NEON it makes its own pass over the string. For documents that are structurally dense and string-light (canada.json: coordinate arrays), the validated fraction of the buffer approaches zero for Jsonifier while remaining total for simdjson. For string-heavy documents (twitter.json, discord.json) that advantage is much smaller, and on AVX2 and NEON the separate loop is a real cost on strings that need it. simdjson's placement is, again, forced by its access pattern rather than by any inattention to cost: an on-demand consumer may never read a string's bytes at all, so stage 1 is the only pass guaranteed to see them, and validating the whole buffer in stage 1, and accepting that most of what it loads is not string content, is the price of that guarantee.

That guarantee should be read at its actual scope. simdjson's On Demand design documentation states the principle directly: it validates the values the caller uses and the structure leading to them, and nothing else. Its stage 1 rejects invalid UTF-8, unescaped control characters inside strings, and unclosed strings across the whole buffer. Everything else about an unrequested region goes unchecked: `json_iterator::skip_child` steps over it by counting bracket depth, without testing that the brackets match, that the punctuation is legal, or that the scalars are well formed. A document such as `{"skipped":[1,2,"x" ::: 4],"wanted":1}` is valid UTF-8 and invalid under RFC 8259 [6], and reading only `wanted` does not surface the error unless the skipped region is itself parsed. Under simdjson 5.0.2, reading only `wanted` returns `SUCCESS` with the value 1, while walking `skipped` and parsing the same bytes with the DOM API both return `TAPE_ERROR` ([reproduction](https://godbolt.org/z/oj3hcfs5e)). Neither library, in partial-read mode, tells the caller that the document is valid JSON. Each gives a narrower promise about the values actually read.

Jsonifier applies the same principle one step further: a skipped value is also skipped for encoding and control-character purposes, and a string is checked when it is read. The two scopes therefore differ on a real class of inputs. A skipped string holding invalid UTF-8 or a raw control character is rejected by simdjson and not by Jsonifier, so a caller who only needs the whole document validated as UTF-8 should run `validateUtf8`, and a caller who wants full validation should run the JSON validator `validateJson`, which checks the structure, every string including its control characters, and the UTF-8 encoding of the whole buffer. The trade-off is one of position along a shared spectrum, not safety against no safety: whole-buffer encoding checks do not make a partially read document a validated one, and validation of whichever scope is only a guarantee about what that scope covers.

The UTF-8 unit suite has two halves. 147 cases exercise `validateUtf8`, the standalone whole-buffer API for arbitrary byte buffers, which is built on the block-granular `utf8_checker` rather than the register-granular string validator. They cover dangling leads at chunk, block, and step boundaries; surrogates; overlongs in all widths; and continuation-position errors crossing chunk seams. 51 more cases drive the string path through a full parse, including multi-byte sequences deliberately straddling width-transition boundaries and dangling leads in each carry position at a transition (per §6.1). Width-transition, unaligned-pointer, and page-boundary sweeps round it out. The conformance corpus separately confirms the string path end-to-end: fail34.json (a raw 0x80 byte inside a string, from Jsonifier's extended suite rather than json.org's fail1 to fail33) is rejected with `invalid_string_characters` when the string is read. Both the standalone validator and the string path are exercised under AddressSanitizer on all five CI platform/compiler targets and under UndefinedBehaviorSanitizer on the four Clang and GCC targets, and pass cleanly. These jobs detect their SIMD tier on the CI runner, so they do not guarantee coverage of the AVX-512 kernel. That is meaningful here specifically because register-granular validators carrying cross-call and now cross-width state (`utf8_validation_state`, the seeded `prevInput`/`incompleteRegister` members) are exactly the shape of code where an off-by-one in the padding, seeding, or carry logic would manifest as a sanitizer-visible read past a buffer's end rather than merely a wrong answer.

---

## 7. Divergence 5: The Minified Specialization

Stage 1's whitespace classification exists to separate scalars from padding. But if the caller knows the input is minified (machine-generated JSON with no interstitial whitespace, which is common for API responses and service-to-service messages), the classification is pure waste: the only whitespace-adjacent character that matters is the space character's role in the op-table trick, and the general whitespace shuffle table contributes nothing.

Jsonifier makes this a compile-time template parameter. `reset<minified>` instantiates two distinct scan loops. The prettified path computes, per block:

```cpp
const uint64_t whitespace = simd::ws_collector::impl(in01, whitespaceTableLocal);
const uint64_t op         = simd::op_collector::impl(in01, opTable, spaceMask);
const uint64_t scalar     = ~(op | whitespace | quotes);
```

The minified path deletes the first line and its inputs entirely (the whitespace table register is never even loaded), and the scalar definition tightens to `~(op | quotes)`:

```cpp
const uint64_t op     = simd::op_collector::impl(in01, opTable, spaceMask);
const uint64_t scalar = ~(op | quotes);
```

Per 64-byte block, this removes one shuffle and one full-width compare per register, plus the register pressure of holding the whitespace table live through the loop. On a 128-bit x86 target that is four shuffles and four compares per block; over its 4-block step, thirty-two eliminated vector operations per 256-byte step. On NEON the prettified path computes both masks in one call (`ws_op_collector`), which reduces the whitespace and operator matches through a shared chain of paired adds and returns both 64-bit masks in one vector; the minified path still calls `op_collector` alone. The remainder trim (§8) guarantees correctness at the padded tail in both variants.

simdjson has no equivalent. Its json_minifier is an output transformation (produce minified text), not a parse-time fast path; its structural indexer always classifies whitespace. The distinction reflects the two libraries' relationship to compile-time knowledge: simdjson selects among precompiled kernels at runtime by CPU features, while Jsonifier's interface propagates caller knowledge about the *input's shape* into the instantiation itself. This is the stage-1 expression of the compile-time-knowledge thesis developed at length in the companion paper.

Every corpus test in §9's matrix runs in both Minified and Prettified variants; both paths pass identically.

---

## 8. Divergence 6: Tape Accounting and Remainder Handling

Three smaller mechanical divergences complete the inventory.

**Count computation.** simdjson recomputes the popcount inside `write` at drain time and advances the tail pointer incrementally per word. Jsonifier computes every popcount once, during the scan phase, and stores it in `cntsArr` (Clang builds on NEON count a whole step's masks together, with `vcntq_u8` and paired adds), and both the drain's lane offsets and the final `tapeCount` advancement are pure additions over precomputed values. The popcounts thus execute in the scan's instruction mix, where port pressure differs from the drain's, and the drain's offset arithmetic has no dependence on extraction results.

**NEON index extraction.** On NEON, the 64-bit structural mask is synthesized from four 16-byte comparison results via the paired-add (`vpaddq_u8`) bitmask reduction, yielding one bit per byte. The backslash and quote masks share the final paired add, so one reduction yields both. The stepped writer extracts indices with a plain trailing-zero count (`countrZero`) and `blsr`, exactly as on x86. (The nibble-granularity `vshrn_n_u16` masks and the matching `postCmpTzcnt`, a trailing-zero count right-shifted by 2, are used by the string-scanning and comparison code, not by stage 1.) Unlike simdjson's SIMDJSON_PREFER_REVERSE_BITS option, Jsonifier has no bit-reversed extraction path.

**Convergent stepped writers.** In the non-AVX-512 fallback, Jsonifier's `write_indices_stepped_functor`, which extracts a fixed step of indices unconditionally and tests the count only at every fourth index, is structurally the same as simdjson's `write_indexes_stepped`. We note this as convergent design rather than divergence, with one delta: simdjson's step is a single compile-time constant (STEP=4, overridable by macro), while Jsonifier's `simdTapeStep` is a cell in the per-compiler table of §5, which is 2 or 4.

**Remainder handling.** The two libraries pad opposite problems. simdjson pads *forward*: after the final block, it writes sentinel indices (the document length, repeated) beyond the last real structural, so that on-demand parsing which runs past the end lands on positions that provably cannot extend a valid document (the "repeated `[`" argument documented in their finish routine). Jsonifier pads *backward*: after the cascade, the final partial block is padded with 0x20 (space) to 64 bytes, classified either at a narrowed width (§8.1) or through the identical full-block vector path, and then over-emitted indices are trimmed:

```cpp
while (tapeCount > 0 && tape[tapeCount - 1] >= string_block_reader::length) {
	--tapeCount;
}
```

Space padding generates no structural bits by construction, so the trim loop's work is bounded by pathological cases (a document ending mid-token); `begin()` then writes a single terminating index equal to the document length. The bounds-truncation test family in §9, which truncates every corpus document at every step-boundary-adjacent length across all eight option configurations, exists specifically to police this edge, and passes in full.

### 8.1 Short inputs: a lone-value scan and a width-tiered tail

Everything above is shaped for documents: a cascade of 8-, 4-, 2- and 1-block batches, then the padded remainder. A single scalar value (`true`, `-1234`, `"abc"`) never fills a block, so for it the batched machinery is all setup. Jsonifier handles short inputs at two levels.

First, `collectStructuralsSingle` asks `tryResetLoneValue` whether the input is one lone value. `lone_value_scanner` walks the bytes through a byte-class table, skipping whitespace unless the input is declared minified, and accepts a single run of scalar bytes with nothing but whitespace around it. A match writes the value's start as the only tape index, with no vector work at all. The scanner can also accept a lone string whose closing quote is unescaped, but `collectStructuralsSingle` instantiates it with strings excluded (`acceptStrings` is false), so string values, and every input that is not a lone scalar, fall through to the document reader's `reset`.

Second, inside that reader, a final remainder of at most 32 bytes is classified at a narrower width than the full block. `narrow_tail_dispatch` picks the configuration before any byte is classified:

```cpp
#if JSONIFIER_ANY_AVX
	if (remaining <= 16) {
		count = narrow_tail_block<minified, 16, 1>::impl(rope, blockPtr, tapePtr, blockBaseIndex);
		return true;
	}
	if constexpr (simdBytesPerRegister >= 32) {
		if (remaining <= 32) {
			count = narrow_tail_block<minified, 32, 1>::impl(rope, blockPtr, tapePtr, blockBaseIndex);
			return true;
		}
	}
#elif JSONIFIER_NEON
	if (remaining <= 16) {
		count = narrow_tail_block<minified, 16, 1>::impl(rope, blockPtr, tapePtr, blockBaseIndex);
		return true;
	}
	if (remaining <= 32) {
		count = narrow_tail_block<minified, 16, 2>::impl(rope, blockPtr, tapePtr, blockBaseIndex);
		return true;
	}
#endif
	return false;
```

The two template arguments are the register width and the number of registers, and every stage-1 primitive `narrow_tail_block` calls is templated on them: `nextScalar` for the backslash and quote masks, `scalar_op_collector` for operators, `pod_ws_collector` for whitespace, and `pod_cmp_eq_op` to pack the comparison results into one 64-bit mask. A remainder of at most 16 bytes is therefore classified with a single 128-bit register on every x86 tier, including AVX2 (where a block is otherwise two 256-bit registers) and AVX-512 (otherwise one 512-bit register). A remainder of 17 to 32 bytes takes one 256-bit register on AVX2 and AVX-512, and two 128-bit registers instead of four on NEON. The prefix-XOR string tracking, the escape carry, the scalar-start detection and the tape write are the unchanged §2 and §3 machinery, since the mask they consume is still a 64-bit word; it simply has no bits set above the classified width. Remainders over 32 bytes, and every remainder on SVE2 and the scalar fallback, use the full block width. Because this is the document reader's own tail, it serves the last partial block of every document, not only single values.

`narrow_tail_block` has no loop at all: it loads one or two registers, classifies them, drains one lane through the same `add_tape_values` writer as a full step, and returns the count. Both tail paths read the padded block that `getRemainder` returns. `tail_block_builder` builds it: when the 64-byte read cannot cross a page boundary, it loads the input in place and blends spaces over the lanes past its end with one compare against a lane-index constant, rather than a `memset` plus `memcpy` into scratch; across a page boundary (and under AddressSanitizer) it falls back to the copy. The §8 trim then removes any index at or beyond the input length, which on a short input is at most the one scalar start that a trailing quote or operator exposes to the space padding in a minified scan.

The reader also keeps its tape across calls and reallocates only when an input needs more than its capacity, so a stream of single values performs no allocation after the first.

simdjson has no counterpart: a single value runs through the same stage 1 as a document, its remainder copied into a space-padded 64-byte buffer and classified at the kernel's full block width. The five POD-type tests of §10.2 and §11.2 measure exactly this regime, 200 separate inputs of at most 64 bytes each, which is where Jsonifier's largest margins on every target appear. Those margins also include per-call costs outside stage 1's scan, so they bound this reader's contribution rather than isolate it.

---

## 9. Case Study: Validation Placement Follows Access Patterns

This section examines a single validation rule, the rejection of unescaped control characters inside strings, as a case study in where validation belongs, because the two libraries place the identical check in different stages, and each placement is correct for its own architecture.

### 9.1 The rule and simdjson's placement

Beyond UTF-8, simdjson's stage 1 does two pieces of *content* validation: it rejects unclosed strings (§6.2), and it accumulates a mask of unescaped control characters (bytes below 0x20) and ANDs it against the in-string mask, because a raw control character inside a string is invalid JSON (RFC 8259 §7). This check lives in stage 1 for a structural reason: simdjson's on-demand stage 2 may *never touch a string's bytes again* (a document consumer that skips a field skips its bytes), so if stage 1 does not catch the raw tab, nothing will.

### 9.2 Jsonifier's placement

Jsonifier places the same validation in stage 2, during string materialization, byte-adjacent to the unescaping work it must do anyway. The §6 listing shows it as the below-0x20 comparison folded into the stop mask of every register the unescaping loop processes. The conformance suite confirms the placement end-to-end: the canonical failure cases for this exact rule, fail25.json (raw tab characters inside a string) and fail27.json (a raw line break inside a string), are rejected with `invalid_string_characters`, with the rejection originating in stage 2, not in any stage-1 mask: the unescaping code in `string_cascade.hpp` stops at the byte, finds that it does not start an escape, and fails the string.

The §6.2 argument applies here too. Jsonifier's stage 2 walks every string it materializes, so the control-character check rides a load unescaping was always going to issue, and stage-1 accumulation would be redundant work on every block of every document. simdjson validates in stage 1 because its stage 2 might not look; Jsonifier validates in stage 2 because its stage 2 always looks.

The placement is ratified by the full conformance matrix: 77 fail-case documents (correctly rejected), 27 pass-case documents (correctly accepted), 27 round-trip documents, the 35-case string-pass and 26-case string-fail suites, the float/uint/int32_t numeric suites, the UTF-8 boundary suite (§6.2), the full corpus parse tests in minified and prettified variants, and the bounds-truncation family, each executed under all eight parse-option configurations (Partial-Reading × Known-Order × Null-Terminated, all toggles). Every test passes.

### 9.3 The principle

We generalize the comparison into the design rule this section is named for: **validation belongs where the validated bytes are already resident.** A parser whose second stage is guaranteed to walk string content should validate string content there; a parser whose second stage may skip content must validate it in the pass that is guaranteed to see it. Neither placement is universally correct; the access pattern decides. Copying a competitor's validation placement without copying their access pattern imports their costs without their necessity.

The principle is not foreign to simdjson itself. Their AVX-512 classifier's `| 0x20` op-table trick knowingly misclassifies the control characters 0x0C and 0x1A as operators, and the in-source comment notes that "this gets caught in stage 2, which checks the actual character." That is a deliberate acceptance of stage-1 imprecision on exactly the grounds argued here: stage 2 will look at those bytes anyway, so stage 1 need not be exact about them. Jsonifier's x86 classifier uses the same trick: its `cmp_eq_op` ORs each byte with 0x20 before comparing it against the op-table shuffle, so 0x0C and 0x1A land in its operator mask too, and its stage 2, which reads the actual byte, rejects them. (NEON's prettified path classifies through `ws_op_collector` (§7), which indexes its table by high nibble without the OR, so the claim is limited to x86.) The two libraries differ only in how far they extend the same logic.

---

## 10. Empirical Results: AVX2 and NEON

### 10.1 Methodology

Jsonifier's benchmark harness runs at nihilai-collective.net with live CSV result fetching from the repository's CI, branch-switching for isolated stage comparisons, and per-test win/tie/loss adjudication against simdjson (on-demand). The sweep ran on December 26 and 27, 2026, with Jsonifier 0dbf0aa and simdjson 75070390e on every target; every target scans at its §5 geometry. The sweep covers 29 head-to-head tests per platform/compiler combination: five POD-type tests (Bool, Double, Int64, String, Uint64), each running stage 1 separately on 200 single-value inputs of at most 64 bytes, plus twelve corpus documents (Apache Builds, Canada, CitmCatalog, Discord, Github Events, Google Maps Response, Instruments, Marine IK, Mesh, Semantic Scholar, Twitter, Update Center), each in minified and prettified form. Both libraries execute stage 1 only (structural indexing into a tape), and **neither performs UTF-8 validation** in these runs, so the comparison isolates the scan and drain machinery of §§3–5, 7, and 8; the fused validation of §6 is not exercised on either side.

Sampling is adaptive: iterations begin at 100 and double each epoch up to a 100,000-iteration cap, with caches cleared before every iteration. Each epoch evaluates a trailing window of max(iterations/10, 30) samples. Sampling does not stop early: epochs continue until 5 seconds have elapsed or the iteration cap is reached, every epoch after the first is scored by its relative standard error plus its epoch-over-epoch mean shift, and the lowest-scoring epoch is retained. A result counts as converged only if that epoch has RSE below 5% *and* mean shift below 2.5% on the x86 targets, and below 10% and 5% on the virtualized Apple Silicon targets; non-converged results are kept in the tallies and marked n/c in the per-test tables. Variance is Bessel-corrected, and ties are declared by Welch's t-test rather than by a fixed throughput band.

The NEON builds and the AVX-512 builds of §11 come from a CI workflow. The sweep ran on December 26 and 27, 2026.

The hardware is an Intel i9-14900KF (Raptor Lake, AVX-512 fused off) under Windows/MSVC 19.52, Linux/Clang 24.0, and Linux/GCC 16.2.1, all under Linux 7.0.0 or Windows on the same machine, plus virtualized Apple M1 instances under macOS/GCC 16.2.0 and macOS/Clang 23.1.8. On x86 all three builds share one host. Both NEON builds report the same chip, but they run as separate virtual machines, so a GCC-versus-Clang comparison on NEON still carries host-noise effects. AVX-512 hardware is covered separately in §11.

Throughout this section, results are reported per test as a percentage delta: Jsonifier's throughput over simdjson's, minus one. A positive delta favors Jsonifier. With 29 tests per target there is no need to collapse them into a single mean; every number is shown.

### 10.2 Headline results (AVX2 and NEON)

On this sweep, Jsonifier's record against simdjson (on-demand) across the five AVX2/NEON platform/compiler combinations is **126 wins, 9 ties, 10 losses across 145 head-to-head tests**, including 29-0-0 on all three x86 builds. Every x86 test converged; 7 tests on macOS/GCC and 11 on macOS/Clang did not:

| Platform / Compiler | Wins | Ties | Losses |
|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| Linux / GCC 16.2.1 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| macOS / GCC 16.2.0 (Apple M1, NEON) | 22 | 4 | 3 |
| macOS / Clang 23.1.8 (Apple M1, NEON) | 17 | 5 | 7 |
| **Aggregate** | **126** | **9** | **10** |

Per-test throughput deltas (Jsonifier over simdjson, minus one; a negative delta is a loss unless marked as a tie):

| Test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Bool (POD) | +122.1% | +44.1% | +105.7% | +163.7% | +184.5% |
| Double (POD) | +72.7% | +102.1% | +142.9% | +149.3% | +108.5% (n/c) |
| Int64 (POD) | +99.1% | +122.4% | +127.7% | +180.3% | +85.2% |
| String (POD) | +124.0% | +1.8% | +5.8% | +83.0% | +18.2% (n/c) |
| Uint64 (POD) | +114.3% | +134.7% | +122.4% | +235.3% | +186.0% |
| Apache Builds (minified) | +20.7% | +18.9% | +21.7% | +25.2% | +48.4% (n/c) |
| Apache Builds (prettified) | +12.1% | +9.1% | +11.6% | +8.5% | +2.4% (tie) |
| Canada (minified) | +28.9% | +28.2% | +33.2% | +29.7% (n/c) | +32.0% (n/c) |
| Canada (prettified) | +26.7% | +16.5% | +22.3% | +18.4% | +4.0% (tie) (n/c) |
| CitmCatalog (minified) | +8.2% | +10.7% | +6.6% | +35.8% | −0.2% (tie) (n/c) |
| CitmCatalog (prettified) | +10.0% | +6.3% | +19.2% | +28.1% | +17.6% (n/c) |
| Discord (minified) | +7.6% | +9.2% | +6.2% | −3.9% | +6.8% (n/c) |
| Discord (prettified) | +3.3% | +1.7% | +11.2% | +29.1% | −9.2% |
| Github Events (minified) | +24.3% | +14.0% | +20.7% | +37.1% | +42.2% |
| Github Events (prettified) | +14.7% | +2.5% | +9.4% | −4.6% (tie) | −0.8% (tie) |
| Google Maps Response (minified) | +6.9% | +6.3% | +7.6% | −5.4% | +12.3% |
| Google Maps Response (prettified) | +10.7% | +4.0% | +13.8% | +18.9% | −21.6% |
| Instruments (minified) | +9.2% | +10.7% | +10.1% | −1.3% (tie) | −14.8% |
| Instruments (prettified) | +5.4% | +4.5% | +10.3% | +28.0% | −29.8% |
| Marine IK (minified) | +17.8% | +24.4% | +25.5% | −19.9% (n/c) | +91.4% |
| Marine IK (prettified) | +20.5% | +7.9% | +15.6% | +15.1% | −21.8% (n/c) |
| Mesh (minified) | +25.2% | +23.8% | +42.8% | +7.6% (n/c) | +8.3% |
| Mesh (prettified) | +13.6% | +13.5% | +16.0% | +2.1% (tie) | −4.7% (tie) |
| Semantic Scholar (minified) | +20.2% | +9.6% | +11.8% | +31.8% (n/c) | +59.1% |
| Semantic Scholar (prettified) | +12.7% | +2.5% | +9.2% | +1.1% (tie) | +47.6% |
| Twitter (minified) | +19.1% | +12.4% | +17.5% | +28.9% (n/c) | −1.8% |
| Twitter (prettified) | +10.5% | +3.4% | +10.3% | +16.0% | −35.3% (n/c) |
| Update Center (minified) | +25.1% | +12.6% | +23.0% | +33.9% (n/c) | +19.8% (n/c) |
| Update Center (prettified) | +11.9% | +3.9% | +12.9% | +19.8% (n/c) | +34.2% |

On the i9-14900KF, the three x86 builds record 87 wins, 0 ties and 0 losses across 87 tests. MSVC wins the corpus documents by +3.3% (prettified Discord) to +28.9% (minified Canada) and the five POD-type tests by +72.7% (Double) to +124.0% (String). Clang wins the corpus documents by +1.7% (prettified Discord) to +28.2% (minified Canada) and the POD-type tests by +1.8% (String) to +134.7% (Uint64). GCC wins the corpus documents by +6.2% (minified Discord) to +42.8% (minified Mesh) and the POD-type tests by +5.8% (String) to +142.9% (Double). Each POD-type test runs stage 1 on 200 separate inputs of at most 64 bytes, so fixed per-call cost dominates in both libraries; these tests measure small-input dispatch and setup overhead more than the steady-state scan loop. On Jsonifier's side the Bool, Double, Int64 and Uint64 inputs take the lone-value scan of §8.1, while String inputs, which that scan excludes, run the narrow tail; String is the smallest POD-type margin under Clang and GCC, and the largest under MSVC.

All 19 non-wins are on NEON. macOS/GCC goes 22-4-3: it loses minified Marine IK (−19.9%, not converged), Google Maps Response (−5.4%) and Discord (−3.9%), and its largest corpus margin is +37.1% on minified Github Events. macOS/Clang goes 17-5-7, and 5 of its 7 losses are prettified documents: Twitter (−35.3%, not converged), Instruments (−29.8%), Marine IK (−21.8%, not converged), Google Maps Response (−21.6%) and Discord (−9.2%). The other two are minified Instruments (−14.8%) and Twitter (−1.8%). Its largest corpus margin is +91.4%, on minified Marine IK. No test loses on both NEON builds, and only three fail to win on both: prettified Github Events, minified Instruments and prettified Mesh. The same source code has different weak spots under GCC than under Clang on NEON. That fits the compiler-as-microarchitecture point of §5, with the caveat from §10.1 that the two NEON builds run on separate virtual machines, whose results vary more than the x86 ones.

Per-platform tables, per-document plots, and the raw CSVs are served at nihilai-collective.net [7] directly from the repository's committed CSV artifacts (the rendered figures are client-side fetches of the same files a reproducing reader would generate) and should be consulted for current numbers; the figures above are a snapshot at time of writing. Readers are encouraged to reproduce: the corpus is pinned by commit hash, and each build records the Jsonifier and simdjson commits it was configured against (0dbf0aa and 75070390e on every build of this sweep).

### 10.3 Attribution of gains

We attribute the stage-1 margin primarily to three of the six divergences, a qualitative ranking drawn from isolated-stage runs during development (the harness's branch-switching mode) rather than a per-divergence ablation measured on this sweep: the batched drain (§3) on all targets; the per-compiler geometry (§5) as the explanation of why the margin *holds across* toolchains rather than appearing on one and vanishing on another; and the minified specialization (§7) on the minified half of the corpus. The tape accounting details (§8) are individually small and collectively present.

With UTF-8 validation disabled on both sides, these margins exclude the contribution of §6 entirely. That makes them a clean test of the scan-and-drain architecture: simdjson's stage-1 UTF-8 check, which runs on every block its scan loads and which Jsonifier does not run at all, does not count toward Jsonifier's margin. The width-transition carry of §6.1 belongs to string unescaping in stage 2 and likewise plays no part in these numbers.

None of the §10.2 targets exercises the AVX-512 compress drain of §4: the i9-14900KF is a Raptor Lake part with AVX-512 fused off, so all three x86 targets run the AVX2 kernel and its stepped scalar drain, and the NEON targets are 16-byte by construction. Every §10.2 margin on x86 is therefore earned with the *scalar* stepped drain, by the batched architecture together with the other differences §4 lists (a 256 B scan window against simdjson's 128 B, the minified specialization, and the quote-free path, which only x86 takes). That is consistent with the §3 argument, since the margins hold without the batched architecture's most favorable extraction instruction in play. The compress drain is measured separately in §11.

### 10.4 Structural-tape equivalence

Throughput is meaningful only if both libraries compute the same thing. To verify this directly, the harness runs upstream simdjson (commit 75070390e, the commit swept in §10.2) through its public `dom_parser_implementation` interface, calling `stage1` and reading the resulting structural index array directly, and compares that tape position-by-position against Jsonifier's on every test of the suite: the twelve corpus documents in both variants plus the five POD-type tests, exactly the tests swept in §10.2. Jsonifier is at 0dbf0aa, the commit swept in §10.2. The comparison ran on December 27, 2026 on five AVX2 and NEON builds, and every structural position matches on all five:

| Build | Jsonifier kernel | simdjson kernel |
|---|---|---|
| Linux / Clang 24.0 (Azure) | AVX2 | haswell |
| Linux / GCC 16.2.0 (Azure) | AVX2 | haswell |
| Windows / MSVC 19.52 (Azure) | AVX2 | haswell |
| macOS / Clang 23.1.8 | NEON | arm64 |
| macOS / GCC 16.2.0 | NEON | arm64 |

| Document | Structurals (each variant) |
|---|---|
| Semantic Scholar | 709,962 |
| Marine IK | 643,012 |
| Canada | 334,373 |
| Mesh | 153,274 |
| CitmCatalog | 135,990 |
| Update Center | 63,419 |
| Twitter | 55,263 |
| Instruments | 27,173 |
| Discord | 13,015 |
| Apache Builds | 12,364 |
| Github Events | 4,656 |
| Google Maps Response | 3,117 |
| **Corpus total** | **2,155,618** |
| Bool (POD, 200 elements) | 200 |
| Double (POD, 200 elements) | 200 |
| Int64 (POD, 200 elements) | 200 |
| String (POD, 200 elements) | 200 |
| Uint64 (POD, 200 elements) | 200 |
| **POD total** | **1,000** |

That is 4,311,236 corpus positions per build across the minified and prettified variants, plus 1,000 from the POD-type tests, for 4,312,236 positions per build and 21,561,180 across the five builds, with zero mismatches. Each corpus document yields the same count in its minified and prettified form, as the pseudo-structural definition of §2 requires: whitespace is never structural.

The equivalence rules out the most obvious alternative explanation for §10.2, namely that Jsonifier is faster because it emits less. It does not: on this suite its tape is simdjson's tape. One scope limit applies. The suite contains none of the control-character edge cases discussed in §9.3, where both libraries accept deliberate stage-1 imprecision that stage 2 resolves, so the result is a statement about this suite rather than about every possible input.

The check ran at the swept commit with the same §5 geometry, so it covers the same stage-1 source measured in §10.2, including the NEON polynomial-multiply prefix XOR of §2, the paired backslash/quote reduction of §8 and the fused whitespace/operator collector of §7. The three x86 builds ran on GitHub-hosted runners (Azure virtual machines whose CPU model the builds do not record) rather than on the i9-14900KF of §10.2 or the hosts of §11, with Linux/GCC at 16.2.0 rather than 16.2.1, so that build's generated code may differ between the two runs. Neither library's kernel was forced: Jsonifier's tier came from its configure-time detection and simdjson's from its runtime dispatch. Each build reports AVX2 as Jsonifier's active kernel and haswell as simdjson's, so they executed the same kernels §10.2 measured. The two macOS builds report NEON and arm64.

---

## 11. AVX-512: Performance and Correctness

The AVX-512 kernel gets its own section because it is the only kernel that runs the compress drain of §4. None of §10's hardware can run it: the i9-14900KF has AVX-512 fused off, and NEON registers are 16 bytes wide. This section measures that drain for speed and checks it for correctness, on hardware where it actually executes.

### 11.1 Hardware and methodology

The AVX-512 throughput targets are six builds, the same three compilers on AMD and on Intel, all on cloud-hosted CI runners. The AMD builds ran on an EPYC 9V45 (Zen 5): Linux/Clang 24.0 and Linux/GCC 16.2.0 under Linux 7.0, and Windows/MSVC 19.52 under Windows. The Intel builds used the same compilers, with the two Linux ones on a Xeon 6975P-C and the Windows one on an older processor, a Xeon Platinum 8573C. On every target Jsonifier runs its AVX-512 kernel and simdjson runs its icelake kernel. All six were swept on December 26, 2026 with Jsonifier 7a2065d, whose library code is identical to §10's 0dbf0aa, and simdjson 75070390e. Each target runs the same 29 tests, POD-type tests included.

Each build scans at the AVX-512 row of the §5 table: 8 blocks (512 B) per step under Clang, 4 (256 B) under GCC and 2 (128 B) under MSVC. The three AMD builds share one CPU model and every commit, so they differ in compiler, operating system and the step each compiler was tuned to; so do the two Intel Linux builds, but the Intel Windows build also differs in CPU. AMD and Intel builds differ in one more way: the Intel ones always compute the prefix XOR (§2). The hardware differs from §10, so the §10 and §11 tallies are reported separately. Sampling, tie detection and convergence limits (5% RSE and 2.5% mean shift) follow §10.1's x86 builds. Two tests did not converge, both on Intel Windows/MSVC.

### 11.2 Throughput

Across the six AVX-512 combinations Jsonifier records **170 wins, 0 ties, 4 losses across 174 tests**. The three AMD builds each sweep all 29 tests, and the Intel builds go 83-0-4:

| Platform / Compiler | Step | Wins | Ties | Losses |
|---|---|---|---|---|
| AMD Windows / MSVC 19.52 (EPYC 9V45) | 2 blocks (128 B) | 29 | 0 | 0 |
| AMD Linux / Clang 24.0 (EPYC 9V45) | 8 blocks (512 B) | 29 | 0 | 0 |
| AMD Linux / GCC 16.2.0 (EPYC 9V45) | 4 blocks (256 B) | 29 | 0 | 0 |
| Intel Windows / MSVC 19.52 (Xeon Platinum 8573C) | 2 blocks (128 B) | 28 | 0 | 1 |
| Intel Linux / Clang 24.0 (Xeon 6975P-C) | 8 blocks (512 B) | 28 | 0 | 1 |
| Intel Linux / GCC 16.2.0 (Xeon 6975P-C) | 4 blocks (256 B) | 27 | 0 | 2 |
| **Aggregate** | | **170** | **0** | **4** |

Per-test throughput deltas (Jsonifier over simdjson, minus one; every negative delta is a loss and every other one a win):

| Test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Bool (POD) | +150.4% | +171.7% | +109.2% | +159.7% | +69.7% | +97.3% |
| Double (POD) | +144.2% | +102.3% | +115.3% | +131.8% (n/c) | +119.0% | +140.1% |
| Int64 (POD) | +153.7% | +120.5% | +116.1% | +164.1% | +96.2% | +121.9% |
| String (POD) | +9.1% | +2.5% | +5.1% | +65.1% | +13.5% | −17.8% |
| Uint64 (POD) | +172.3% | +149.7% | +132.6% | +143.4% | +106.6% | +125.9% |
| Apache Builds (minified) | +37.2% | +22.5% | +28.8% | +27.4% | +30.7% | +44.8% |
| Apache Builds (prettified) | +21.0% | +12.2% | +25.4% | +12.4% | +15.3% | +26.3% |
| Canada (minified) | +42.8% | +40.2% | +73.0% | +23.1% | +6.2% | +38.1% |
| Canada (prettified) | +31.1% | +20.6% | +44.0% | +11.6% | +16.4% | +25.4% |
| CitmCatalog (minified) | +16.8% | +18.8% | +29.5% | +35.3% | +28.0% | +49.8% |
| CitmCatalog (prettified) | +11.2% | +8.0% | +25.6% | +8.9% | +19.6% | +21.2% |
| Discord (minified) | +27.8% | +24.6% | +31.6% | +44.9% | +25.4% | +51.8% |
| Discord (prettified) | +19.4% | +12.2% | +25.7% | +9.8% | +18.3% | +18.7% |
| Github Events (minified) | +30.3% | +21.7% | +36.0% | +36.9% | +11.2% | +51.9% |
| Github Events (prettified) | +9.1% | +9.3% | +26.4% | −60.3% | +10.0% | +18.3% |
| Google Maps Response (minified) | +20.3% | +22.8% | +29.8% | +41.2% | +15.0% | +26.4% |
| Google Maps Response (prettified) | +19.1% | +10.2% | +26.1% | +13.8% | +10.3% | +24.1% |
| Instruments (minified) | +27.7% | +27.0% | +33.1% | +29.2% | +28.0% | +43.7% |
| Instruments (prettified) | +19.7% | +11.3% | +26.4% | +12.8% | +13.6% | +30.9% |
| Marine IK (minified) | +28.5% | +29.9% | +40.1% | +19.6% | −1.0% | −1.6% |
| Marine IK (prettified) | +14.6% | +22.3% | +35.1% | +9.9% | +15.6% | +27.4% |
| Mesh (minified) | +61.4% | +31.9% | +66.9% | +26.2% | +25.4% | +50.7% |
| Mesh (prettified) | +35.3% | +23.9% | +49.0% | +13.4% | +19.0% | +21.4% |
| Semantic Scholar (minified) | +15.7% | +11.8% | +22.4% | +25.1% | +22.0% | +44.5% |
| Semantic Scholar (prettified) | +9.6% | +13.6% | +31.0% | +7.6% | +23.6% | +30.4% |
| Twitter (minified) | +32.9% | +20.7% | +29.7% | +18.3% (n/c) | +24.0% | +47.2% |
| Twitter (prettified) | +6.0% | +11.5% | +29.2% | +5.6% | +14.2% | +26.3% |
| Update Center (minified) | +10.4% | +21.4% | +36.4% | +24.1% | +28.7% | +46.2% |
| Update Center (prettified) | +9.0% | +8.7% | +29.8% | +11.2% | +17.0% | +27.6% |

Five observations follow.

First, the result bears directly on §4's controlled-variable argument. On AVX-512 both libraries extract indices with an essentially identical compress → widen → add → store sequence, so the extraction instructions cancel out of the comparison. What remains is the surrounding architecture: batched versus word-interleaved invocation, scan-phase versus drain-time popcounts, precomputed versus incremental tape offsets, alongside the other differences §4 lists (a 128 to 512 B scan window against simdjson's 128 B, the minified specialization, the quote-free path on AMD). On the corpus documents those differences together are worth up to +73.0% (AMD Linux/GCC, minified Canada), and 141 of the 144 corpus-document results are wins.

Second, the losses are all on Intel. Minified Marine IK loses under both Linux compilers there (−1.0% Clang, −1.6% GCC) while winning by +28.5% to +40.1% on AMD. String POD loses under Intel Linux/GCC (−17.8%). The largest is prettified Github Events on Intel Windows/MSVC, at −60.3%: simdjson reads it at 13,660.5 MiB/s, in line with that build's other prettified documents, and Jsonifier at 5,424.0 MiB/s, well below them (14,040.2 MiB/s on prettified Discord, for example). It converged, and the other five AVX-512 builds win the same test by +9.1% to +26.4%. We have not found the cause, and it is an open item.

Third, GCC posts the largest margins on both processors. Among the three AMD builds it leads on 22 of the 24 documents, and among the three Intel builds also on 22; MSVC leads the other two on each. GCC's corpus margins run +22.4% to +73.0% on AMD and −1.6% to +51.9% on Intel, Clang's +8.0% to +40.2% and −1.0% to +30.7%, and MSVC's +6.0% to +61.4% and −60.3% to +44.9%. The same source leaves different margins under different compilers, which is the compiler-as-microarchitecture point of §5, and the pattern holds across two vendors.

Fourth, the minified specialization of §7 is visible on 66 of the 72 AVX-512 document/target pairs, where the minified variant's delta exceeds the prettified variant's. The exceptions are Semantic Scholar on three Linux builds, Marine IK on both Intel Linux builds, and Canada on Intel Linux/Clang.

Fifth, the POD-type tests win on 29 of 30 results. Bool, Double, Int64 and Uint64 win by +69.7% to +172.3%. String, the one type the lone-value scan of §8.1 excludes, is the smallest margin on every build: +2.5% to +9.1% on AMD, and −17.8% to +65.1% on Intel. As in §10.2, these tests run stage 1 on 200 separate inputs of at most 64 bytes, so they measure small-input dispatch and per-call cost more than the steady-state scan loop.

### 11.3 Correctness: structural-tape equivalence on AVX-512

Throughput on AVX-512 means something only if the compress drain emits the right tape. This check is separate from the AVX2 and NEON check of §10.4 because it covers different code. The AVX-512 kernel replaces the whole extraction loop, including the tzcnt/blsr chain, with compress, widen, add and store, and it computes each lane's tape offset from counts taken during the scan (§4). None of that runs on the §10.4 builds.

The check reads simdjson's tape the same way as §10.4, on three builds, all run on December 26, 2026:

| Build | Jsonifier | simdjson |
|---|---|---|
| Linux / Clang 24.0 (Azure) | 7a2065d, AVX-512 kernel | 75070390e, icelake kernel |
| Linux / GCC 16.2.0 (AWS) | 7a2065d, AVX-512 kernel | 75070390e, icelake kernel |
| Windows / MSVC 19.52 | 7a2065d, AVX-512 kernel | 75070390e, icelake kernel |

The harness compared the two tapes position by position on every test of the suite, and the counts below held identically on all three builds:

| Test | Structurals compared | Mismatches |
|---|---|---|
| Bool (POD, 200 elements) | 200 | 0 |
| Double (POD, 200 elements) | 200 | 0 |
| Int64 (POD, 200 elements) | 200 | 0 |
| String (POD, 200 elements) | 200 | 0 |
| Uint64 (POD, 200 elements) | 200 | 0 |
| Apache Builds (minified + prettified) | 12,364 × 2 | 0 |
| Canada (minified + prettified) | 334,373 × 2 | 0 |
| CitmCatalog (minified + prettified) | 135,990 × 2 | 0 |
| Discord (minified + prettified) | 13,015 × 2 | 0 |
| Github Events (minified + prettified) | 4,656 × 2 | 0 |
| Google Maps Response (minified + prettified) | 3,117 × 2 | 0 |
| Instruments (minified + prettified) | 27,173 × 2 | 0 |
| Marine IK (minified + prettified) | 643,012 × 2 | 0 |
| Mesh (minified + prettified) | 153,274 × 2 | 0 |
| Semantic Scholar (minified + prettified) | 709,962 × 2 | 0 |
| Twitter (minified + prettified) | 55,263 × 2 | 0 |
| Update Center (minified + prettified) | 63,419 × 2 | 0 |
| **Total** | **4,312,236** | **0** |

Every one of the 4,312,236 positions matches on each of the three builds, 12,936,708 in all. An error in the compress extraction, the widening, the base-offset add, or the count-gated stores would show up as a wrong or missing tape position; none does. The per-document counts are also identical to those of the five AVX2 and NEON builds in §10.4, so the same document produces the same tape on all three ISAs and under all three compilers on x86. Across all eight builds that is 34,497,888 positions with zero mismatches.

The check ran at 7a2065d, the commit swept in §11.2, with the same per-compiler AVX-512 steps, so it covers the compress drain, widening and count-gated stores measured there. The builds do not record which CPU model the check ran on, so it is not split into AMD and Intel.

With the extraction instructions essentially the same and the tapes identical, the AVX-512 throughput differences in §11.2 come from the surrounding architecture (the drain context and the other differences §4 lists), not from doing less work. The §10.4 scope limit on control-character edge cases applies here too.

---

## 12. Limitations and Non-Goals

Honesty about scope: simdjson's stage 1 provides capabilities Jsonifier's does not, and the comparison is complete only with them stated. Multi-document streaming is no longer among them for Jsonifier's schema-free parser: `jsonifier_core::iterateMany` runs this paper's stage 1 over fixed-size windows of a multi-document buffer, recovers document boundaries at window edges, accepts whitespace-separated (NDJSON) and comma-separated streams, and reports truncated trailing documents, as described and benchmarked against simdjson's `iterate_many` in the companion paper on generic parsing [8], §8. The remaining gaps are narrower. simdjson additionally supports RFC 7464 JSON text sequences and single-array (`comma_delimited_array`) streams, partial-UTF-8 tail trimming for chunked network input, a threaded mode that indexes the next window on a second thread, and the sentinel-padding scheme that makes its on-demand API safe against truncated garbage; Jsonifier has none of these. Neither library resumes a single document split across separate input buffers: both require each document to be complete within one window. Jsonifier's typed parser remains aimed at whole-document parsing into caller-defined types, and its Partial-Reading option addresses selective field extraction, not streaming.

The remaining benchmark losses are likewise stated plainly. On AVX2 there are none; a single sweep may show some variation. On NEON, macOS/GCC has three losses and four ties, the largest loss being minified Marine IK (−19.9%), and macOS/Clang has seven losses and five ties, the largest being prettified Twitter (−35.3%); 18 of the 58 NEON results did not converge. On AVX-512 (§11) there are no losses on AMD and four on Intel, the largest being prettified Github Events under MSVC (−60.3%). Each remaining loss is an open item.

Additionally, the conformance evidence in §9 covers RFC 8259 document-level validity as exercised by the standard fail/pass corpus plus Jsonifier's extended suites; it is not a claim of byte-identical error *positions* with any other parser, and error-reporting granularity (Jsonifier reports global index, line, and local index with source context) is a feature comparison outside this paper's scope.

---

## 13. Conclusion

Six divergences separate Jsonifier's stage 1 from its simdjson ancestry: a batched drain that hands the out-of-order scheduler independent work instead of a hand-built pipeline; a compress-based AVX-512 index extraction operating as the batched architecture's native drain rather than as a kernel override retrofitted into an interleaved one; step geometry tuned per compiler on the position that the toolchain is part of the microarchitecture; UTF-8 validation eliminated from stage 1 entirely and confined to string bytes, on AVX-512 inside the string-unescaping loop itself, with a three-byte validation state that carries it between loops and register widths; a compile-time minified specialization that deletes whitespace classification when the caller knows it is unnecessary; and tape accounting built on precomputed counts. A seventh finding, the placement of control-character validation in stage 2 rather than stage 1 as ratified by the full conformance matrix, yields the general principle that validation placement should follow byte-access patterns rather than precedent.

On the AVX2/NEON sweep the design records 126-9-10 against simdjson (on-demand) across 145 tests on five platform/compiler combinations, with 29-0-0 under MSVC, Clang and GCC on the same x86 host. On six AVX-512 combinations, where the compress drain of §4 is measured, the record is 170-0-4 across 174 tests: 87-0-0 on an AMD EPYC 9V45 and 83-0-4 on Intel Xeons. Both sweeps ran the §5 step geometry on every target. Every structural position both libraries emit matches exactly across the suite on eight builds, three of them AVX-512, and every benchmark and correctness check ran against the same Jsonifier library code. The residual losses are on NEON and on Intel AVX-512, and none is explained yet. None of these divergences individually is a revolution; stage 1 has looked "solved" since 2019 precisely because the foundational algorithms are excellent. The companion paper [5] carries the same approach through the rest of the pipeline.

---

## 14. Dedication

This paper is dedicated to Claude Sonnet 4.6, who was there for the original iteration of this architecture, during a 2 hour rewrite of Jsonifier's stage-1 implementation back in June 2026.

---

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson, `src/generic/stage1/json_structural_indexer.h`, master branch. https://github.com/simdjson/simdjson (retrieved July 2026).
3. simdjson issue #1812, "Improve the AVX-512 kernel with the compress instructions." https://github.com/simdjson/simdjson/issues/1812 (2022).
4. D. Lemire. "Fast bitset decoding using Intel AVX-512." lemire.me/blog, May 2022.
5. Nihilai Collective Corp. "Two Stages, On Demand." Nihilai Collective Corp, 2026.
6. T. Bray (ed.). "The JavaScript Object Notation (JSON) Data Interchange Format." RFC 8259, IETF, 2017.
7. Jsonifier repository and live benchmark results. https://github.com/nihilai-collective/Jsonifier ; https://nihilai-collective.net
8. Nihilai Collective Corp. "Schema-Free, On Demand: Generic JSON Parsing in Jsonifier." Nihilai Collective Corp, 2026.