# Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

---

## Abstract

This paper is about the divergences from the archetypal stage-1 algorithm, developed in 2019 in simdjson [1], that are made in Jsonifier's stage-1 algorithm. Instead of running an interleaved 64-byte pipeline, we batch the drain and fuse the scan, over platform-specific tunings of what we call "blocks", where a "block" represents 64 bytes worth of string data, represented as bits.

Across eleven builds, Jsonifier wins 308 of 319 tests against simdjson, ties 3 and loses 8.

---

## 1. Introduction

Jsonifier started out as more or less a perfect clone of simdjson [1, 2]. We had a feeling that they had "missed something", so we started changing it. The rest of the parser is in the companion paper, *Two Stages, On Demand* [5].

---

## 2. What we share with simdjson

Stage 1 writes down the position of every structural character (`{`, `}`, `[`, `]`, `:` and `,`), every opening quote, and the first character of every number, `true`, `false` and `null`. Anything else inside of a string is ignored, so it has to know where the strings are.

First it finds the escaped characters, so that a `\"` doesn't end the string. This is the same arithmetic as simdjson's [2], on 64 bytes at a time:

```cpp
JSONIFIER_INLINE uint64_t nextEscapeAndTerminalCodeImpl(const uint64_t potentialEscape) noexcept {
	static constexpr uint64_t oddBits{ 0xAAAAAAAAAAAAAAAAULL };
	const uint64_t maybeEscaped              = potentialEscape << 1;
	const uint64_t maybeEscapedAndOddBits    = maybeEscaped | oddBits;
	const uint64_t evenSeriesCodesAndOddBits = maybeEscapedAndOddBits - potentialEscape;
	return evenSeriesCodesAndOddBits ^ oddBits;
}
```

Then it works out which bytes are inside of a string, with a prefix XOR over the remaining quotes. On x86 that is a carry-less multiply, also as in simdjson.

We did add one shortcut here, for blocks with no quotes in them:

```cpp
return quotes ? finishNext() : finishNextNoQuotes();
```

A block with no quotes is either entirely inside of a string or entirely outside of one, so we can skip the multiply and reuse the state from the previous block. It did not surprise us that it didn't help everywhere, given that it introduced a branch. It is off in AVX-512 builds made on Intel processors, and on NEON.

---

## 3. Divergence 1: The Batched Drain

simdjson [2] writes each 64-byte block's positions to the tape while it works on the next block. Jsonifier scans 2, 4 or 8 blocks first (§5), and saves each block's structural mask and its count of set bits:

```cpp
array<uint64_t, simdBlocksPerStep> bitsArr;
array<uint64_t, simdBlocksPerStep> cntsArr;
processBlocksImpl<0>(bitsArr, cntsArr, blockPtr, ...);
processBlocksImpl<1>(bitsArr, cntsArr, blockPtr, ...);
...
add_tape_values<make_integer_sequence<simdBlocksPerStep>>::impl(bitsArr, cntsArr, tape + tapeCount, stepBaseIndex);
```

Then it writes out all of their positions together. `laneOffsets` adds up the counts, to find where each block goes on the tape:

```cpp
template<bool gateQuotes = true> JSONIFIER_INLINE static void impl(const array<uint64_t, blocksPerStep>& __restrict bitsArr,
	const array<uint64_t, blocksPerStep>& __restrict cnts, write_structural_index_ptr tape, size_type strIdx) noexcept {
	const array<uint64_t, blocksPerStep> offsets{ laneOffsets(cnts) };
	(drainLane<indices, gateQuotes>(bitsArr, cnts, tape + offsets[tag<indices>{}], strIdx), ...);
}
```

Jsonifier has scanned in batches since its first commit, in January 2023. The counting moved into the scan in June 2026.

---

## 4. Divergence 2: The AVX-512 Compress Drain

This technique is Lemire's, not ours. He published it in May 2022 [4], and simdjson's AVX-512 kernel uses it too [3].

We feed a register holding the values 0 to 63 into the compress instruction, along with the block's structural mask, and it packs the bytes picked by the mask together into the front of a single register. We then widen the results to 32 bits, 16 at a time, then the block's offset is added, and they are stored to the tape:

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

Most of this is the same in both libraries. There are two main differences in ours:

- It writes out all of the batch's blocks together (§3), using the counts from the scan.
- It builds the 0 to 63 register once per batch, in `impl`, because GCC was rebuilding it for every block.

---

## 5. Divergence 3: Per-Compiler Step Geometry

simdjson uses the same step for every compiler and every instruction set: 128 bytes, or two 64-byte blocks.

Jsonifier's step is a pair of `inline constexpr` values in `simd/simd_config.hpp`. The first is how many blocks are scanned per batch, and the second, the tape step, is how many indices are written at a time. One day we thought: "I wonder how much these `inline constexpr` values impact performance on a per platform basis." So we decided to run cartesian sweeps across the appropriate values. We were not surprised by the results. These are the values that Jsonifier uses now:

| ISA | Clang | GCC | MSVC/other |
|---|---|---|---|
| AVX-512 | 8 blocks (512 B) | 4 blocks (256 B) | 2 blocks (128 B) |
| AVX2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| AVX/SSE | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| SVE2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 | 4 blocks, tape step 2 |
| NEON | 4 blocks, tape step 2 | 4 blocks, tape step 4 | 4 blocks, tape step 2 |

AVX-512 has no tape step, because it writes its indices sixteen at a time (§4). The sweep results that we still have are from `package.json` files, rather than from this paper's documents, and we have none for the AVX/SSE and SVE2 rows. Other documents may do better with other values.

When less than a full batch is left, the batch is halved, down to a single block, and only the last partial block is handled separately (§8). Every benchmark in §10 and §11 ran with the values in this table.

### 5.1 Selecting the tier at build time

During CMake config time, Jsonifier executes a single binary that detects the CPU architecture on the current system, or allows you to manually override this with CMake cache values, through our CMake library [voided-hw-detection](https://github.com/nihilai-collective/voided-hw-detection). Set `JSONIFIER_SIMD_TIER` to build for a lower tier, or `JSONIFIER_CPU_INSTRUCTIONS` to choose the features yourself, such as when cross-compiling.

We pick the instruction set at build time because it allows for easier force-inlining of the various functions. The cost is that a binary for mixed hardware has to be configured for the lowest instruction set that it must support. The companion paper [5] covers this, and how simdjson does it instead, in its §7.

---

## 6. Divergence 4: UTF-8 Validation Confined to String Bytes

simdjson validates the entire input as UTF-8 during stage 1. One day we had the thought: "Wait, do you need to validate all of the bytes as UTF-8, or is that already handled implicitly by the surrounding JSON grammar?" We asked Gemini, who suggested that it would make sense to do it the way that we now do it.

The bytes only need to be validated as valid UTF-8 inside of the strings because, by definition, every other value that gets parsed gets validated as valid UTF-8, whether you are validating that it is a valid number, null, bool, or structural. So Jsonifier's stage 1 does no UTF-8 validation. A string is validated when it is read, and there is no option to turn it off.

On AVX-512, the validation is part of the loop that copies and unescapes the string, so each register is loaded once for both jobs:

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

On AVX2 and NEON, one loop validates the string, and a second one copies and unescapes it.

The validator uses the range-based algorithm that simdjson introduced. simdjson still uses it everywhere except AVX-512, where it switched to a different one in November 2026. Ours works on one register at a time, whatever its width:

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

### 6.1 Validation Across Width Transitions

A UTF-8 character can start in one register and end in the next, so the validator remembers the last register. Some of our string loops change register width partway through a string. If the next register is narrower, you would end up with an overflow of bytes from the last register, given that it is wider. If the next one is wider, there wouldn't be enough bytes to fill it.

It was Claude Fable 5's idea to carry the last three bytes instead, after we suggested that we find a way to carry over the validation state across different width SIMD registers. Three is enough because the check never looks back further than that:

```cpp
struct utf8_validation_state {
	uint8_t prevBytes[3];
	bool prevIncomplete;
	bool error;
};
```

Each loop loads this state into a register when it starts, and saves it again when it ends. If the state and the loop's input are all ASCII, the save is skipped. The unit tests put characters across these transitions, which have to pass, and cut characters off at them, which have to fail.

### 6.2 What gets checked, and what doesn't

simdjson's stage 1 rejects invalid UTF-8, unescaped control characters inside of strings, and unclosed strings, anywhere in the document, even in values that you skip. Jsonifier only checks the strings that you read. Run `validateUtf8` over the document if you need all of its bytes checked, or `validateJson` if you need the whole document validated.

Neither library tells you that a partially read document is valid JSON. For example, `{"skipped":[1,2,"x" ::: 4],"wanted":1}` is not valid JSON [6], but simdjson 5.0.2 returns `SUCCESS` when only `wanted` is read, and `TAPE_ERROR` when `skipped` is read too ([reproduction](https://godbolt.org/z/oj3hcfs5e)).

---

## 7. Divergence 5: The Minified Specialization

Stage 1 looks for whitespace so that it can tell where each value starts. We realized that, for minified JSON, we were performing operations on bytes that could not include any actual out-of-string whitespace, and decided that it would be more efficient to just not perform those operations.

`minified` is a compile-time option, so each setting gets its own loop. For prettified JSON, each block does this on x86:

```cpp
const uint64_t whitespace{ simd::ws_collector::impl(in01, whitespaceTableLocal) };
const uint64_t op{ simd::op_collector::impl(in01, opTable, spaceMask) };
const uint64_t follows{ simd::rope_detector<rope_block>::followsScalarEnd(op | whitespace | simd::rope_detector<rope_block>::quotes) };
return op | (follows & ~whitespace);
```

For minified JSON, it does this:

```cpp
const uint64_t op{ simd::op_collector::impl(in01, opTable, spaceMask) };
return op | simd::rope_detector<rope_block>::followsScalarEnd(op | simd::rope_detector<rope_block>::quotes);
```

Only use it if you are certain that the JSON data is minified. simdjson has no such option, so its stage 1 always looks for whitespace.

---

## 8. Divergence 6: Tape Accounting and Remainder Handling

simdjson counts a block's structurals when it writes them to the tape. Jsonifier counts them during the scan, and then adds up the counts to find where each block goes (§3).

Documents rarely end on a 64-byte boundary, so the last block is usually a partial one. Jsonifier reads all 64 bytes in place when that can't cross into another memory page. Otherwise it copies the block, and pads it with spaces. Either way, a mask drops every bit past the end of the input. It then writes the document's length once, to mark the end of the tape. simdjson always copies its last block into a buffer, with spaces after the end of the input, and writes the length twice, followed by a zero.

On AVX2, AVX and NEON builds, a last block of 32 bytes or less uses only as many registers as it needs. For example, 16 bytes takes a single 16-byte register. AVX-512 builds always use a full register.

### 8.1 Single values

There was a commit to simdjson that resulted in them pulling fairly far ahead of us on single values. We looked under the hood, found them running [single-atom parsing](https://github.com/simdjson/simdjson/pull/3106), and decided to implement it on our side. Theirs landed on November 20, 2026, and ours three days later.

For a single number, `true`, `false` or `null`, Jsonifier now skips the SIMD scan completely and writes a single entry to the tape, like simdjson does, after using a scalar scan. Both libraries had this when we ran the benchmarks.

---

## 9. Control characters

JSON does not allow raw control characters, such as an actual tab or line break, inside of a string [6]. simdjson checks every string in the document for them in stage 1.

Jsonifier checks for them when it reads the string. It made sense to validate as much as possible in the same SIMD registers, when the data in question was already resident within them. In the AVX-512 loop in §6, the `stops` mask finds quotes, backslashes and control characters together.

The unit tests cover this with 77 documents that have to fail, including a raw tab and a raw line break inside of a string, and 27 that have to pass.

---

## 10. Empirical Results: AVX2 and NEON

### 10.1 Methodology

Both libraries run stage 1 only, and neither one validates UTF-8 in these runs, so §6 plays no part in the numbers.

A number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie. Results that did not converge still count, and are marked n/c in the tables.

- **Tests:** 29 per build. Twelve documents, each minified and prettified, plus five single-value tests (Bool, Double, Int64, String and Uint64). Each single-value test runs stage 1 separately on 100,000 values taken from real documents. Strings average 61 bytes, doubles 14, and the other three about 5.
- **Commits:** Jsonifier d95b7fa and simdjson 347314131, on every build. The runs are from December 29 and 30, 2026.
- **Hardware:** an Intel i9-14900KF for all three x86 builds, and virtualized Apple M1 machines on CI for the two macOS builds.
- **Limits:** epochs start at 100 iterations, and stop at 5 seconds or 100,000 iterations. Caches are cleared once, before each library runs a test. A result converges with an RSE of at most 5% and a mean shift of at most 2.5% on x86, or 10% and 5% on macOS.

A delta is Jsonifier's throughput over simdjson's, minus one, so a positive number favors Jsonifier.

### 10.2 Results

Jsonifier goes **135-3-7** (wins, ties, losses) across 145 tests, and wins all 87 on x86.

| Platform / Compiler | Wins | Ties | Losses |
|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| Linux / GCC 16.2.1 (i9-14900KF, AVX2) | 29 | 0 | 0 |
| macOS / GCC 16.2.0 (Apple M1, NEON) | 26 | 1 | 2 |
| macOS / Clang 23.1.8 (Apple M1, NEON) | 22 | 2 | 5 |
| **Aggregate** | **135** | **3** | **7** |

| Test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Bool (POD) | +92.4% | +48.3% | +89.1% | +43.5% (n/c) | +82.6% (n/c) |
| Double (POD) | +66.9% | +51.2% | +78.4% | +113.4% (n/c) | +85.3% (n/c) |
| Int64 (POD) | +81.6% | +49.9% | +81.3% | +44.1% (n/c) | +114.7% |
| String (POD) | +64.3% | +12.1% | +21.7% | +52.7% (n/c) | +72.0% (n/c) |
| Uint64 (POD) | +83.5% | +43.7% | +70.1% | +62.8% | +82.6% (n/c) |
| Apache Builds (minified) | +24.3% | +18.4% | +24.0% | +81.9% (n/c) | +16.9% |
| Apache Builds (prettified) | +11.2% | +6.9% | +10.8% | +8.1% | −11.6% (n/c) |
| Canada (minified) | +31.1% | +22.7% | +33.9% | +16.6% | +34.2% (n/c) |
| Canada (prettified) | +30.0% | +14.5% | +24.6% | +16.2% (n/c) | +35.4% (n/c) |
| CitmCatalog (minified) | +8.1% | +11.3% | +7.3% | +20.3% (n/c) | +44.9% |
| CitmCatalog (prettified) | +12.6% | +3.9% | +15.1% | +19.4% | +23.3% |
| Discord (minified) | +5.8% | +7.6% | +11.1% | +10.5% | −30.0% |
| Discord (prettified) | +5.3% | +5.7% | +9.7% | −25.0% | −34.1% |
| Github Events (minified) | +23.3% | +10.2% | +22.9% | +26.2% | +3.6% |
| Github Events (prettified) | +10.9% | +3.9% | +9.5% | +21.9% | +4.4% (tie) |
| Google Maps Response (minified) | +7.3% | +6.7% | +6.8% | +17.4% | +10.9% |
| Google Maps Response (prettified) | +10.0% | +5.3% | +13.0% | +22.0% | −3.1% (tie) |
| Instruments (minified) | +7.6% | +9.8% | +10.8% | +6.2% | −15.3% (n/c) |
| Instruments (prettified) | +7.7% | +6.0% | +9.5% | +24.1% | −53.7% |
| Marine IK (minified) | +20.6% | +22.7% | +25.6% | −12.2% | +46.7% (n/c) |
| Marine IK (prettified) | +19.8% | +7.4% | +14.7% | +10.7% | +4.9% (n/c) |
| Mesh (minified) | +23.5% | +25.8% | +39.0% | +19.5% | +9.5% |
| Mesh (prettified) | +14.2% | +13.3% | +15.5% | +16.5% | +9.6% |
| Semantic Scholar (minified) | +18.4% | +11.3% | +11.1% | +13.7% | +48.9% |
| Semantic Scholar (prettified) | +12.6% | +3.9% | +6.9% | +6.8% (tie) | +43.5% |
| Twitter (minified) | +17.8% | +10.0% | +17.0% | +18.5% | +41.6% |
| Twitter (prettified) | +9.6% | +2.4% | +9.4% | +25.3% | +13.2% |
| Update Center (minified) | +23.1% | +14.3% | +32.9% (n/c) | +17.9% | +88.5% |
| Update Center (prettified) | +12.0% | +3.0% | +13.4% | +10.5% (n/c) | +15.5% |

All ten non-wins are on NEON. macOS/GCC loses prettified Discord (−25.0%) and minified Marine IK (−12.2%). macOS/Clang loses both forms of Discord (−30.0% minified, −34.1% prettified) and Instruments (−15.3% minified, −53.7% prettified), and prettified Apache Builds (−11.6%). 18 of the 58 NEON results did not converge, and one on x86. We have not found the cause of these losses.

The raw CSVs are in the Json-Performance repository, and the current results are at nihilai-collective.net [7].

### 10.3 What these numbers don't tell you

We are not sure which of the changes in §§3 to 8 made the biggest difference, given that we have not measured each one on its own.

### 10.4 Do both libraries emit the same tape?

Yes. We wanted to make sure that we were producing an identical output to a reputable "ground truth" for this type of processing, so we compared our tape to simdjson's, position by position, on the same 29 tests. Every position matches on all five builds:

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
| Bool (POD, 100,000 values) | 100,000 |
| Double (POD, 100,000 values) | 100,000 |
| Int64 (POD, 100,000 values) | 100,000 |
| String (POD, 100,000 values) | 100,000 |
| Uint64 (POD, 100,000 values) | 100,000 |
| **POD total** | **500,000** |

That is 4,811,236 positions per build and 24,056,180 across the five.

This ran on CI on December 30, 2026, with simdjson 347314131 and Jsonifier 3fbc649. That is slightly newer than the Jsonifier commit in §10.2, but the changes in between only remove redundant casts, merge two internal classes, and stop the build if certain names are already macros.

---

## 11. Empirical Results: AVX-512

### 11.1 Hardware and methodology

These are the only builds that run the compress drain of §4. All six ran on CI on December 29, 2026, with the same commits, tests, sampling and x86 convergence limits as §10.1. The AMD builds ran on an EPYC 9V45, the Intel Linux builds on a Xeon 6975P-C, and the Intel Windows build on an older Xeon Platinum 8573C. Jsonifier runs its AVX-512 kernel and simdjson its icelake kernel.

### 11.2 Results

Jsonifier goes **173-0-1** across 174 tests: 87-0-0 on AMD and 86-0-1 on Intel.

| Platform / Compiler | Step | Wins | Ties | Losses |
|---|---|---|---|---|
| AMD Windows / MSVC 19.52 (EPYC 9V45) | 2 blocks (128 B) | 29 | 0 | 0 |
| AMD Linux / Clang 24.0 (EPYC 9V45) | 8 blocks (512 B) | 29 | 0 | 0 |
| AMD Linux / GCC 16.2.0 (EPYC 9V45) | 4 blocks (256 B) | 29 | 0 | 0 |
| Intel Windows / MSVC 19.52 (Xeon Platinum 8573C) | 2 blocks (128 B) | 29 | 0 | 0 |
| Intel Linux / Clang 24.0 (Xeon 6975P-C) | 8 blocks (512 B) | 28 | 0 | 1 |
| Intel Linux / GCC 16.2.0 (Xeon 6975P-C) | 4 blocks (256 B) | 29 | 0 | 0 |
| **Aggregate** | | **173** | **0** | **1** |

| Test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Bool (POD) | +101.7% | +120.7% | +100.4% | +88.0% | +55.6% | +67.3% |
| Double (POD) | +161.3% (n/c) | +82.9% | +105.9% | +71.9% | +51.2% | +77.8% |
| Int64 (POD) | +78.1% | +66.7% | +87.8% | +70.2% | +57.4% | +80.5% |
| String (POD) | +41.7% (n/c) | +38.2% | +35.8% | +44.7% | +25.5% | +16.9% |
| Uint64 (POD) | +78.8% | +72.4% | +88.7% | +75.8% | +54.4% | +78.2% |
| Apache Builds (minified) | +36.4% | +25.1% | +42.2% | +31.0% | +35.6% | +50.0% |
| Apache Builds (prettified) | +17.1% | +10.5% | +34.3% | +8.9% | +9.0% | +26.6% |
| Canada (minified) | +72.3% | +42.6% | +73.8% | +21.6% | +16.1% | +39.5% |
| Canada (prettified) | +44.6% | +22.0% | +46.8% | +9.8% | +20.0% | +24.3% |
| CitmCatalog (minified) | +23.3% | +23.0% | +24.2% | +30.7% | +40.7% | +46.2% |
| CitmCatalog (prettified) | +25.5% | +11.7% | +21.1% | +12.2% | +19.4% | +24.5% |
| Discord (minified) | +43.4% | +28.3% | +34.2% | +30.7% | +28.3% | +35.8% |
| Discord (prettified) | +30.2% | +60.4% | +27.6% | +11.1% | +16.2% | +23.9% |
| Github Events (minified) | +43.7% | +24.5% | +36.0% | +19.8% | +26.0% | +35.2% |
| Github Events (prettified) | +27.4% | +8.5% | +27.1% | +8.1% | +16.7% | +19.6% |
| Google Maps Response (minified) | +23.4% | +27.1% | +30.4% | +31.3% | +29.6% | +18.4% |
| Google Maps Response (prettified) | +30.8% | +16.9% | +23.6% | +16.7% | +18.0% | +17.0% |
| Instruments (minified) | +32.5% | +28.6% | +35.9% | +33.0% | +35.8% | +45.3% |
| Instruments (prettified) | +23.5% | +16.3% | +25.1% | +14.6% | +13.8% | +26.2% |
| Marine IK (minified) | +34.6% | +31.0% | +42.5% | +17.9% | −3.6% | +0.9% |
| Marine IK (prettified) | +21.2% | +16.9% | +33.9% | +9.5% | +16.5% | +25.1% |
| Mesh (minified) | +66.2% | +43.2% | +68.3% | +30.0% | +34.5% | +41.2% |
| Mesh (prettified) | +48.8% | +18.8% | +50.5% | +12.7% | +19.9% | +23.8% |
| Semantic Scholar (minified) | +11.2% | +17.6% | +18.9% | +16.9% | +35.8% | +45.1% |
| Semantic Scholar (prettified) | +15.0% | +6.5% | +25.6% | +9.9% | +24.1% | +28.4% |
| Twitter (minified) | +33.9% | +21.9% | +34.4% | +22.5% | +30.0% | +43.8% |
| Twitter (prettified) | +22.8% | +11.8% | +29.7% | +3.2% | +16.0% | +21.4% |
| Update Center (minified) | +46.3% | +22.9% | +38.1% | +24.3% | +36.4% | +42.0% |
| Update Center (prettified) | +17.9% | +13.3% | +27.4% | +10.2% | +18.6% | +23.3% |

The one loss is minified Marine IK on Intel Linux/Clang (−3.6%). It is also the smallest win on Intel Linux/GCC (+0.9%), and we have not found the cause. Two tests did not converge, both on AMD Windows/MSVC.

The minified delta is larger than the prettified one on 64 of the 72 document and build pairs.

### 11.3 Do both libraries emit the same tape?

Yes. The same check as §10.4 ran on three AVX-512 builds (Clang 24.0, GCC 16.2.0 and MSVC 19.52) on December 29, 2026, with Jsonifier d95b7fa and simdjson 347314131. Every one of the 4,811,236 positions matches on each build, with the same count per document as in §10.4. Across all eight builds that is 38,489,888 positions with no mismatches.

---

## 12. Limitations

We are not sure that anyone would ever be using stage 1 in isolation, on its own. The numbers in §§10 and 11 only cover stage 1, and the full parses are in the companion paper [5].

simdjson can do some things around stage 1 that Jsonifier can't:

- **Stream formats:** it can read RFC 7464 sequences, and stream the elements of a single array as if they were separate documents. Both libraries can read streams of documents separated by whitespace or by commas, which for Jsonifier is covered in [8].
- **Threads:** it can run stage 1 for the next batch of a stream on a second thread.
- **Comments:** it can strip comments and trailing commas out of a document before parsing it.

Jsonifier also still loses eight of the 319 tests, seven on NEON (§10.2) and one on AVX-512 (§11.2).

---

## 13. Conclusion

Out of everything that we changed in stage 1, we would say that the one we are proudest of is probably our multi-platform `inline constexpr` tuning (§5).

Together, the changes win 308 of 319 tests against simdjson, tie 3 and lose 8, and both libraries still emit the same tape. The companion paper [5] covers the rest of the pipeline.

---

## 14. Dedication

This paper is dedicated to Claude Sonnet 4.6, who was there for the original iteration of this architecture, during a 2 hour rewrite of Jsonifier's stage-1 implementation back in June 2026.

---

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson, `src/generic/stage1/json_structural_indexer.h`, commit 347314131, December 2026. https://github.com/simdjson/simdjson
3. simdjson issue #1812, "Improve the AVX-512 kernel with the compress instructions." https://github.com/simdjson/simdjson/issues/1812 (2022).
4. D. Lemire. "Fast bitset decoding using Intel AVX-512." lemire.me/blog, May 2022.
5. Nihilai Collective Corp. "Two Stages, On Demand." Nihilai Collective Corp, 2026.
6. T. Bray (ed.). "The JavaScript Object Notation (JSON) Data Interchange Format." RFC 8259, IETF, 2017.
7. Jsonifier repository and live benchmark results. https://github.com/nihilai-collective/Jsonifier ; https://nihilai-collective.net
8. Nihilai Collective Corp. "Schema-Free, On Demand: Generic JSON Parsing in Jsonifier." Nihilai Collective Corp, 2026.