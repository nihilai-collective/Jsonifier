# Jsonifier Serialization: Design and Performance

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, November 2026*  

---

## Abstract

Jsonifier serializes a reflection-registered C++ object in two passes: an exact-or-over size estimate, one buffer resize, then a single branch-light write pass that never checks capacity. Every byte the schema already knows (key names, quotes, colons, commas, indentation) is folded at compile time into packed integer constants and emitted with fixed-width stores, so the runtime work left is the data itself: strings, numbers and container lengths.

This paper describes that design as it stands in `include/jsonifier-incl/serializing/` (`serializer.hpp`, `serialize_impl.hpp`) and its helpers for strings (`string_utils.hpp`), integers (`i_to_str.hpp`) and floats (`d_to_str.hpp`).

## Architecture

The whole pipeline is resolved at compile time from `jsonifier::core<T>` and `serialize_options`: one sizing walk, one resize, one write walk.

```mermaid
flowchart LR
    A["serializeJson<br/>entry point"] --> B["Size pass<br/>staticSize shortcuts"]
    B --> C["One resize<br/>bound + 64 bytes slack"]
    C --> D["Write pass<br/>fixed-width overstores"]
    D --> E["Member headers<br/>one packed store each"]
    D --> F["Strings<br/>SIMD, SWAR, scalar"]
    D --> G["Integers<br/>4 digits per store"]
    D --> H["Floats<br/>zmij shortest round-trip"]
```

The `serialize<options>` dispatcher is a force-inlined (`JSONIFIER_INLINE`) forwarder for every value type: it strips cv and reference qualifiers and calls that type's `serialize_impl` specialization directly. Each registered type gets its own `serialize_impl` specialization: objects, maps, vectors, fixed arrays, tuples, strings, chars, enums, numbers, bools, pointers and optionals, raw JSON, null, and variants (via `visit`). Every `impl` is force-inlined; the only outlined (`JSONIFIER_NOINLINE`) calls are the object and array cases of raw JSON.

The serializer is compiled once, for the single instruction-set tier chosen at CMake configure time (detected on the build machine, or named by `JSONIFIER_CPU_INSTRUCTIONS`, and capped with `JSONIFIER_SIMD_TIER`). `serializeJson` calls `serialize<options>::impl` directly, with no CPUID read, function pointer, virtual call or per-call check.

## Key techniques

### Size first, then write without bounds checks

`get_size_impl` computes an upper bound for the output before a byte is written. Fixed-width types report a `staticSize` (numbers and enums 32, `bool` 5, `char` 8, null 4), so a `vector<double>` is sized as `n × 32` plus separators with no loop. Strings are sized at `6n + 2` by default, the worst case where every byte becomes a `\u00XX` escape. With `prescanStrings` set, each string is scanned instead and sized at its exact escaped length plus 2 for the quotes (see *Pre-scanning strings*). Object keys contribute `key.size() + 3` (or `+ 4` when prettified) as a compile-time constant.

`serializeJson` adds 64 bytes of slack and calls `resize_and_overwrite` when the buffer has it, so no zero-fill happens. The write pass then trusts the bound completely: no growth checks, no reallocation, and every writer may overstore (write 8 bytes, advance 4) into the slack.

### Writing through `resize_and_overwrite`

When the output buffer has C++23's `resize_and_overwrite` (detected by the `resize_and_overwriteable_types` concept), the whole write pass runs inside it. `std::string::resize_and_overwrite(n, op)` grows the buffer to at least `n` without initializing it, calls `op(data, n)`, and sets the final size to whatever `op` returns. One call replaces the usual three steps: zero-filling resize, write, shrinking resize.

The `op` Jsonifier passes is `serialize_writer_ro`, a small functor that holds a reference to the object:

```cpp
template<serialize_options options, typename value_type> struct serialize_writer_ro {
	JSONIFIER_INLINE uint64_t operator()(char* ptrNew, uint64_t) noexcept {
		read_buffer_ptr start = std::bit_cast<write_buffer_ptr>(ptrNew);
		return static_cast<uint64_t>(serialize<options>::impl(object, start, 0) - start);
	}

	JSONIFIER_INLINE serialize_writer_ro(value_type& __restrict objectNew) noexcept : object{ objectNew } {
	}

	serialize_writer_ro& operator=(const serialize_writer_ro&) noexcept = delete;
	serialize_writer_ro& operator=(serialize_writer_ro&&) noexcept		= delete;
	serialize_writer_ro(const serialize_writer_ro&) noexcept			= delete;
	serialize_writer_ro(serialize_writer_ro&&) noexcept					= delete;

	value_type& __restrict object;
};
```

- **`operator()` is force-inlined.** `JSONIFIER_INLINE` makes the compiler expand the serializer into the standard library's call site, instead of leaving an out-of-line function that the library calls. The write pass then runs as part of `resize_and_overwrite`'s own body, with the buffer pointer in a register and no extra call frame. Whether `resize_and_overwrite` itself inlines into `serializeJson` is still the compiler's choice.
- **The functor is a reference and a function.** It holds only `value_type& object`, and its copy and move operations are deleted. `resize_and_overwrite` takes `op` by value, which compiles only because `serializeJson` passes a prvalue: C++17's guaranteed copy elision constructs the functor directly in the parameter, so passing it costs nothing and the object is never copied.
- **The length comes straight from the pointer.** `operator()` returns the end pointer minus the start, so the final size is set from the write itself, with no second pass and no separate size variable.

Buffers without `resize_and_overwrite` take a fallback: `resize` to the bound if the buffer is smaller, write, then `resize` down to the written length. That path zero-fills on growth.

Single values skip the size pass entirely. A lone number reserves its type's maximum digit count, a lone string `6n + 2` plus one SIMD register, and a lone `bool` 8 bytes, each passed straight to the same `resize_and_overwrite` call.

### Schema text as packed integers

`packed_blitter` turns `"key":` into one constant at compile time. Literals up to 8 bytes become a single 2, 4 or 8-byte integer; longer ones become an array of `uint64_t` rounded up to 16 or a multiple of 32. Writing a member header is one `pow2_memcpy::impl` store and a pointer bump by the true length.

### Member iteration: CABERIHT

Object members are walked with CABERIHT, Constexpresh Aggregated Bases for Efficient Runtime Iteration of Heterogeneous Types. It is CAFBERIHT without the filter; the full pattern, with compile-time filtering, is described in [its own paper](https://nihilai-collective.net/cafberiht) [1]. Each member becomes a base class, and one fold expression over those bases writes the whole object in declaration order.

1. **One base per member.** `get_serialize_base` expands an index sequence over the `core<T>::parseValue` tuple and wraps each entry in `json_entity_serialize<options, entity>`. Each base carries its member's `name`, `memberPtr` and `isItLast` as compile-time constants.
2. **Aggregate the bases.** `serialize_map<bases...>` inherits from every one of them, so a type with 12 members gets one type with 12 bases.
3. **Fold over them.** `iterateValues` is a single fold, `((bufferPtr = bases::processIndex(value, bufferPtr, indent)), ...)`. Each `processIndex` is a static function of its own base, so every call is direct and resolved at compile time.

Inside each `processIndex`, nothing about the member is decided at runtime:

- the header `"name":` is that base's own `packed_blitter` constant;
- the value type is known, so `serialize<options>::impl` picks its writer with no dispatch;
- the trailing comma comes from `if constexpr (!isItLast)`, not an index check.

The sizing pass uses the same pattern: `size_getter_map` aggregates `json_entity_size` bases and folds `processIndex` over them, so both passes walk members the same way.

The result is no virtual calls, no `std::tuple` `get<I>` recursion, no runtime member index and no loop over members. A whole object becomes straight-line code: a run of fixed stores for headers and commas, with the value writers in between. The CAFBERIHT paper measures this same fold-over-bases dispatch as zero overhead against a hand-written baseline by assembly diff.

Runtime key exclusion (`jsonifierExcludedKeys`) is a separate mechanism, a set lookup inside each `processIndex` (see Limitations).

### Copies have a compile-time power-of-2 size

Nearly every copy on the write path has a power-of-2 size fixed at compile time: 2, 4 or 8 bytes. `pow2_memcpy::impl<size>` takes the size as a template argument and `static_assert`s `std::has_single_bit(size)`, so a copy of any other size will not compile. A `memcpy` of 2, 4 or 8 bytes known at compile time lowers to a single unaligned load and store, with no call, no length branch and no tail loop.

What this does to the generated code:

| Copy | Typical x86-64 | Typical ARM64 |
| --- | --- | --- |
| `std::memcpy`, runtime length | `call memcpy` (or an inline length dispatch with branches and a tail loop) | `bl memcpy` |
| `jsonifierMemcpy`, runtime length under 256 bytes | at most four compare-and-branch steps on the length (no jump table), then two overlapping 1 to 128-byte copies, each split into register-width load–store pairs | the same, with `ldr`/`str` or `ldr q`/`str q` pairs |
| `jsonifierMemcpy`, runtime length of 256 bytes or more | `call memcpy` | `bl memcpy` |
| Compile-time 7 bytes | two overlapping 4-byte moves, or 4 + 2 + 1 | several loads and stores |
| Compile-time 2 / 4 / 8 bytes | one `mov` load, one `mov` store | one `ldrh`/`ldr` and one `strh`/`str` |
| Compile-time 2 / 4 / 8 bytes of constant data | 2 or 4 bytes: one immediate store, no load (`mov dword ptr [rdi], imm32`); 8 bytes: one `movabs` of the constant into a register, then one `mov` store (a single `mov qword ptr [rdi], imm32` only when the value fits a sign-extended 32-bit immediate) | a constant materialized in a register, then one `str` |

- **No call.** A call to `memcpy` clobbers every caller-saved register, so live values have to be spilled and reloaded around it. Without the call, the buffer pointer and the values being written stay in registers across every member write of the object.
- **No length branches.** A runtime `memcpy` has to dispatch on the length before it copies anything. A fixed-size copy has no branch to predict or mispredict.
- **Constants become immediates.** Key headers, `true`/`false` and the empty `{}`/`[]`/`""` literals are compile-time data. Their copies can fold into immediate stores, so writing a member header needs no memory read at all.
- **Runtime lengths stay short.** Copies whose length is only known at run time, such as the runs that Minify and Prettify carry over, go through `jsonifierMemcpy` (`utility.hpp`). It sorts the length into a power-of-2 bucket `b`, where `b ≤ length < 2b`, and copies the first `b` bytes and the last `b` bytes. The two copies overlap, so any length from 2 to 255 bytes takes one fixed-size copy pair (a single byte takes one store), with no loop and no tail. Buckets wider than the vector register are split into register-width moves: the 128-byte bucket is 8 moves on AVX2, 4 on AVX-512 and 16 on SSE or NEON. Only lengths of 256 bytes or more reach `std::memcpy`. `jsonifierMemcpyUpTo<maxBytes>` takes a compile-time upper bound and leaves out every bucket above it, so a caller whose length is bounded never pays for the cases it cannot hit.
- **The bucket is chosen by a compare tree, not a jump table.** `dispatchBuckets` is a balanced binary tree of `length < 2^k` tests generated at compile time, so the bucket is found in at most four conditional branches on the length itself, with no `lzcnt` and no indirect jump. A switch on `std::bit_width(length)` compiled to a jump table on GCC and lost to glibc's `memcpy`; the tree compiles to the same branch-only shape on GCC and Clang, and in the [memcpy-decomp](https://github.com/nihilai-collective/memcpy-decomp) [2] harness it beats `std::memcpy` on every range tested, from 1–15 to 1–129 bytes, on all five platforms.
- **Inlining and scheduling.** Each copy is one or two instructions, so a whole object's serializer inlines into straight-line code. The compiler can then interleave stores from neighbouring members with the value work between them.

**What actually reaches `jsonifierMemcpy`.** We counted the length of every call to `jsonifierMemcpy` and `jsonifierMemcpyUpTo`, separately, over one instrumented run of the unit tests in `unit-tests/parsing_tests.hpp`. The counters were a temporary patch and are not in the library.

| Length | `jsonifierMemcpy` calls | Share | `jsonifierMemcpyUpTo` calls | Share |
| --- | --- | --- | --- | --- |
| 0 | 13,040 | 1.16% | 0 | 0.00% |
| 1 | 4,012 | 0.36% | 938 | 0.22% |
| 2–3 | 9,592 | 0.85% | 1,891 | 0.44% |
| 4–7 | 22,641 | 2.01% | 8,303 | 1.93% |
| 8–15 | 185,573 | 16.47% | 411,279 | 95.82% |
| 16–31 | 735,745 | 65.29% | 6,797 | 1.58% |
| 32–63 | 149,125 | 13.23% | 0 | 0.00% |
| 64–127 | 6,552 | 0.58% | 0 | 0.00% |
| 128–255 | 312 | 0.03% | 0 | 0.00% |
| 256 or more (`std::memcpy`) | 351 | 0.03% | 1 | 0.00% |
| **Total** | **1,126,943** | | **429,209** | |

Two lengths dominate `jsonifierMemcpy`: exactly 16 bytes (659,358 calls, 58.5%) and exactly 32 bytes (146,188 calls, 13.0%), with a smaller spike at exactly 64 (3,688 calls). That matches the member-header blit, whose length `lengthToCopy` is the key literal rounded up to 16, 32 or 64 bytes. Those calls carry a template-constant length, so they fold to fixed-size vector stores. Of the 1,126,943 calls, 99.69% are 64 bytes or less, and only 351 (0.03%) are 256 bytes or more and reach `std::memcpy`.

`jsonifierMemcpyUpTo` is narrower still. 95.8% of its 429,209 calls fall in the 8–15 bucket, led by 10 bytes (31.8%) and 9 bytes (22.4%), and every call but one is 31 bytes or less. The one exception was a single 339-byte copy, which took the `std::memcpy` fallback.

That is why the writers round up and overstore instead of copying exact lengths. A 5-byte `false` is one 8-byte store. A 3-digit group is a 4-byte load followed by a 2-byte and a 1-byte store. A 7-byte key literal is one 8-byte store. The pointer then advances by the true length, and the size pass's slack absorbs the extra bytes.

Key literals longer than 8 bytes copy 16 bytes, or a multiple of 32, through `jsonifierMemcpy` rather than `pow2_memcpy::impl`. That is why they appear in the counts above, but `lengthToCopy` is still a compile-time constant, so the force-inlined call folds its length dispatch away. When serializing an object, the copies whose length is known only at runtime are off the common path: the clean runs and escape sequences of a string block that holds an escapable byte (see *Strings*), raw JSON passthrough, and the memset for indents deeper than 8 levels. The Minify and Prettify reformatters are the exception: they copy each run of input between structural characters at its runtime length, through `jsonifierMemcpy`, as their common path.

### Booleans: one subtraction, one store

A `bool` becomes JSON with no branch and no table lookup. Two 64-bit constants are built at compile time, each in the native byte order:

- `falseVInt` holds the bytes `false` packed into one word (435728179558, `0x65736C6166` on little-endian).
- `trueVInt` holds the difference between the `false` word and the `true` word (434025983730), not the `true` word itself.

The writer computes `state = falseVInt - value × trueVInt`. When `value` is 0 the result is the `false` word. When it is 1 the difference cancels and the `true` word is left. One 8-byte store writes it, and the pointer advances by `5 - value`, so `true` moves 4 bytes and `false` moves 5. The extra bytes land in the slack the size pass reserved (5 bytes per bool plus 64 at the end) and are overwritten by whatever comes next.

On the Bool test this writer leads Glaze by 9.83–15.65× freshly allocated on all five builds.

### Strings: picked by length

`string_serializer::impl` sorts every string into one of three length classes before it touches a byte. In all three the escapable bytes are the same: `"`, `\` and anything below 0x20.

1. **Under 16 bytes: one page-safe vector.** If the source does not sit within 16 bytes of the end of a 4 KiB page, `pageSafeShortImpl` loads a full 16-byte vector, masks its escape bits to the string's true length and, when nothing is set, stores all 16 bytes and advances by the length. A short clean key or value is one load, one test and one store, with no branch on its length. Reading past the string's end cannot fault, because the page check guarantees the 16 bytes are mapped; under ASan the load moves into a `JSONIFIER_NO_SANITIZE_ADDRESS` helper so the sanitizer does not flag it. Near a page end the string falls back to two overlapping 4- or 2-byte loads (`smallImpl`) below 8 bytes, or SWAR on 64-bit words (`swarFinish`) from 8 to 15.
2. **16 to 64 bytes: head and tail.** `mediumImpl` loads one vector from the start of the string and one ending at its last byte, tests both and, when both are clean, stores both. The two overlap in the middle, so any length in the range is covered with no loop and no remainder: 16-byte vectors up to 32 bytes, then 32-byte vectors on AVX2, or two 16-byte head-and-tail pairs over 32-byte halves where the widest register is 16 bytes. A string with any escapable byte returns `false` and takes the general path.
3. **Everything else: check first, then store.** The general path walks the widest available SIMD width down to the narrowest, testing each block before storing it. A clean block is stored and advances the full width; a dirty one is split into 16-byte lanes (`escapeLane`), which copy the clean runs at their exact lengths and write each escape from a 256-entry table. The last partial block is one 16-byte load ending at the string's last byte (`overlappedFinish`), with its escape mask shifted down to the bytes not yet written, and clean bytes are copied at their exact length.

### Integers: 4 digits per store, split at 10^8

Integers go through `to_chars` in `i_to_str.hpp`, which has one specialization per width (8, 16, 32 and 64-bit unsigned) plus one for every signed type.

1. **Sign.** A signed value stores `'-'` unconditionally and advances the pointer by one only when the value is negative, then takes its magnitude in the unsigned type of the same width (`0 - v` when negative), so `INT64_MIN` works too. The magnitude goes to the unsigned writer of that width.
2. **Below 10^8.** `writeBelow1e8` covers every value under 100,000,000 with at most two compares. Below 100 it copies 2 bytes from a 100-entry table of one- or two-digit groups and advances by 1 or 2. Below 10,000 it copies 4 bytes from the 10,000-entry four-digit table, starting past the leading zeros, so the store is always 4 bytes and the pointer advances by the true length. Otherwise it splits the value into two 4-digit halves, writes the high half the same way and the low half as a full 4-byte group.
3. **10^8 and above.** On GCC, and on builds without SIMD, a 64-bit value splits once at 10^8 into a high part and an 8-digit low part, and splits the high part again when it is itself 10^8 or more, so a 20-digit value is a 1-to-4-digit head plus two 8-digit blocks. A 32-bit value needs only one split, into a 1- or 2-digit head and one 8-digit block. Every 8-digit block is two 4-byte stores from the four-digit table.

Inside an 8-digit block the split at 10^4 is a multiply by 109951163 and a shift right by 40. The 10^8 splits are plain divisions by a constant, which the compiler lowers to a multiply by a reciprocal.

So a 20-digit `uint64_t` is two 10^8 splits, one 10^4 split per 8-digit block and five 4-byte stores, with no loop and no per-digit work. Each table copy writes a full 2 or 4 bytes while the pointer advances only past the digits that count, so a short head can write a few bytes beyond its digits; the next store overwrites them, and the 32 bytes the size estimate reserves per number cover the last one.

**The 16-digit vector writer.** On SIMD builds compiled by anything other than GCC (`scalarIntegerWriter` is false there), a 64-bit value of 10^8 or more skips those scalar splits. A value under 10^16 goes to `wide_digit_writer::writeNineToSixteen`, which converts all 16 digit positions at once and then drops the leading zeros; a larger value writes its 1-to-4-digit head from the four-digit table and its last 16 digits with `writeSixteen`, which trims nothing. How the 16 digits are produced depends on the instruction set:

- **AVX-512 with IFMA.** One split at 10^8 puts each 8-digit half in a vector, `_mm512_madd52hi_epu64` and `_mm512_madd52lo_epu64` peel the digits against fixed-point reciprocals, and `_mm512_cvtepi64_epi8` narrows each half to eight ASCII bytes. One byte compare against `'0'` counts the leading zeros, and `_mm_maskz_compress_epi8` squeezes them out before a single 16-byte store.
- **AVX2 and NEON.** A BCD conversion adapted from zmij (`simd_digits.hpp`) splits the value into two 8-digit halves, then into 4-digit groups and single digits with vector multiply-high and multiply-add steps (`toBcd4x4`). A compare and a byte mask count the leading zero digits, and one byte shuffle through `wideShiftTable` moves the significant digits to the front before the `'0'` bias is ORed in and 16 bytes are stored.

Either way the pointer advances past the significant digits only, and the per-number slack covers the overstore.

**Arrays of integers: a profiled width.** A vector of integers is written by one `profiled_integer_writer` for the whole array. It starts in the one-or-two-digit class, so each element costs one compare against 100 and one 2-byte table copy. The first element that does not fit calls `profile` once (`JSONIFIER_NOINLINE`, so it stays off the hot loop), which moves the writer to the four-digit or the eight-digit class for the rest of the array; values of 10^8 or more, and any later element above the chosen class, go through `to_chars` as usual.

With the string reused, Jsonifier leads the fastest other library on Int64 on all five builds, by 1.04× to 2.16×, and on Uint64 on four of them, by 1.03× to 2.43×; on macOS / GCC the reflection writer ties Uint64 (2,749 vs 2,568 MiB/s).

### Floats

Doubles go through `jsonifier::internal::write`, a shortest-round-trip formatter vendored in `d_to_str.hpp`.

**Arrays of doubles: a profiled decimal count.** A vector of doubles is written by one `fixed_decimal_double_writer` for the whole array. It starts by assuming whole numbers: a value below 10^15 that equals its own integer conversion is written as that integer through `to_chars<uint64_t>` followed by `.0`. The first value that does not fit calls `profile` once, which scales it by 10^9, checks that dividing back reproduces the value exactly, and strips trailing zero digits to find how many decimals the array uses. From then on, a value with magnitude from 10^-4 up to a bound that keeps the scaled value below 2^50 is scaled by that power of ten, rounded, and accepted when dividing back gives the same double and its last decimal is not zero. The whole part goes through the integer writer, then the fraction plus 10^d, so its leading zeros come for free, and the `1` that addition put in front is overwritten with the decimal point. Anything else, and every value after a failed profile, goes to the shortest-round-trip formatter.

## Minified and prettified output

`serialize_options` carries `prettify`, `indentSize` (default 3), `indentChar` (default space) and `prescanStrings` (default false) as template parameters, so the two modes compile to separate code with no runtime mode check.

| Piece | Minified | Prettified |
| --- | --- | --- |
| Member header | `"key":` packed store | `"key": ` packed store |
| Separator | one `,` byte | `indent_table<",\n">` blit |
| Open / close | one `{` / `}` byte | `"{\n"` + indent, `"\n"` + indent, then `}` |
| Size estimate per member | `key + 3` | `key + 4`, plus `2 + indent` per separator |

`indent_table` prebuilds, at compile time, the prefix (`,\n`, `{\n` or `\n`) followed by 8 levels of indent characters as a packed `uint64_t` array. A newline plus indent is a short run of 8-byte stores from that table, rounded up into the slack. Nesting deeper than 8 levels falls back to `memset` for the remainder, marked `[[unlikely]]`.

This prettify path is the direct one, used when serializing an object. Prettifying existing JSON text is a separate path (`prettifier.hpp`) built on the stage-1 structural index described in [*Two Stages, On Demand*](https://github.com/nihilai-collective/jsonifier/blob/main/Two-Stages.md) [3].

## Performance results

Jsonifier was fastest in 244 of the 255 write tests on five builds, tied 3 and lost 8. With the output string reused across iterations it was fastest in 248 of 255, tied 3 and lost 4. Each build runs 51 write tests: five single-value tests, eleven corpus documents in minified and prettified form, the same eleven documents as "Small" cut-down copies (at most 5 KiB minified) in both forms, and the Minify and Prettify reformatting tests. Jsonifier wins Minify on every build in both runs except freshly allocated macOS / Clang, where simdjson On Demand takes it, and wins Prettify on every build except freshly allocated Windows / MSVC. Freshly allocated, three losses are to Glaze: minified Twitter and Prettify on Windows / MSVC, and minified Canada on macOS / Clang. One is to simdjson On Demand: Minify on macOS / Clang. The other four are against simdjson's reflection writer, which exists only on GCC, all on macOS / GCC: String, minified Canada, minified CitmCatalog and minified Canada Small. The three freshly allocated ties are also against the reflection writer on macOS / GCC: minified Google Maps Response, CitmCatalog Small and Github Events Small. Reused, the four losses are minified Canada on macOS / Clang, to Glaze, and minified Canada, CitmCatalog and Canada Small on macOS / GCC, to the reflection writer; the three ties are String, Uint64 and minified CitmCatalog Small on macOS / GCC. Linux / Clang and Linux / GCC win all 51 tests in both runs, and Windows / MSVC wins all 51 reused. Prettified documents are where the lead is widest. Freshly allocated, full-size documents lead Glaze by 1.26–6.93× across the five builds and the reflection writer by 11–56× on the two GCC builds; Small documents lead them by 1.19–7.55× and 11–56×. Three AVX-512 builds are reported separately, in *AVX-512 builds* below: there Jsonifier was fastest in 149 of 153 write tests freshly allocated and 151 of 153 reused.

These results come from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [4] sweep published November 30, 2026, with Jsonifier [b2e57bf](https://github.com/nihilai-collective/jsonifier/commit/b2e57bf) [5], Glaze [283c9664](https://github.com/stephenberry/glaze/commit/283c9664) [6], simdjson [6584ccc9c](https://github.com/simdjson/simdjson/commit/6584ccc9c) [7] and BenchmarkSuite [23af44c](https://github.com/nihilai-collective/benchmarksuite/commit/23af44c) [8] on every build. Sampling and tie rules match those in [*Two Stages, On Demand*](https://github.com/nihilai-collective/jsonifier/blob/main/Two-Stages.md) [3]. `simdjson (reflection)` is simdjson 5's C++26 `to_json`. It only runs on GCC, which has P2996 reflection. Its writer has no single-pass pretty mode, so its prettified results are a small fraction of its minified throughput. The Minify and Prettify tests reformat existing JSON text instead of serializing objects; they compare Jsonifier against Glaze and simdjson On Demand and are counted with the rest.

### Method

**Hardware and builds.**

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | Intel Core i9-14900KF | Linux 7.0.0-44 | AVX2 | AVX2 / SSE4.1 | haswell |
| Linux / GCC 16.2 | Intel Core i9-14900KF | Linux 7.0.0-44 | AVX2 | AVX2 / SSE4.1 | haswell |
| macOS / Clang 23.1 | Apple M2 Pro (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| macOS / GCC 16.2 | Apple M2 Pro (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| Windows / MSVC 19.52 | Intel Core i9-14900KF | Windows 10.0.26200 | AVX2 | AVX2 / SSE4.1 | haswell |

Each library picks its own instruction set at build or run time; the table lists what produced these results. Glaze reports a backend per subsystem, so its string escaper and float writer can differ within one build.

**What is timed.** Every test runs twice. In the freshly allocated run, each iteration constructs a new output string, serializes into it, and destroys it, all inside the timed region, so allocation and deallocation are part of every measurement. In the reused run, labelled "(Reused)" in the sweep, the string is created once and held across iterations; it is cleared, keeping its capacity, outside the timed region before each iteration, so only the serialize work is measured. Both runs are tabulated below, freshly allocated first. The "Small" documents are cut-down copies of each corpus document, at most 5 KiB minified, and measure per-call overhead more than steady-state throughput. CPU caches are cleared before iterations. All libraries serialize the same test data.

**Throughput.** MiB/s counts output bytes: each iteration is credited with the size of the JSON string that library produced, and throughput is total bytes over total time in the kept epoch window. MB here means 2²⁰ bytes. Output sizes can differ slightly between libraries for the same data, because each formats floats in its own way; on the Double test, for example, Glaze writes 1,798 bytes, while Jsonifier and simdjson's reflection writer write 1,997 each. Each library is credited with its own output size. Ratios are computed from unrounded throughput, so one recomputed from the rounded values shown can differ in the last digit.

**Sampling.**

1. Iterations start at 100 and double each epoch (100, 200, 400, …) up to 100,000.
2. Each epoch runs all its iterations and evaluates a trailing window of max(iterations / 10, 30) samples, capped at 100,000.
3. Sampling never stops early: epochs continue until 5 seconds have elapsed or the iteration cap is reached.
4. Every epoch after the first is scored by its relative standard error plus its epoch-over-epoch mean shift, and the lowest-scoring epoch is kept as the result.

**Convergence.** A kept epoch counts as converged only if its RSE is under 5% and its mean shift under 2.5% on the three x86 builds, or under 10% and 5% on the virtualized M2 Pro. Non-converged results are included in the rankings and in the win, tie and loss counts. Each one is marked n/c in the tables below, and a test with a non-converged result should be read with reduced statistical confidence.

**Ranking.** Libraries are ordered by throughput. Variance is Bessel-corrected, and two neighbouring libraries tie when Welch's t-test (two-sided, p < 0.05) on their per-call times cannot separate their kept epochs. Jsonifier is counted as a win when it ranks first and no other library is statistically tied with it, as a tie when it is statistically tied with another library at its rank, and as a loss when another library ranks above it and none is tied with it. Every tie in this sweep is at the top. Because the verdict is a significance test and not a ratio threshold, a lead of a few percent with tight samples is decisive: on Linux / GCC, Uint64 reused (3,050 vs the reflection writer's 2,964 MiB/s) is a win of 1.03×, while a 5% lead with RSEs of 2.9% and 2.8% can still be a tie (see *Losses and ties*). Because the order follows MiB/s, which credits each library its own output size, a library that is faster per call can still rank below one that writes more bytes. No single-value verdict in this sweep turns on that: on Double and Int64, Jsonifier and the reflection writer write the same bytes, so the MiB/s order is also the per-call order.

**Caveats.** Keeping the quietest epoch favours each library's least-disturbed stretch, which raises absolute throughput somewhat, but the rule applies identically to every library. The M2 Pro numbers were taken in a virtual machine, so absolute MiB/s may differ from bare metal; within a build, every library ran in the same environment.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 51 | 49 | 0 | 2 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 51 | 51 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 51 | 51 | 0 | 0 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 51 | 44 | 3 | 4 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 51 | 49 | 0 | 2 |
| **Total** | **255** | **244** | **3** | **8** |

Every write test per build follows, in MiB/s, freshly allocated run first and reused run after it. Results marked n/c did not converge. Bool, Double, Int64, String and Uint64 serialize individual values one at a time in a loop. The rest serialize whole documents, and each build's second table holds the two reformatting tests. *Lead* is Jsonifier's throughput divided by the fastest other library's, so a value under 1 is a loss.

### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,223 | 102 | 12.00× |
| Double | 514 | 162 | 3.17× |
| Int64 | 607 | 151 | 4.03× |
| String | 557 | 461 | 1.21× |
| Uint64 | 592 | 138 | 4.30× |
| Apache Builds (minified) | 11,837 | 4,136 | 2.86× |
| Canada (minified) | 1,264 | 850 | 1.49× |
| Apache Builds (prettified) | 13,307 | 4,624 | 2.88× |
| Canada (prettified) | 2,757 | 1,469 | 1.88× |
| CitmCatalog (minified) | 6,422 | 4,219 | 1.52× |
| CitmCatalog (prettified) | 4,146 | 2,023 | 2.05× |
| Discord (minified) | 10,466 | 4,180 | 2.50× |
| Discord (prettified) | 11,800 | 4,040 | 2.92× |
| Github Events (minified) | 11,691 | 5,081 | 2.30× |
| Google Maps Response (minified) | 10,269 | 3,417 | 3.01× |
| Github Events (prettified) | 11,090 | 3,274 | 3.39× |
| Google Maps Response (prettified) | 14,222 | 5,335 | 2.67× |
| Instruments (minified) | 13,043 | 3,971 | 3.28× |
| Instruments (prettified) | 13,953 | 4,382 | 3.18× |
| Marine IK Reverse (minified) | 1,426 | 676 | 2.11× |
| Marine IK Reverse (prettified) | 3,544 | 1,853 | 1.91× |
| Marine IK (minified) | 1,422 | 599 | 2.37× |
| Marine IK (prettified) | 3,447 | 1,296 | 2.66× |
| Random (minified) | 3,893 | 3,025 | 1.29× |
| Random (prettified) | 4,290 | 2,225 | 1.93× |
| Twitter (minified) | 3,878 | 4,798 | 0.81× |
| Twitter (prettified) | 4,327 | 1,749 | 2.47× |
| Apache Builds Small (minified) | 8,631 | 3,632 | 2.38× |
| Canada Small (minified) | 1,635 | 1,151 | 1.42× |
| Apache Builds Small (prettified) | 9,895 | 3,721 | 2.66× |
| Canada Small (prettified) | 4,146 | 2,917 | 1.42× |
| CitmCatalog Small (minified) | 6,688 | 3,101 | 2.16× |
| CitmCatalog Small (prettified) | 8,165 | 4,188 | 1.95× |
| Discord Small (minified) | 9,439 | 3,527 | 2.68× |
| Discord Small (prettified) | 7,794 | 3,669 | 2.12× |
| Github Events Small (minified) | 10,260 | 4,213 | 2.44× |
| Google Maps Response Small (minified) | 9,734 | 3,488 | 2.79× |
| Github Events Small (prettified) | 10,257 | 3,990 | 2.57× |
| Google Maps Response Small (prettified) | 13,097 | 4,627 | 2.83× |
| Instruments Small (minified) | 11,879 | 2,777 | 4.28× |
| Instruments Small (prettified) | 11,311 | 3,513 | 3.22× |
| Marine IK Reverse Small (minified) | 2,316 | 909 | 2.55× |
| Marine IK Reverse Small (prettified) | 6,261 | 3,147 | 1.99× |
| Marine IK Small (minified) | 2,251 | 914 | 2.46× |
| Marine IK Small (prettified) | 6,443 | 3,091 | 2.08× |
| Random Small (minified) | 9,337 | 3,385 | 2.76× |
| Random Small (prettified) | 11,461 | 4,095 | 2.80× |
| Twitter Small (minified) | 9,806 | 4,949 | 1.98× |
| Twitter Small (prettified) | 8,028 | 2,875 | 2.79× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,456 | 1,896 | 8,932 | 1.39× |
| Prettify | 2,319 | 2,805 | 1,473 | 0.83× |

### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,189 | 223 | 9.83× |
| Double | 376 | 302 | 1.25× |
| Int64 | 330 | 307 | 1.08× |
| String | 1,585 | 867 | 1.83× |
| Uint64 | 302 | 268 | 1.13× |
| Apache Builds (minified) | 15,188 | 5,355 | 2.84× |
| Canada (minified) | 1,451 | 950 | 1.53× |
| Apache Builds (prettified) | 16,550 | 5,314 | 3.11× |
| Canada (prettified) | 4,084 | 3,250 | 1.26× |
| CitmCatalog (minified) | 7,165 | 4,972 | 1.44× |
| CitmCatalog (prettified) | 11,704 | 5,187 | 2.26× |
| Discord (minified) | 12,710 | 4,866 | 2.61× |
| Discord (prettified) | 14,998 | 4,290 | 3.50× |
| Github Events (minified) | 15,060 | 5,006 | 3.01× |
| Google Maps Response (minified) | 12,293 | 3,884 | 3.17× |
| Github Events (prettified) | 14,970 | 4,255 | 3.52× |
| Google Maps Response (prettified) | 15,914 | 5,171 | 3.08× |
| Instruments (minified) | 17,041 | 4,617 | 3.69× |
| Instruments (prettified) | 19,113 | 4,878 | 3.92× |
| Marine IK Reverse (minified) | 1,686 | 648 | 2.60× |
| Marine IK Reverse (prettified) | 6,343 | 3,681 | 1.72× |
| Marine IK (minified) | 1,717 | 636 | 2.70× |
| Marine IK (prettified) | 6,416 | 2,912 | 2.20× |
| Random (minified) | 13,289 | 3,540 | 3.75× |
| Random (prettified) | 14,280 | 3,866 | 3.69× |
| Twitter (minified) | 16,383 | 5,978 | 2.74× |
| Twitter (prettified) | 16,335 | 4,334 | 3.77× |
| Apache Builds Small (minified) | 9,961 | 3,372 | 2.95× |
| Canada Small (minified) | 1,548 | 961 | 1.61× |
| Apache Builds Small (prettified) | 10,145 | 3,573 | 2.84× |
| Canada Small (prettified) | 4,296 | 3,613 | 1.19× |
| CitmCatalog Small (minified) | 6,318 | 2,770 | 2.28× |
| CitmCatalog Small (prettified) | 9,306 | 3,367 | 2.76× |
| Discord Small (minified) | 9,938 | 3,073 | 3.23× |
| Discord Small (prettified) | 11,111 | 2,264 | 4.91× |
| Github Events Small (minified) | 9,515 | 3,908 | 2.43× |
| Google Maps Response Small (minified) | 10,914 | 3,615 | 3.02× |
| Github Events Small (prettified) | 10,587 | 3,514 | 3.01× |
| Google Maps Response Small (prettified) | 16,710 | 4,676 | 3.57× |
| Instruments Small (minified) | 11,846 | 2,438 | 4.86× |
| Instruments Small (prettified) | 13,621 | 2,702 | 5.04× |
| Marine IK Reverse Small (minified) | 2,465 | 809 | 3.05× |
| Marine IK Reverse Small (prettified) | 6,763 | 3,599 | 1.88× |
| Marine IK Small (minified) | 2,484 | 815 | 3.05× |
| Marine IK Small (prettified) | 6,604 | 3,559 | 1.86× |
| Random Small (minified) | 12,413 | 3,545 | 3.50× |
| Random Small (prettified) | 14,788 | 3,775 | 3.92× |
| Twitter Small (minified) | 8,699 | 4,604 | 1.89× |
| Twitter Small (prettified) | 8,851 | 3,048 | 2.90× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,739 | 2,600 | 8,494 | 1.50× |
| Prettify | 4,583 | 3,505 | 2,245 | 1.31× |

### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,155 | 198 | 256 | 8.41× |
| Double | 407 | 289 | 399 | 1.02× |
| Int64 | 1,334 | 302 | 356 | 3.75× |
| String | 1,641 | 924 | 1,430 | 1.15× |
| Uint64 | 1,391 | 268 | 313 | 4.44× |
| Apache Builds (minified) | 16,000 | 7,787 | 13,623 | 1.17× |
| Canada (minified) | 1,672 | 1,437 | 1,573 | 1.06× |
| Apache Builds (prettified) | 18,369 | 7,143 | 605 | 2.57× |
| Canada (prettified) | 4,917 | 3,257 | 436 | 1.51× |
| CitmCatalog (minified) | 11,926 | 5,881 | 11,761 | 1.01× |
| CitmCatalog (prettified) | 19,595 | 5,696 | 563 | 3.44× |
| Discord (minified) | 13,458 | 6,219 | 13,059 | 1.03× |
| Discord (prettified) | 18,250 | 6,001 | 523 | 3.04× |
| Github Events (minified) | 13,435 | 6,904 | 11,403 | 1.18× |
| Google Maps Response (minified) | 13,105 | 4,667 | 9,728 | 1.35× |
| Github Events (prettified) | 16,372 | 5,075 | 629 | 3.23× |
| Google Maps Response (prettified) | 20,243 | 6,615 | 533 | 3.06× |
| Instruments (minified) | 18,720 | 5,460 | 16,201 | 1.16× |
| Instruments (prettified) | 25,552 | 5,438 | 458 | 4.70× |
| Marine IK Reverse (minified) | 1,802 | 975 | 1,346 | 1.34× |
| Marine IK Reverse (prettified) | 8,506 | 3,611 | 288 | 2.36× |
| Marine IK (minified) | 1,796 | 963 | 1,332 | 1.35× |
| Marine IK (prettified) | 8,452 | 3,082 | 435 | 2.74× |
| Random (minified) | 14,482 | 4,540 | 11,743 | 1.23× |
| Random (prettified) | 17,520 | 4,846 | 527 | 3.62× |
| Twitter (minified) | 15,883 | 7,378 | 12,815 | 1.24× |
| Twitter (prettified) | 18,951 | 5,208 | 520 | 3.64× |
| Apache Builds Small (minified) | 10,448 | 4,527 | 7,468 | 1.40× |
| Canada Small (minified) | 1,761 | 1,491 | 1,720 | 1.02× |
| Apache Builds Small (prettified) | 13,339 | 4,248 | 516 | 3.14× |
| Canada Small (prettified) | 5,318 | 3,667 | 469 | 1.45× |
| CitmCatalog Small (minified) | 7,465 | 3,462 | 7,302 | 1.02× |
| CitmCatalog Small (prettified) | 15,017 | 3,188 | 491 | 4.71× |
| Discord Small (minified) | 10,528 | 4,153 | 8,131 | 1.29× |
| Discord Small (prettified) | 14,774 | 3,218 | 480 | 4.59× |
| Github Events Small (minified) | 8,500 | 4,925 | 6,636 | 1.28× |
| Google Maps Response Small (minified) | 11,237 | 3,884 | 8,412 | 1.34× |
| Github Events Small (prettified) | 11,331 | 3,604 | 520 | 3.14× |
| Google Maps Response Small (prettified) | 23,198 | 5,914 | 520 | 3.92× |
| Instruments Small (minified) | 13,370 | 3,879 | 10,682 | 1.25× |
| Instruments Small (prettified) | 24,848 | 3,358 | 500 | 7.40× |
| Marine IK Reverse Small (minified) | 2,279 | 1,230 | 1,770 | 1.29× |
| Marine IK Reverse Small (prettified) | 10,136 | 3,538 | 540 | 2.86× |
| Marine IK Small (minified) | 2,435 | 1,225 | 1,845 | 1.32× |
| Marine IK Small (prettified) | 10,192 | 3,539 | 553 | 2.88× |
| Random Small (minified) | 12,719 | 4,356 | 8,490 | 1.50× |
| Random Small (prettified) | 21,959 | 4,391 | 526 | 5.00× |
| Twitter Small (minified) | 8,458 | 5,695 | 7,110 | 1.19× |
| Twitter Small (prettified) | 11,919 | 3,445 | 525 | 3.46× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,894 | 2,450 | 9,496 | 1.36× |
| Prettify | 4,401 | 3,158 | 2,454 | 1.39× |

### macOS / GCC 16.2 (Apple M2 Pro, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,467 | 129 | 221 | 6.63× |
| Double | 324 | 201 | 315 | 1.03× |
| Int64 | 838 | 164 | 258 | 3.24× |
| String | 731 | 524 | 764 | 0.96× |
| Uint64 | 789 | 167 | 237 | 3.33× |
| Apache Builds (minified) | 11,161 | 4,505 | 9,369 | 1.19× |
| Canada (minified) | 1,601 | 1,441 | 1,801 (n/c) | 0.89× |
| Apache Builds (prettified) | 12,148 | 4,251 | 355 | 2.86× |
| Canada (prettified) | 4,889 | 3,361 | 320 (n/c) | 1.45× |
| CitmCatalog (minified) | 8,387 | 1,893 | 8,697 | 0.96× |
| CitmCatalog (prettified) | 16,241 | 3,421 | 315 | 4.75× |
| Discord (minified) | 10,751 | 2,519 | 9,631 | 1.12× |
| Discord (prettified) | 13,862 | 2,186 | 329 | 6.34× |
| Github Events (minified) | 15,153 | 3,685 | 11,227 | 1.35× |
| Google Maps Response (minified) | 8,816 (n/c) | 1,718 | 8,689 | 1.01× |
| Github Events (prettified) | 15,518 | 3,125 | 406 | 4.97× |
| Google Maps Response (prettified) | 14,525 | 2,543 | 290 | 5.71× |
| Instruments (minified) | 10,224 | 1,493 | 7,618 | 1.34× |
| Instruments (prettified) | 16,639 | 2,403 | 301 | 6.93× |
| Marine IK Reverse (minified) | 1,821 | 925 | 1,287 | 1.41× |
| Marine IK Reverse (prettified) | 7,514 | 3,306 | 290 | 2.27× |
| Marine IK (minified) | 1,814 | 912 | 1,308 | 1.39× |
| Marine IK (prettified) | 7,432 | 2,887 | 308 (n/c) | 2.57× |
| Random (minified) | 12,083 | 2,392 | 7,210 | 1.68× |
| Random (prettified) | 15,506 | 2,739 | 356 (n/c) | 5.66× |
| Twitter (minified) | 15,079 | 4,103 | 12,153 | 1.24× |
| Twitter (prettified) | 17,189 | 3,668 | 382 | 4.69× |
| Apache Builds Small (minified) | 8,181 | 2,640 | 6,765 | 1.21× |
| Canada Small (minified) | 1,773 | 1,646 | 2,143 | 0.83× |
| Apache Builds Small (prettified) | 9,245 | 3,610 | 324 | 2.56× |
| Canada Small (prettified) | 5,386 | 2,978 | 280 | 1.81× |
| CitmCatalog Small (minified) | 8,066 | 1,669 | 7,836 | 1.03× |
| CitmCatalog Small (prettified) | 15,182 | 2,439 | 314 | 6.22× |
| Discord Small (minified) | 10,614 (n/c) | 2,498 | 8,575 | 1.24× |
| Discord Small (prettified) | 12,385 | 2,159 | 291 | 5.74× |
| Github Events Small (minified) | 9,798 | 2,912 | 9,314 | 1.05× |
| Google Maps Response Small (minified) | 9,271 | 1,754 | 8,604 | 1.08× |
| Github Events Small (prettified) | 11,675 (n/c) | 2,416 | 396 | 4.83× |
| Google Maps Response Small (prettified) | 17,321 | 2,571 | 307 | 6.74× |
| Instruments Small (minified) | 12,737 | 1,889 | 8,080 | 1.58× |
| Instruments Small (prettified) | 15,723 | 2,401 | 311 | 6.55× |
| Marine IK Reverse Small (minified) | 3,081 | 1,079 | 2,084 | 1.48× |
| Marine IK Reverse Small (prettified) | 10,699 | 2,976 | 293 | 3.60× |
| Marine IK Small (minified) | 2,221 | 1,098 | 1,965 | 1.13× |
| Marine IK Small (prettified) | 11,108 | 2,698 | 326 | 4.12× |
| Random Small (minified) | 12,001 | 1,882 | 7,731 | 1.55× |
| Random Small (prettified) | 15,228 | 2,016 | 305 | 7.55× |
| Twitter Small (minified) | 9,798 | 3,162 | 8,640 | 1.13× |
| Twitter Small (prettified) | 11,935 | 2,935 | 382 | 4.07× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,938 | 1,708 | 6,839 | 1.01× |
| Prettify | 3,152 | 2,193 | 1,405 | 1.44× |

### macOS / Clang 23.1 (Apple M2 Pro, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,841 | 118 | 15.65× |
| Double | 299 | 206 | 1.45× |
| Int64 | 1,166 | 173 | 6.75× |
| String | 664 | 479 | 1.38× |
| Uint64 | 1,057 | 162 | 6.51× |
| Apache Builds (minified) | 9,823 | 3,370 | 2.91× |
| Canada (minified) | 1,416 | 1,541 | 0.92× |
| Apache Builds (prettified) | 10,359 | 3,042 | 3.41× |
| Canada (prettified) | 3,981 | 2,855 | 1.39× |
| CitmCatalog (minified) | 5,691 | 1,758 | 3.24× |
| CitmCatalog (prettified) | 9,890 | 3,531 | 2.80× |
| Discord (minified) | 9,398 | 2,895 | 3.25× |
| Discord (prettified) | 11,056 | 2,436 | 4.54× |
| Github Events (minified) | 13,947 | 3,943 | 3.54× |
| Google Maps Response (minified) | 9,027 | 2,294 | 3.94× |
| Github Events (prettified) | 10,550 | 3,414 | 3.09× |
| Google Maps Response (prettified) | 10,258 | 2,890 | 3.55× |
| Instruments (minified) | 10,125 | 2,026 | 5.00× |
| Instruments (prettified) | 13,711 | 2,796 | 4.90× |
| Marine IK Reverse (minified) | 1,608 | 775 | 2.07× |
| Marine IK Reverse (prettified) | 4,706 | 2,676 | 1.76× |
| Marine IK (minified) | 1,432 | 695 | 2.06× |
| Marine IK (prettified) | 4,573 | 2,383 | 1.92× |
| Random (minified) | 10,865 | 2,576 | 4.22× |
| Random (prettified) | 11,638 | 3,282 | 3.55× |
| Twitter (minified) | 11,455 | 4,525 | 2.53× |
| Twitter (prettified) | 14,146 | 4,192 | 3.37× |
| Apache Builds Small (minified) | 8,154 | 3,086 | 2.64× |
| Canada Small (minified) | 1,841 | 1,541 | 1.19× |
| Apache Builds Small (prettified) | 8,951 | 3,246 | 2.76× |
| Canada Small (prettified) | 5,428 | 2,881 | 1.88× |
| CitmCatalog Small (minified) | 6,543 | 1,968 | 3.33× |
| CitmCatalog Small (prettified) | 10,028 | 2,886 | 3.47× |
| Discord Small (minified) | 10,374 | 2,841 | 3.65× |
| Discord Small (prettified) | 12,346 | 3,050 | 4.05× |
| Github Events Small (minified) | 9,011 | 3,433 | 2.62× |
| Google Maps Response Small (minified) | 8,570 | 2,302 | 3.72× |
| Github Events Small (prettified) | 10,984 | 3,184 | 3.45× |
| Google Maps Response Small (prettified) | 13,094 | 2,898 | 4.52× |
| Instruments Small (minified) | 10,632 | 2,078 | 5.12× |
| Instruments Small (prettified) | 15,174 | 3,202 | 4.74× |
| Marine IK Reverse Small (minified) | 2,810 | 865 | 3.25× |
| Marine IK Reverse Small (prettified) | 6,066 | 3,284 | 1.85× |
| Marine IK Small (minified) | 2,773 | 1,054 | 2.63× |
| Marine IK Small (prettified) | 6,258 | 3,279 | 1.91× |
| Random Small (minified) | 10,161 | 2,754 | 3.69× |
| Random Small (prettified) | 10,585 | 3,152 | 3.36× |
| Twitter Small (minified) | 9,950 | 3,644 | 2.73× |
| Twitter Small (prettified) | 9,930 | 2,760 | 3.60× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,981 | 1,734 | 7,566 | 0.92× |
| Prettify | 3,387 | 2,505 | 1,627 | 1.35× |

### Reused output strings

With the string's capacity kept across iterations, Jsonifier is fastest in 248 of the 255 write tests, ties 3 and loses 4. One loss is minified Canada on macOS / Clang, to Glaze (1,619 vs 1,424 MiB/s, 0.88×). The other three are to the reflection writer on macOS / GCC: minified Canada (2,150 vs 1,640 MiB/s, 0.76×), minified CitmCatalog (8,505 vs 8,460 MiB/s, 0.99×) and minified Canada Small (2,137 vs 1,909 MiB/s, 0.89×). The ties are String (5,595 vs 5,581 MiB/s), Uint64 (2,749 vs 2,568 MiB/s) and minified CitmCatalog Small (8,822 vs 8,576 MiB/s), all on macOS / GCC against the reflection writer.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 51 | 51 | 0 | 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 51 | 51 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 51 | 51 | 0 | 0 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 51 | 45 | 3 | 3 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 51 | 50 | 0 | 1 |
| **Total** | **255** | **248** | **3** | **4** |

#### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,840 | 561 | 3.28× |
| Double | 796 | 424 | 1.88× |
| Int64 | 1,454 | 674 | 2.16× |
| String | 5,010 | 1,647 | 3.04× |
| Uint64 | 1,554 | 640 | 2.43× |
| Apache Builds (minified) | 11,780 | 4,617 | 2.55× |
| Canada (minified) | 1,530 | 1,149 | 1.33× |
| Apache Builds (prettified) | 13,439 | 5,115 | 2.63× |
| Canada (prettified) | 4,173 | 3,145 | 1.33× |
| CitmCatalog (minified) | 6,466 | 4,652 | 1.39× |
| CitmCatalog (prettified) | 10,088 | 7,205 | 1.40× |
| Discord (minified) | 10,998 | 4,644 | 2.37× |
| Discord (prettified) | 12,357 | 4,407 | 2.80× |
| Github Events (minified) | 12,365 | 6,254 | 1.98× |
| Google Maps Response (minified) | 10,537 | 3,930 | 2.68× |
| Github Events (prettified) | 11,519 | 3,662 | 3.15× |
| Google Maps Response (prettified) | 16,134 | 6,277 | 2.57× |
| Instruments (minified) | 13,675 | 4,462 | 3.06× |
| Instruments (prettified) | 14,258 | 5,142 | 2.77× |
| Marine IK Reverse (minified) | 1,753 | 734 | 2.39× |
| Marine IK Reverse (prettified) | 6,188 | 3,335 | 1.86× |
| Marine IK (minified) | 1,765 | 736 | 2.40× |
| Marine IK (prettified) | 6,164 | 3,296 | 1.87× |
| Random (minified) | 10,684 | 3,249 | 3.29× |
| Random (prettified) | 12,761 | 4,444 | 2.87× |
| Twitter (minified) | 14,241 | 5,929 | 2.40× |
| Twitter (prettified) | 13,582 | 3,272 | 4.15× |
| Apache Builds Small (minified) | 11,057 | 4,215 | 2.62× |
| Canada Small (minified) | 1,664 | 1,251 | 1.33× |
| Apache Builds Small (prettified) | 11,590 | 4,436 | 2.61× |
| Canada Small (prettified) | 3,959 | 3,226 | 1.23× |
| CitmCatalog Small (minified) | 6,973 | 4,000 | 1.74× |
| CitmCatalog Small (prettified) | 8,707 | 4,858 | 1.79× |
| Discord Small (minified) | 10,612 | 4,376 | 2.43× |
| Discord Small (prettified) | 9,443 | 3,731 | 2.53× |
| Github Events Small (minified) | 13,612 | 5,576 | 2.44× |
| Google Maps Response Small (minified) | 10,032 | 3,945 | 2.54× |
| Github Events Small (prettified) | 12,573 | 5,037 | 2.50× |
| Google Maps Response Small (prettified) | 15,982 | 6,058 | 2.64× |
| Instruments Small (minified) | 13,392 | 4,532 | 2.95× |
| Instruments Small (prettified) | 12,028 | 4,193 | 2.87× |
| Marine IK Reverse Small (minified) | 2,467 | 955 | 2.58× |
| Marine IK Reverse Small (prettified) | 6,644 | 3,462 | 1.92× |
| Marine IK Small (minified) | 2,461 | 1,009 | 2.44× |
| Marine IK Small (prettified) | 6,749 | 3,635 | 1.86× |
| Random Small (minified) | 12,211 | 3,972 | 3.07× |
| Random Small (prettified) | 13,869 | 5,344 | 2.60× |
| Twitter Small (minified) | 11,484 | 5,748 (n/c) | 2.00× |
| Twitter Small (prettified) | 9,458 | 5,094 | 1.86× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,584 | 1,905 | 9,014 | 1.40× |
| Prettify | 3,728 | 2,783 | 1,468 | 1.34× |

#### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 4,450 | 951 | 4.68× |
| Double | 953 | 702 | 1.36× |
| Int64 | 2,166 | 1,044 | 2.08× |
| String | 5,238 | 2,105 | 2.49× |
| Uint64 | 2,129 | 965 | 2.21× |
| Apache Builds (minified) | 15,723 | 6,005 | 2.62× |
| Canada (minified) | 1,450 | 991 | 1.46× |
| Apache Builds (prettified) | 16,412 | 5,840 | 2.81× |
| Canada (prettified) | 4,080 | 3,918 | 1.04× |
| CitmCatalog (minified) | 7,144 | 5,618 | 1.27× |
| CitmCatalog (prettified) | 11,703 | 6,885 | 1.70× |
| Discord (minified) | 13,307 | 5,361 | 2.48× |
| Discord (prettified) | 15,048 | 4,746 | 3.17× |
| Github Events (minified) | 15,351 | 5,610 | 2.74× |
| Google Maps Response (minified) | 12,887 | 4,318 | 2.98× |
| Github Events (prettified) | 15,414 | 4,989 | 3.09× |
| Google Maps Response (prettified) | 16,689 | 5,574 | 2.99× |
| Instruments (minified) | 17,301 | 4,736 | 3.65× |
| Instruments (prettified) | 18,911 | 5,564 | 3.40× |
| Marine IK Reverse (minified) | 1,697 | 646 | 2.63× |
| Marine IK Reverse (prettified) | 6,317 | 4,063 | 1.55× |
| Marine IK (minified) | 1,728 | 657 | 2.63× |
| Marine IK (prettified) | 6,396 | 4,046 | 1.58× |
| Random (minified) | 13,340 | 3,873 | 3.44× |
| Random (prettified) | 14,115 | 4,445 | 3.18× |
| Twitter (minified) | 16,411 | 7,022 | 2.34× |
| Twitter (prettified) | 16,208 | 5,370 | 3.02× |
| Apache Builds Small (minified) | 11,336 | 3,634 | 3.12× |
| Canada Small (minified) | 1,579 | 982 | 1.61× |
| Apache Builds Small (prettified) | 11,975 | 3,752 | 3.19× |
| Canada Small (prettified) | 4,382 | 3,829 | 1.14× |
| CitmCatalog Small (minified) | 6,906 | 3,292 | 2.10× |
| CitmCatalog Small (prettified) | 10,036 | 3,482 | 2.88× |
| Discord Small (minified) | 11,205 | 3,706 | 3.02× |
| Discord Small (prettified) | 12,070 | 2,857 | 4.22× |
| Github Events Small (minified) | 13,186 | 4,111 | 3.21× |
| Google Maps Response Small (minified) | 11,725 | 3,757 | 3.12× |
| Github Events Small (prettified) | 13,286 | 3,681 | 3.61× |
| Google Maps Response Small (prettified) | 17,630 | 5,248 | 3.36× |
| Instruments Small (minified) | 13,199 | 2,674 | 4.94× |
| Instruments Small (prettified) | 15,069 | 2,929 | 5.15× |
| Marine IK Reverse Small (minified) | 2,511 | 843 | 2.98× |
| Marine IK Reverse Small (prettified) | 6,889 | 4,168 | 1.65× |
| Marine IK Small (minified) | 2,556 | 851 | 3.00× |
| Marine IK Small (prettified) | 6,806 | 3,882 | 1.75× |
| Random Small (minified) | 14,073 | 3,898 | 3.61× |
| Random Small (prettified) | 16,642 | 4,528 | 3.68× |
| Twitter Small (minified) | 10,166 | 4,931 | 2.06× |
| Twitter Small (prettified) | 10,166 | 3,626 | 2.80× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,748 | 2,639 | 8,943 | 1.43× |
| Prettify | 4,577 | 3,497 | 2,229 | 1.31× |

#### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 4,048 | 673 | 3,271 | 1.24× |
| Double | 966 | 703 | 933 | 1.04× |
| Int64 | 2,958 | 1,034 | 2,854 | 1.04× |
| String | 5,393 | 2,778 | 4,384 | 1.23× |
| Uint64 | 3,050 | 956 | 2,964 | 1.03× |
| Apache Builds (minified) | 16,216 | 9,292 | 13,776 | 1.18× |
| Canada (minified) | 1,689 | 1,516 | 1,578 | 1.07× |
| Apache Builds (prettified) | 18,512 | 8,078 | 600 | 2.29× |
| Canada (prettified) | 4,926 | 3,923 | 433 | 1.26× |
| CitmCatalog (minified) | 12,002 | 7,098 | 11,928 | 1.01× |
| CitmCatalog (prettified) | 19,744 | 7,902 | 553 | 2.50× |
| Discord (minified) | 13,986 | 7,184 | 13,398 | 1.04× |
| Discord (prettified) | 18,470 | 7,099 | 515 | 2.60× |
| Github Events (minified) | 13,899 | 8,624 | 11,587 | 1.20× |
| Google Maps Response (minified) | 13,686 | 4,930 | 10,383 | 1.32× |
| Github Events (prettified) | 16,589 | 5,875 | 622 | 2.82× |
| Google Maps Response (prettified) | 21,062 | 7,565 | 533 | 2.78× |
| Instruments (minified) | 18,836 | 6,502 | 15,791 | 1.19× |
| Instruments (prettified) | 25,544 | 6,292 | 455 | 4.06× |
| Marine IK Reverse (minified) | 1,804 | 976 | 1,343 | 1.34× |
| Marine IK Reverse (prettified) | 8,456 | 4,018 | 327 | 2.10× |
| Marine IK (minified) | 1,801 | 1,004 | 1,328 | 1.36× |
| Marine IK (prettified) | 8,370 | 4,088 | 369 | 2.05× |
| Random (minified) | 14,592 | 5,184 | 11,929 | 1.22× |
| Random (prettified) | 17,487 | 5,722 | 527 | 3.06× |
| Twitter (minified) | 15,910 | 9,039 | 12,706 | 1.25× |
| Twitter (prettified) | 19,013 | 6,547 | 519 | 2.90× |
| Apache Builds Small (minified) | 11,591 | 5,259 | 8,252 | 1.40× |
| Canada Small (minified) | 1,800 | 1,678 | 1,769 | 1.02× |
| Apache Builds Small (prettified) | 16,115 | 4,636 | 520 | 3.48× |
| Canada Small (prettified) | 5,471 | 4,045 | 470 | 1.35× |
| CitmCatalog Small (minified) | 8,284 | 4,068 | 7,945 | 1.04× |
| CitmCatalog Small (prettified) | 16,965 | 3,368 | 491 | 5.04× |
| Discord Small (minified) | 11,576 | 4,931 | 8,855 | 1.31× |
| Discord Small (prettified) | 16,589 | 3,960 | 488 | 4.19× |
| Github Events Small (minified) | 10,092 | 5,835 | 7,443 | 1.36× |
| Google Maps Response Small (minified) | 12,166 | 4,187 | 9,113 | 1.33× |
| Github Events Small (prettified) | 13,981 | 4,446 | 514 | 3.14× |
| Google Maps Response Small (prettified) | 27,524 | 7,197 | 513 | 3.82× |
| Instruments Small (minified) | 15,001 | 4,710 | 11,901 | 1.26× |
| Instruments Small (prettified) | 27,091 | 3,798 | 503 | 7.13× |
| Marine IK Reverse Small (minified) | 2,306 | 1,285 | 1,946 | 1.18× |
| Marine IK Reverse Small (prettified) | 10,222 | 3,767 | 536 | 2.71× |
| Marine IK Small (minified) | 2,533 | 1,318 | 1,916 | 1.32× |
| Marine IK Small (prettified) | 10,322 | 3,858 | 546 | 2.68× |
| Random Small (minified) | 14,232 | 4,846 | 9,294 | 1.53× |
| Random Small (prettified) | 25,454 | 5,391 | 525 | 4.72× |
| Twitter Small (minified) | 9,921 | 5,987 | 8,134 | 1.22× |
| Twitter Small (prettified) | 13,460 | 4,048 | 522 | 3.32× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,949 | 2,452 | 9,500 | 1.36× |
| Prettify | 4,382 | 3,171 | 2,460 | 1.38× |

#### macOS / GCC 16.2 (Apple M2 Pro, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 3,715 | 821 | 2,416 | 1.54× |
| Double | 1,051 | 654 | 1,020 | 1.03× |
| Int64 | 2,128 | 882 | 1,944 | 1.09× |
| String | 5,581 | 2,484 | 5,595 | 1.00× |
| Uint64 | 2,568 | 980 | 2,749 | 0.93× |
| Apache Builds (minified) | 10,819 | 5,695 | 9,735 | 1.11× |
| Canada (minified) | 1,640 | 1,813 | 2,150 | 0.76× |
| Apache Builds (prettified) | 12,966 | 4,835 | 316 | 2.68× |
| Canada (prettified) | 4,862 | 3,780 | 306 | 1.29× |
| CitmCatalog (minified) | 8,460 | 2,158 | 8,505 | 0.99× |
| CitmCatalog (prettified) | 17,876 | 3,822 | 284 (n/c) | 4.68× |
| Discord (minified) | 10,895 | 2,909 | 10,413 | 1.05× |
| Discord (prettified) | 14,606 | 2,663 | 282 | 5.49× |
| Github Events (minified) | 15,075 | 4,345 | 12,254 | 1.23× |
| Google Maps Response (minified) | 9,566 | 1,860 | 8,575 | 1.12× |
| Github Events (prettified) | 15,853 | 3,855 | 401 | 4.11× |
| Google Maps Response (prettified) | 18,718 | 2,790 | 273 | 6.71× |
| Instruments (minified) | 10,777 | 2,051 | 9,715 | 1.11× |
| Instruments (prettified) | 17,318 | 2,349 | 316 | 7.37× |
| Marine IK Reverse (minified) | 1,711 | 876 | 1,216 | 1.41× |
| Marine IK Reverse (prettified) | 7,544 | 3,045 | 287 | 2.48× |
| Marine IK (minified) | 1,792 | 934 | 1,322 | 1.36× |
| Marine IK (prettified) | 8,302 | 3,251 | 298 (n/c) | 2.55× |
| Random (minified) | 9,921 | 2,374 | 8,009 | 1.24× |
| Random (prettified) | 17,771 | 2,825 | 353 | 6.29× |
| Twitter (minified) | 15,287 | 4,516 | 10,876 | 1.41× |
| Twitter (prettified) | 16,170 | 3,769 | 381 | 4.29× |
| Apache Builds Small (minified) | 9,369 | 2,659 | 6,387 | 1.47× |
| Canada Small (minified) | 1,909 | 1,986 | 2,137 | 0.89× |
| Apache Builds Small (prettified) | 11,643 | 3,992 | 299 | 2.92× |
| Canada Small (prettified) | 4,721 | 3,523 | 284 | 1.34× |
| CitmCatalog Small (minified) | 8,822 | 2,000 | 8,576 | 1.03× |
| CitmCatalog Small (prettified) | 16,144 | 2,610 | 301 | 6.18× |
| Discord Small (minified) | 11,290 | 2,739 | 8,819 | 1.28× |
| Discord Small (prettified) | 13,763 | 2,458 | 301 | 5.60× |
| Github Events Small (minified) | 13,764 | 3,756 | 11,344 | 1.21× |
| Google Maps Response Small (minified) | 9,950 | 1,997 | 9,072 | 1.10× |
| Github Events Small (prettified) | 11,884 | 2,650 | 363 | 4.48× |
| Google Maps Response Small (prettified) | 18,609 | 2,924 | 280 | 6.36× |
| Instruments Small (minified) | 13,985 | 2,181 | 9,087 | 1.54× |
| Instruments Small (prettified) | 15,643 | 2,085 | 325 | 7.50× |
| Marine IK Reverse Small (minified) | 2,890 | 1,159 | 2,110 | 1.37× |
| Marine IK Reverse Small (prettified) | 11,884 | 3,437 | 266 | 3.46× |
| Marine IK Small (minified) | 2,311 | 1,105 | 1,965 | 1.18× |
| Marine IK Small (prettified) | 12,812 | 3,052 | 254 | 4.20× |
| Random Small (minified) | 11,288 | 2,068 | 8,560 | 1.32× |
| Random Small (prettified) | 14,928 | 2,390 | 303 | 6.25× |
| Twitter Small (minified) | 11,910 | 3,947 | 9,547 | 1.25× |
| Twitter Small (prettified) | 15,313 | 3,639 | 423 | 4.21× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,342 | 1,715 | 6,717 | 1.09× |
| Prettify | 3,055 | 2,385 | 1,640 | 1.28× |

#### macOS / Clang 23.1 (Apple M2 Pro, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,904 | 704 | 4.13× |
| Double | 902 | 655 | 1.38× |
| Int64 | 1,167 | 789 | 1.48× |
| String | 3,216 | 1,924 | 1.67× |
| Uint64 | 1,339 | 746 | 1.79× |
| Apache Builds (minified) | 10,461 | 3,646 | 2.87× |
| Canada (minified) | 1,424 | 1,619 | 0.88× |
| Apache Builds (prettified) | 9,857 | 3,378 | 2.92× |
| Canada (prettified) | 3,816 | 3,264 | 1.17× |
| CitmCatalog (minified) | 5,374 | 1,829 | 2.94× |
| CitmCatalog (prettified) | 10,027 | 3,788 | 2.65× |
| Discord (minified) | 10,625 | 3,001 | 3.54× |
| Discord (prettified) | 11,062 | 2,764 | 4.00× |
| Github Events (minified) | 10,993 | 5,223 | 2.10× |
| Google Maps Response (minified) | 8,630 | 2,129 | 4.05× |
| Github Events (prettified) | 13,173 | 4,588 | 2.87× |
| Google Maps Response (prettified) | 11,174 | 3,681 | 3.04× |
| Instruments (minified) | 10,874 | 2,286 | 4.76× |
| Instruments (prettified) | 14,177 | 3,195 | 4.44× |
| Marine IK Reverse (minified) | 1,491 | 780 | 1.91× |
| Marine IK Reverse (prettified) | 4,508 | 2,625 | 1.72× |
| Marine IK (minified) | 1,353 | 705 | 1.92× |
| Marine IK (prettified) | 4,446 (n/c) | 2,662 | 1.67× |
| Random (minified) | 10,395 | 2,808 | 3.70× |
| Random (prettified) | 13,190 | 3,614 | 3.65× |
| Twitter (minified) | 13,588 | 5,044 | 2.69× |
| Twitter (prettified) | 14,271 | 4,798 | 2.97× |
| Apache Builds Small (minified) | 8,808 | 3,918 | 2.25× |
| Canada Small (minified) | 1,962 | 1,725 | 1.14× |
| Apache Builds Small (prettified) | 10,093 | 3,723 | 2.71× |
| Canada Small (prettified) | 5,381 | 3,904 | 1.38× |
| CitmCatalog Small (minified) | 7,388 | 2,190 | 3.37× |
| CitmCatalog Small (prettified) | 10,521 | 3,267 | 3.22× |
| Discord Small (minified) | 11,456 | 3,825 | 2.99× |
| Discord Small (prettified) | 12,874 | 3,589 | 3.59× |
| Github Events Small (minified) | 12,060 | 4,894 | 2.46× |
| Google Maps Response Small (minified) | 9,047 | 2,613 | 3.46× |
| Github Events Small (prettified) | 13,824 | 4,404 | 3.14× |
| Google Maps Response Small (prettified) | 13,339 | 4,325 | 3.08× |
| Instruments Small (minified) | 12,094 | 2,354 | 5.14× |
| Instruments Small (prettified) | 16,399 | 3,725 | 4.40× |
| Marine IK Reverse Small (minified) | 2,927 | 1,031 | 2.84× |
| Marine IK Reverse Small (prettified) | 6,489 | 3,896 | 1.67× |
| Marine IK Small (minified) | 2,786 | 953 | 2.92× |
| Marine IK Small (prettified) | 6,609 | 3,931 | 1.68× |
| Random Small (minified) | 9,688 | 3,393 | 2.86× |
| Random Small (prettified) | 13,450 | 3,886 | 3.46× |
| Twitter Small (minified) | 11,988 | 4,584 | 2.61× |
| Twitter Small (prettified) | 11,751 | 4,037 | 2.91× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,865 | 1,740 | 7,617 | 1.03× |
| Prettify | 3,348 | 2,520 | 1,636 | 1.33× |

### Losses and ties

The eight freshly allocated losses:

- **Twitter (minified), Windows / MSVC.** Glaze runs 4,798 vs Jsonifier's 3,878 MiB/s (0.81×). Reused, Jsonifier wins by 2.40× (14,241 vs 5,929).
- **Prettify, Windows / MSVC.** Glaze runs 2,805 vs 2,319 MiB/s (0.83×), with simdjson On Demand at 1,473. All three converged. Reused, Jsonifier wins by 1.34× (3,728 vs 2,783).
- **Canada (minified), macOS / Clang.** Glaze runs 1,541 vs 1,416 MiB/s (0.92×). It also wins reused, 1,619 vs 1,424 MiB/s (0.88×).
- **Minify, macOS / Clang.** simdjson On Demand runs 7,566 vs 6,981 MiB/s (0.92×), with Glaze at 1,734. Reused, Jsonifier wins by 1.03× (7,865 vs 7,617).
- **String, macOS / GCC.** The reflection writer runs 764 vs 731 MiB/s (0.96×), with Glaze at 524. Reused, the two tie (5,595 vs 5,581 MiB/s).
- **Canada (minified), macOS / GCC.** The reflection writer runs 1,801 (n/c) vs 1,601 MiB/s (0.89×), with Glaze at 1,441. It also wins reused, 2,150 vs 1,640 MiB/s (0.76×), where Glaze's 1,813 is ahead of Jsonifier as well.
- **CitmCatalog (minified), macOS / GCC.** The reflection writer runs 8,697 vs 8,387 MiB/s (0.96×), with Glaze at 1,893. It also wins reused, 8,505 vs 8,460 MiB/s (0.99×).
- **Canada Small (minified), macOS / GCC.** The reflection writer runs 2,143 vs 1,773 MiB/s (0.83×), with Glaze at 1,646. It also wins reused, 2,137 vs 1,909 MiB/s (0.89×), with Glaze's 1,986 ahead of Jsonifier as well.

The three freshly allocated ties are all on macOS / GCC against the reflection writer: minified Google Maps Response (8,816 n/c vs 8,689 MiB/s, RSEs 1.0% and 1.0%), minified CitmCatalog Small (8,066 vs 7,836 MiB/s, RSEs 2.4% and 1.8%) and minified Github Events Small (9,798 vs 9,314 MiB/s, RSEs 2.9% and 2.8%). Reused, Google Maps Response and Github Events Small become wins and CitmCatalog Small stays tied (8,822 vs 8,576 MiB/s).

One reused non-win has no freshly allocated counterpart: Uint64 on macOS / GCC wins freshly allocated by 3.33× (789 vs 237 MiB/s) and ties the reflection writer reused (2,568 vs 2,749 MiB/s, RSEs 2.2% and 4.7%).

Freshly allocated, the reflection writer takes two full-size documents, minified Canada and CitmCatalog on macOS / GCC, and ties a third there, minified Google Maps Response; reused it takes the same two. Every other full-size document is ahead of it. Freshly allocated, minified documents lead it by up to 1.68× and prettified documents by 11–56×; reused, by up to 1.41× and 11–69×. On the Small documents Jsonifier beats the reflection writer on 41 of the 44 tests freshly allocated, with 2 ties and 1 loss, and on 42 reused, with 1 tie and 1 loss. Minified Canada Small on macOS / GCC loses in both runs, and Linux / GCC wins all 22 Small tests in both runs. Why the reflection writer edges ahead on these has not been profiled.

**Reformatting.** Jsonifier wins Minify on the three x86 builds in both runs, by 1.36–1.50× freshly allocated and 1.36–1.43× reused over simdjson On Demand, the next-fastest library on Minify everywhere. On macOS it wins three of the four: macOS / GCC by 1.01× freshly allocated and 1.09× reused, and macOS / Clang by 1.03× reused, while freshly allocated on macOS / Clang On Demand runs 7,566 vs 6,981 MiB/s (0.92×). It wins Prettify on all five reused, by 1.28–1.38×, and on four of five freshly allocated, by 1.31–1.44×; the exception is Windows / MSVC, where Glaze runs 2,805 vs 2,319 MiB/s (0.83×). Glaze is the next-fastest library on Prettify in every case.

## AVX-512 builds

The results above come from AVX2 and NEON builds. The same 51 write tests also ran on three AVX-512 builds, Linux / Clang, Linux / GCC and Windows / MSVC, on cloud-hosted CI runners with an AMD EPYC 9V45 (Zen 5) processor. As on AVX2, simdjson's reflection writer runs only on the Linux / GCC build.

Freshly allocated, Jsonifier was fastest in 149 of the 153 write tests, tied 1 and lost 3. Two losses are the same two that it loses on the AVX2 Windows / MSVC build: minified Twitter (Glaze 5,046 vs 3,578 MiB/s, 0.71×) and Prettify (Glaze 2,918 vs 2,242 MiB/s, 0.77×, with simdjson On Demand at 1,290). The third is minified CitmCatalog Small on Linux / GCC, to the reflection writer (7,239 vs 6,584 MiB/s, 0.91×), and the tie is minified CitmCatalog on the same build (9,196 vs 9,158 MiB/s). Reused, it was fastest in 151, tied 1 and lost 1, the same two tests on Linux / GCC: CitmCatalog Small lost (8,847 vs 7,364 MiB/s, 0.83×) and CitmCatalog tied (9,239 vs 9,204 MiB/s). Both Glaze losses become wins reused: minified Twitter by 2.39× (12,752 vs 5,331 MiB/s) and Prettify by 1.49× (4,283 vs 2,883). Linux / Clang wins all 51 tests in both runs, and Windows / MSVC all 51 reused. Freshly allocated, prettified full-size documents lead Glaze by 1.40–8.84× and prettified Small documents by 1.46–5.83×; reused, by 1.32–8.27× and 1.34–6.44×. On Linux / GCC, freshly allocated prettified documents lead the reflection writer by 10.78–67.12× full-size and 10.09–49.30× Small. Minify leads Glaze by 10.05× on Linux / Clang, 10.34× on Linux / GCC and 12.80× on Windows / MSVC freshly allocated, and simdjson On Demand, the next-fastest library on Minify, by 1.12×, 1.68× and 1.13×.

### AVX-512 method

These results come from the Json-Performance branch `benchmarking-avx512-main`, with the same commits as above (Jsonifier [b2e57bf](https://github.com/nihilai-collective/jsonifier/commit/b2e57bf) [5], Glaze [283c9664](https://github.com/stephenberry/glaze/commit/283c9664) [6], simdjson [6584ccc9c](https://github.com/simdjson/simdjson/commit/6584ccc9c) [7], BenchmarkSuite [23af44c](https://github.com/nihilai-collective/benchmarksuite/commit/23af44c) [8]), run November 30, 2026. The tests, sampling, ranking and convergence limits (RSE under 5%, mean shift under 2.5%) are the same as for the x86 builds above.

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1020-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Linux / GCC 16.2 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1020-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Windows / MSVC 19.52 | AMD EPYC 9V45 (cloud VM) | Windows 10.0.26100 | AVX-512 | AVX2 / SSE4.1 | icelake |

Glaze uses AVX512BW for UTF-8 validation and structural skipping on these builds, but its string escaper stays on AVX2 and its float writer on SSE4.1. The runners are shared virtual machines, and the CPU and operating-system images differ from the AVX2 builds, so an AVX-512 result here cannot be compared with the matching AVX2 result to isolate the instruction set. Each comparison below is between libraries within one build.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 51 | 49 | 0 | 2 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 51 | 51 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 51 | 49 | 1 | 1 |
| **Total** | **153** | **149** | **1** | **3** |

### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 959 | 91 | 10.50× |
| Double | 478 | 133 | 3.58× |
| Int64 | 605 | 138 | 4.37× |
| String | 525 | 424 | 1.24× |
| Uint64 | 592 | 123 | 4.82× |
| Apache Builds (minified) | 12,226 | 5,224 | 2.34× |
| Canada (minified) | 1,094 | 679 | 1.61× |
| Apache Builds (prettified) | 11,424 | 4,004 | 2.85× |
| Canada (prettified) | 2,274 | 1,105 | 2.06× |
| CitmCatalog (minified) | 5,380 | 2,874 | 1.87× |
| CitmCatalog (prettified) | 3,254 | 1,977 | 1.65× |
| Discord (minified) | 9,828 | 2,747 | 3.58× |
| Discord (prettified) | 10,246 | 2,842 | 3.61× |
| Github Events (minified) | 10,407 | 4,510 | 2.31× |
| Google Maps Response (minified) | 6,504 | 2,417 | 2.69× |
| Github Events (prettified) | 9,126 | 3,982 | 2.29× |
| Google Maps Response (prettified) | 10,715 | 3,722 | 2.88× |
| Instruments (minified) | 12,587 | 2,731 | 4.61× |
| Instruments (prettified) | 12,025 | 3,196 | 3.76× |
| Marine IK Reverse (minified) | 1,083 | 456 | 2.37× |
| Marine IK Reverse (prettified) | 2,894 | 1,287 | 2.25× |
| Marine IK (minified) | 1,141 | 455 (n/c) | 2.51× |
| Marine IK (prettified) | 2,593 | 1,021 | 2.54× |
| Random (minified) | 3,062 | 2,419 | 1.27× |
| Random (prettified) | 3,422 | 1,837 | 1.86× |
| Twitter (minified) | 3,578 | 5,046 | 0.71× |
| Twitter (prettified) | 3,506 | 2,277 | 1.54× |
| Apache Builds Small (minified) | 7,996 | 3,186 | 2.51× |
| Canada Small (minified) | 785 | 779 | 1.01× |
| Apache Builds Small (prettified) | 9,061 | 3,199 | 2.83× |
| Canada Small (prettified) | 3,612 | 2,161 | 1.67× |
| CitmCatalog Small (minified) | 4,729 | 2,096 | 2.26× |
| CitmCatalog Small (prettified) | 5,288 | 3,345 | 1.58× |
| Discord Small (minified) | 7,307 | 2,646 | 2.76× |
| Discord Small (prettified) | 6,817 | 2,519 | 2.71× |
| Github Events Small (minified) | 6,275 | 3,032 | 2.07× |
| Google Maps Response Small (minified) | 6,315 | 2,282 | 2.77× |
| Github Events Small (prettified) | 8,609 | 3,028 | 2.84× |
| Google Maps Response Small (prettified) | 9,788 | 3,162 | 3.10× |
| Instruments Small (minified) | 10,910 | 2,418 | 4.51× |
| Instruments Small (prettified) | 9,402 | 2,927 | 3.21× |
| Marine IK Reverse Small (minified) | 1,913 | 694 | 2.76× |
| Marine IK Reverse Small (prettified) | 5,762 | 2,675 | 2.15× |
| Marine IK Small (minified) | 1,850 | 651 | 2.84× |
| Marine IK Small (prettified) | 5,975 | 2,592 | 2.31× |
| Random Small (minified) | 7,883 | 2,644 | 2.98× |
| Random Small (prettified) | 9,917 | 2,983 | 3.32× |
| Twitter Small (minified) | 6,781 | 3,743 | 1.81× |
| Twitter Small (prettified) | 6,654 | 3,382 | 1.97× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 21,583 | 1,686 | 19,142 | 1.13× |
| Prettify | 2,242 | 2,918 | 1,290 | 0.77× |

### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,075 | 197 | 10.53× |
| Double | 362 | 269 | 1.34× |
| Int64 | 307 | 282 | 1.09× |
| String | 1,658 | 849 | 1.95× |
| Uint64 | 295 | 242 | 1.22× |
| Apache Builds (minified) | 17,542 | 5,150 | 3.41× |
| Canada (minified) | 1,504 | 929 | 1.62× |
| Apache Builds (prettified) | 17,549 | 5,809 | 3.02× |
| Canada (prettified) | 4,431 | 3,172 | 1.40× |
| CitmCatalog (minified) | 6,582 | 3,644 | 1.81× |
| CitmCatalog (prettified) | 12,065 | 4,826 | 2.50× |
| Discord (minified) | 14,327 | 3,620 | 3.96× |
| Discord (prettified) | 16,888 | 3,201 | 5.28× |
| Github Events (minified) | 13,937 | 5,462 | 2.55× |
| Google Maps Response (minified) | 10,763 | 2,959 | 3.64× |
| Github Events (prettified) | 14,524 | 4,811 | 3.02× |
| Google Maps Response (prettified) | 16,897 | 4,956 | 3.41× |
| Instruments (minified) | 15,538 | 3,537 | 4.39× |
| Instruments (prettified) | 19,903 | 3,520 | 5.65× |
| Marine IK Reverse (minified) | 1,676 | 585 | 2.86× |
| Marine IK Reverse (prettified) | 5,649 | 2,916 | 1.94× |
| Marine IK (minified) | 1,680 | 599 | 2.81× |
| Marine IK (prettified) | 5,823 | 2,566 | 2.27× |
| Random (minified) | 12,717 | 2,859 | 4.45× |
| Random (prettified) | 16,604 | 3,481 | 4.77× |
| Twitter (minified) | 15,271 | 5,394 | 2.83× |
| Twitter (prettified) | 15,519 | 4,391 | 3.53× |
| Apache Builds Small (minified) | 9,502 | 3,832 | 2.48× |
| Canada Small (minified) | 1,605 | 979 | 1.64× |
| Apache Builds Small (prettified) | 12,491 | 4,162 | 3.00× |
| Canada Small (prettified) | 4,667 | 3,200 | 1.46× |
| CitmCatalog Small (minified) | 7,146 | 2,801 | 2.55× |
| CitmCatalog Small (prettified) | 9,120 | 3,817 | 2.39× |
| Discord Small (minified) | 11,838 | 3,466 | 3.41× |
| Discord Small (prettified) | 11,685 | 3,163 | 3.69× |
| Github Events Small (minified) | 12,423 | 4,463 | 2.78× |
| Google Maps Response Small (minified) | 10,630 | 2,652 | 4.01× |
| Github Events Small (prettified) | 13,706 | 4,216 | 3.25× |
| Google Maps Response Small (prettified) | 15,539 | 4,899 | 3.17× |
| Instruments Small (minified) | 13,550 | 3,644 | 3.72× |
| Instruments Small (prettified) | 16,355 | 3,510 | 4.66× |
| Marine IK Reverse Small (minified) | 2,446 | 810 | 3.02× |
| Marine IK Reverse Small (prettified) | 7,053 | 3,715 | 1.90× |
| Marine IK Small (minified) | 2,442 | 818 | 2.98× |
| Marine IK Small (prettified) | 6,744 | 3,713 | 1.82× |
| Random Small (minified) | 13,064 | 3,171 | 4.12× |
| Random Small (prettified) | 16,344 | 3,689 | 4.43× |
| Twitter Small (minified) | 10,918 | 4,732 | 2.31× |
| Twitter Small (prettified) | 9,500 | 3,887 | 2.44× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,587 | 2,545 | 22,754 | 1.12× |
| Prettify | 5,384 | 3,702 | 2,417 | 1.45× |

### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,421 | 199 | 260 | 9.30× |
| Double | 373 | 290 | 327 | 1.14× |
| Int64 | 1,677 | 316 | 376 | 4.47× |
| String | 1,737 | 951 | 1,570 | 1.11× |
| Uint64 | 1,659 | 287 | 345 | 4.81× |
| Apache Builds (minified) | 20,429 | 5,786 | 14,095 | 1.45× |
| Canada (minified) | 1,419 | 1,302 | 1,189 | 1.09× |
| Apache Builds (prettified) | 27,750 | 5,921 | 616 | 4.69× |
| Canada (prettified) | 4,303 | 2,933 | 399 | 1.47× |
| CitmCatalog (minified) | 9,196 | 3,505 | 9,158 | 1.00× |
| CitmCatalog (prettified) | 24,205 | 5,075 | 576 | 4.77× |
| Discord (minified) | 15,941 | 5,258 | 13,802 | 1.15× |
| Discord (prettified) | 24,865 | 5,086 | 529 | 4.89× |
| Github Events (minified) | 12,197 | 6,390 | 10,725 | 1.14× |
| Google Maps Response (minified) | 13,750 | 3,858 | 11,178 | 1.23× |
| Github Events (prettified) | 16,978 | 5,207 | 659 | 3.26× |
| Google Maps Response (prettified) | 27,836 | 5,456 | 552 | 5.10× |
| Instruments (minified) | 17,096 | 2,662 | 14,236 | 1.20× |
| Instruments (prettified) | 33,123 | 3,749 | 494 | 8.84× |
| Marine IK Reverse (minified) | 1,705 | 888 | 1,000 | 1.71× |
| Marine IK Reverse (prettified) | 8,402 | 3,121 | 223 | 2.69× |
| Marine IK (minified) | 1,655 | 865 | 1,010 | 1.64× |
| Marine IK (prettified) | 7,945 | 2,769 | 332 (n/c) | 2.87× |
| Random (minified) | 13,360 | 3,255 | 9,197 | 1.45× |
| Random (prettified) | 21,533 | 3,589 | 527 | 6.00× |
| Twitter (minified) | 13,237 | 5,669 | 9,909 | 1.34× |
| Twitter (prettified) | 18,054 | 4,106 | 560 | 4.40× |
| Apache Builds Small (minified) | 11,176 | 4,061 | 9,134 | 1.22× |
| Canada Small (minified) | 1,502 | 1,357 | 1,291 | 1.11× |
| Apache Builds Small (prettified) | 15,225 | 4,404 | 562 | 3.46× |
| Canada Small (prettified) | 4,653 | 3,197 | 461 | 1.46× |
| CitmCatalog Small (minified) | 6,584 | 2,433 | 7,239 | 0.91× |
| CitmCatalog Small (prettified) | 13,315 | 3,902 | 524 | 3.41× |
| Discord Small (minified) | 11,987 | 3,900 | 8,590 | 1.40× |
| Discord Small (prettified) | 15,813 | 4,003 | 512 | 3.95× |
| Github Events Small (minified) | 11,623 | 5,476 | 10,336 | 1.12× |
| Google Maps Response Small (minified) | 12,390 | 3,627 | 10,377 | 1.19× |
| Github Events Small (prettified) | 17,015 | 4,467 | 580 | 3.81× |
| Google Maps Response Small (prettified) | 27,046 | 5,149 | 549 | 5.25× |
| Instruments Small (minified) | 11,526 | 1,968 | 8,435 | 1.37× |
| Instruments Small (prettified) | 18,439 | 3,163 | 487 | 5.83× |
| Marine IK Reverse Small (minified) | 2,454 | 1,036 | 1,417 | 1.73× |
| Marine IK Reverse Small (prettified) | 10,635 | 3,455 | 520 | 3.08× |
| Marine IK Small (minified) | 2,463 | 1,041 | 1,430 | 1.72× |
| Marine IK Small (prettified) | 11,068 | 3,504 | 534 | 3.16× |
| Random Small (minified) | 14,181 | 3,580 | 10,724 | 1.32× |
| Random Small (prettified) | 22,205 | 4,056 | 536 | 5.48× |
| Twitter Small (minified) | 11,389 | 5,090 | 8,708 | 1.31× |
| Twitter Small (prettified) | 16,353 | 3,719 | 588 | 4.40× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,621 | 2,478 | 15,258 | 1.68× |
| Prettify | 5,344 | 3,422 | 2,602 | 1.56× |

### Reused output strings

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 51 | 51 | 0 | 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 51 | 51 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 51 | 49 | 1 | 1 |
| **Total** | **153** | **151** | **1** | **1** |

#### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,630 | 526 | 3.10× |
| Double | 713 | 389 | 1.83× |
| Int64 | 1,303 | 734 | 1.78× |
| String | 3,684 | 1,920 | 1.92× |
| Uint64 | 1,406 | 664 | 2.12× |
| Apache Builds (minified) | 12,361 | 5,873 | 2.10× |
| Canada (minified) | 1,357 | 886 | 1.53× |
| Apache Builds (prettified) | 11,542 | 4,258 | 2.71× |
| Canada (prettified) | 3,410 | 2,259 | 1.51× |
| CitmCatalog (minified) | 5,377 | 3,058 | 1.76× |
| CitmCatalog (prettified) | 9,384 | 5,362 | 1.75× |
| Discord (minified) | 10,419 | 2,967 | 3.51× |
| Discord (prettified) | 10,409 | 3,108 | 3.35× |
| Github Events (minified) | 11,026 | 5,248 | 2.10× |
| Google Maps Response (minified) | 6,996 | 2,855 | 2.45× |
| Github Events (prettified) | 9,563 | 4,524 | 2.11× |
| Google Maps Response (prettified) | 11,209 | 3,993 | 2.81× |
| Instruments (minified) | 13,125 | 2,956 | 4.44× |
| Instruments (prettified) | 12,593 | 3,441 | 3.66× |
| Marine IK Reverse (minified) | 1,409 | 497 (n/c) | 2.83× |
| Marine IK Reverse (prettified) | 5,447 | 2,465 | 2.21× |
| Marine IK (minified) | 1,450 | 539 | 2.69× |
| Marine IK (prettified) | 5,230 | 2,406 | 2.17× |
| Random (minified) | 9,452 | 2,603 | 3.63× |
| Random (prettified) | 11,270 | 3,188 | 3.54× |
| Twitter (minified) | 12,752 | 5,331 | 2.39× |
| Twitter (prettified) | 9,682 | 4,764 | 2.03× |
| Apache Builds Small (minified) | 8,540 | 2,249 | 3.80× |
| Canada Small (minified) | 1,410 | 834 | 1.69× |
| Apache Builds Small (prettified) | 9,663 | 3,601 | 2.68× |
| Canada Small (prettified) | 3,834 | 2,360 | 1.62× |
| CitmCatalog Small (minified) | 5,532 | 2,599 | 2.13× |
| CitmCatalog Small (prettified) | 6,300 | 3,717 | 1.69× |
| Discord Small (minified) | 8,388 | 3,121 | 2.69× |
| Discord Small (prettified) | 7,314 | 2,910 | 2.51× |
| Github Events Small (minified) | 10,307 | 3,824 | 2.70× |
| Google Maps Response Small (minified) | 6,874 | 2,697 | 2.55× |
| Github Events Small (prettified) | 10,582 | 3,804 | 2.78× |
| Google Maps Response Small (prettified) | 10,987 | 3,892 | 2.82× |
| Instruments Small (minified) | 11,769 | 2,830 | 4.16× |
| Instruments Small (prettified) | 10,408 | 3,429 | 3.04× |
| Marine IK Reverse Small (minified) | 2,072 | 740 | 2.80× |
| Marine IK Reverse Small (prettified) | 6,172 | 2,972 | 2.08× |
| Marine IK Small (minified) | 2,016 | 708 | 2.85× |
| Marine IK Small (prettified) | 6,166 | 3,000 | 2.06× |
| Random Small (minified) | 10,207 | 2,955 | 3.45× |
| Random Small (prettified) | 11,993 | 3,584 | 3.35× |
| Twitter Small (minified) | 8,975 | 4,310 | 2.08× |
| Twitter Small (prettified) | 7,071 | 4,267 | 1.66× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 21,902 | 1,657 | 17,636 | 1.24× |
| Prettify | 4,283 | 2,883 | 1,344 | 1.49× |

#### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,251 | 940 | 3.46× |
| Double | 851 | 563 | 1.51× |
| Int64 | 1,770 | 1,099 | 1.61× |
| String | 5,623 | 2,061 | 2.73× |
| Uint64 | 1,806 | 1,014 | 1.78× |
| Apache Builds (minified) | 18,261 | 5,849 | 3.12× |
| Canada (minified) | 1,506 | 973 | 1.55× |
| Apache Builds (prettified) | 17,790 | 6,433 | 2.77× |
| Canada (prettified) | 4,460 | 3,384 | 1.32× |
| CitmCatalog (minified) | 6,538 | 3,995 | 1.64× |
| CitmCatalog (prettified) | 12,124 | 5,747 | 2.11× |
| Discord (minified) | 14,431 | 3,918 | 3.68× |
| Discord (prettified) | 16,839 | 3,414 | 4.93× |
| Github Events (minified) | 14,228 | 6,064 | 2.35× |
| Google Maps Response (minified) | 11,336 | 3,052 | 3.71× |
| Github Events (prettified) | 14,784 | 5,474 | 2.70× |
| Google Maps Response (prettified) | 17,500 | 5,294 | 3.31× |
| Instruments (minified) | 15,784 | 3,774 | 4.18× |
| Instruments (prettified) | 19,851 | 3,800 | 5.22× |
| Marine IK Reverse (minified) | 1,640 | 587 | 2.79× |
| Marine IK Reverse (prettified) | 5,730 | 3,376 | 1.70× |
| Marine IK (minified) | 1,678 | 613 | 2.74× |
| Marine IK (prettified) | 5,601 | 3,450 | 1.62× |
| Random (minified) | 12,700 | 3,119 | 4.07× |
| Random (prettified) | 17,224 | 3,973 | 4.34× |
| Twitter (minified) | 15,254 | 6,019 | 2.53× |
| Twitter (prettified) | 15,341 | 5,069 | 3.03× |
| Apache Builds Small (minified) | 10,660 | 4,009 | 2.66× |
| Canada Small (minified) | 1,640 | 1,005 | 1.63× |
| Apache Builds Small (prettified) | 12,785 | 4,488 | 2.85× |
| Canada Small (prettified) | 4,724 | 3,397 | 1.39× |
| CitmCatalog Small (minified) | 7,654 | 3,084 | 2.48× |
| CitmCatalog Small (prettified) | 10,182 | 4,403 | 2.31× |
| Discord Small (minified) | 13,068 | 3,900 | 3.35× |
| Discord Small (prettified) | 14,154 | 3,363 | 4.21× |
| Github Events Small (minified) | 13,898 | 4,969 | 2.80× |
| Google Maps Response Small (minified) | 11,515 | 2,805 | 4.11× |
| Github Events Small (prettified) | 16,354 | 4,896 | 3.34× |
| Google Maps Response Small (prettified) | 16,769 | 5,463 | 3.07× |
| Instruments Small (minified) | 15,835 | 3,923 | 4.04× |
| Instruments Small (prettified) | 18,335 | 4,104 | 4.47× |
| Marine IK Reverse Small (minified) | 2,520 | 837 | 3.01× |
| Marine IK Reverse Small (prettified) | 6,784 | 4,062 | 1.67× |
| Marine IK Small (minified) | 2,526 | 845 | 2.99× |
| Marine IK Small (prettified) | 6,954 | 3,948 | 1.76× |
| Random Small (minified) | 14,676 | 3,438 | 4.27× |
| Random Small (prettified) | 18,237 | 4,248 | 4.29× |
| Twitter Small (minified) | 13,483 | 5,388 | 2.50× |
| Twitter Small (prettified) | 12,437 | 4,653 | 2.67× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,379 | 2,594 | 22,821 | 1.11× |
| Prettify | 5,632 | 3,599 | 2,377 | 1.56× |

#### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 3,824 | 1,066 | 2,355 | 1.62× |
| Double | 929 | 583 | 748 | 1.24× |
| Int64 | 3,091 | 1,308 | 2,425 | 1.27× |
| String | 5,572 | 2,817 | 4,039 | 1.38× |
| Uint64 | 3,322 | 1,342 | 2,444 | 1.36× |
| Apache Builds (minified) | 20,256 | 6,426 | 13,812 | 1.47× |
| Canada (minified) | 1,395 | 1,352 | 1,184 | 1.03× |
| Apache Builds (prettified) | 27,790 | 6,541 | 617 | 4.25× |
| Canada (prettified) | 4,293 | 3,236 | 422 | 1.33× |
| CitmCatalog (minified) | 9,204 | 3,805 | 9,239 | 1.00× |
| CitmCatalog (prettified) | 25,579 | 5,192 | 580 | 4.93× |
| Discord (minified) | 16,891 | 5,933 | 13,680 | 1.23× |
| Discord (prettified) | 25,493 | 5,631 | 519 | 4.53× |
| Github Events (minified) | 13,235 | 7,198 | 11,250 | 1.18× |
| Google Maps Response (minified) | 14,283 | 4,284 | 11,397 | 1.25× |
| Github Events (prettified) | 16,957 | 5,863 | 656 | 2.89× |
| Google Maps Response (prettified) | 31,016 | 5,999 | 548 | 5.17× |
| Instruments (minified) | 18,283 | 2,669 | 14,552 | 1.26× |
| Instruments (prettified) | 33,328 | 4,030 | 498 | 8.27× |
| Marine IK Reverse (minified) | 1,688 | 896 | 1,019 | 1.66× |
| Marine IK Reverse (prettified) | 8,355 | 3,744 | 208 (n/c) | 2.23× |
| Marine IK (minified) | 1,657 | 875 | 1,019 | 1.63× |
| Marine IK (prettified) | 8,039 | 3,651 | 289 | 2.20× |
| Random (minified) | 13,139 | 3,435 | 9,168 | 1.43× |
| Random (prettified) | 21,769 | 4,117 | 524 | 5.29× |
| Twitter (minified) | 13,272 | 6,596 | 10,204 | 1.30× |
| Twitter (prettified) | 17,708 | 4,889 | 548 | 3.62× |
| Apache Builds Small (minified) | 12,958 | 4,667 | 9,710 | 1.33× |
| Canada Small (minified) | 1,592 | 1,479 | 1,287 | 1.08× |
| Apache Builds Small (prettified) | 16,648 | 4,691 | 536 | 3.55× |
| Canada Small (prettified) | 4,795 | 3,569 | 470 | 1.34× |
| CitmCatalog Small (minified) | 7,364 | 2,577 | 8,847 | 0.83× |
| CitmCatalog Small (prettified) | 15,585 | 3,828 | 534 | 4.07× |
| Discord Small (minified) | 14,495 | 4,371 | 9,325 | 1.55× |
| Discord Small (prettified) | 17,810 | 4,391 | 526 | 4.06× |
| Github Events Small (minified) | 12,878 | 6,430 | 12,115 | 1.06× |
| Google Maps Response Small (minified) | 13,321 | 4,013 | 11,051 | 1.21× |
| Github Events Small (prettified) | 18,918 | 5,174 | 563 | 3.66× |
| Google Maps Response Small (prettified) | 28,768 | 5,963 | 555 | 4.82× |
| Instruments Small (minified) | 13,487 | 2,084 | 8,899 | 1.52× |
| Instruments Small (prettified) | 22,914 | 3,558 | 506 | 6.44× |
| Marine IK Reverse Small (minified) | 2,516 | 1,079 | 1,453 | 1.73× |
| Marine IK Reverse Small (prettified) | 11,354 | 3,905 | 531 | 2.91× |
| Marine IK Small (minified) | 2,503 | 1,057 | 1,451 | 1.73× |
| Marine IK Small (prettified) | 11,210 | 3,845 | 523 | 2.92× |
| Random Small (minified) | 16,280 | 4,062 | 11,539 | 1.41× |
| Random Small (prettified) | 25,935 | 4,635 | 529 | 5.60× |
| Twitter Small (minified) | 13,654 | 5,386 | 10,250 | 1.33× |
| Twitter Small (prettified) | 17,267 | 4,517 | 581 | 3.82× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,890 | 2,506 | 17,213 | 1.50× |
| Prettify | 5,343 | 3,301 | 2,592 | 1.62× |

## Questions from external review

An outside review of a draft raised these concerns, answered against the code as it stands.

### Can an overstore run past the buffer?

No, because every overstore lands inside the string's own size, not past it. `serializeJson` resizes the buffer to the full bound plus 64 bytes before writing, so the write pass works inside memory the string already owns. No write ever reaches capacity or the allocator's edge, and ASan sees only in-bounds writes. The one deliberate out-of-bounds access is a read: the page-safe short-string load reads up to 16 bytes past the source string, and under ASan it runs in a `JSONIFIER_NO_SANITIZE_ADDRESS` helper (see *Strings*).

The bound covers the largest overstore of each writer:

| Writer | Largest write beyond its true length | Covered by |
| --- | --- | --- |
| Bool | 3 bytes (8 written, 5 reserved) | 64-byte tail slack |
| Integer or float | none past the 32 bytes reserved per number | `staticSize` of 32 |
| Key literal over 16 bytes | up to 31 bytes (rounded to a multiple of 32) | 64-byte tail slack |
| Indent run | up to 7 bytes (rounded to 8) | 64-byte tail slack |
| String SIMD block | none (stored only after its escape test passes, and every stored byte is output) | not needed |
| Escape sequence | up to 6 bytes (8 written, at least 2 advanced) | 64-byte tail slack |
| Short string (under 16 bytes) | up to 15 bytes (one 16-byte store) | 64-byte tail slack |

The largest single overstore on any ISA is 31 bytes, under the 64-byte slack. That slack is a fixed constant, not derived from the widest writer, so a future writer with a wider overstore must raise it.

### Does `6n + 2` blow up memory on huge strings?

Yes, the reservation is real. A 100 MB string field asks for about 600 MB before the final shrink, and the string keeps that capacity afterwards unless the caller calls `shrink_to_fit`. How much of it is touched depends on the buffer:

- With `resize_and_overwrite`, nothing is zero-filled. On Linux and macOS, pages that are never written are usually never faulted in, so the cost is mostly address space. On Windows, the allocation still counts against the commit limit.
- Without `resize_and_overwrite`, `resize` zero-fills the whole bound, so every page is touched.

Setting `prescanStrings` in `serialize_options` removes the 6× factor, at the price of one extra pass over every string's bytes during sizing. See *Pre-scanning strings* below. Its throughput cost has not been measured.

### Pre-scanning strings

`prescanStrings` replaces the `6n + 2` string bound with a scan that returns the exact number of bytes the writer will emit for the string, plus 2 for the quotes. The option is off by default and is a compile-time `if constexpr` in the string `get_size_impl`, so the default path is unchanged.

The scan (`string_serializer::escapedSize`) reads 8 bytes at a time and applies the same SWAR flag test the writer's tail path uses (`flagMask`): a word with no `"`, `\` or control byte adds 8 and moves on. A flagged word is summed byte by byte from the size stored in each `escapeTable` entry, the same table the writer uses, where `\b \t \n \f \r " \\` take 2 bytes, other control bytes, NUL included, take 6 (written as `\u00XX`), and everything else takes 1. The tail under 8 bytes is summed the same way, so the count matches the writer's output exactly.

No string writer depends on the `6n + 2` headroom for its overstores: vector stores are all output bytes, and the short-string store and escape store are covered by the 64-byte slack in `serializeJson`, which is unchanged, so the overstore table above holds with an exact string bound. The option only affects strings inside that size pass: numbers, booleans and keys keep their existing bounds, and a lone string passed directly to `serializeJson` keeps its `6n + 2` reservation.

### Is it portable to big-endian targets?

The code has big-endian paths, but none are tested. `packed_blitter`, the bool constants, the digit tables and the SWAR string tail each branch on `std::endian::native` at compile time and use `std::byteswap` where needed. The CI matrix covers only little-endian x86 and ARM, so those branches have never run.

### Why does the String test vary so much across builds?

Freshly allocated, Jsonifier runs String at 557 MiB/s under Windows / MSVC (1.21× Glaze's 461), 1,585 and 1,641 MiB/s on Linux / Clang and Linux / GCC (1.83× and 1.78×), and 731 and 664 MiB/s on macOS / GCC and macOS / Clang (1.40× and 1.38×). With the string reused the spread changes shape: the three x86 builds run 5,010 to 5,393 MiB/s (1.94× to 3.04× Glaze), macOS / GCC runs 5,581 MiB/s (2.25× Glaze, statistically tied with the reflection writer's 5,595), and macOS / Clang is the slowest at 3,216 MiB/s (1.67×).

So much of the freshly allocated gap sits in the allocation and release of the output string, which the reused run removes, and what remains on macOS / Clang is a compiler effect rather than an instruction-set one, since macOS / GCC runs the same NEON code about 1.7 times as fast. That is an inference from the two runs, not a profile. Two features of the general loop are candidates for what remains:

- Each block stops at its first escapable byte, writes that one escape, and reloads from the next byte. A string dense in escapes therefore pays one vector load per escape.
- Finding the first escapable byte needs a byte-mask extraction (`opBitMaskRaw`). x86 has a single instruction for this; NEON has to emulate it.

Neither has been isolated.

### Does simdjson's writer win doubles on GCC?

No, not in this sweep. Jsonifier and the reflection writer write the same 1,997 bytes, so MiB/s and per-call time agree. On macOS / GCC Jsonifier leads it freshly allocated (324 vs 315 MiB/s, 1.03×, 5,879 vs 6,041 ns) and reused (1,051 vs 1,020 MiB/s, 1.03×); on Linux / GCC it leads freshly allocated (407 vs 399 MiB/s, 1.02×, 4,676 vs 4,778 ns) and reused (966 vs 933 MiB/s, 1.04×). Jsonifier beats Glaze on Double on all five builds in both runs.

### What to check on MSVC

The Windows build has landed (table above), but its assembly has not been inspected yet. Three things are worth confirming there:

1. The 10^8 reciprocal uses `_umul128` and stays in registers, with no stack temporary.
2. `resize_and_overwrite` compiles without iterator-debug checks. Release builds default to `_ITERATOR_DEBUG_LEVEL=0`, so this should hold unless the project overrides it.
3. The fixed-size scalar stores stay scalar and are not merged into wider unaligned vector stores that split cache lines.

### Limitations

- **Over-allocation.** Every number reserves 32 bytes and, unless `prescanStrings` is set, every string `6n + 2`, so string-heavy documents can ask for about 6× their output size (see *Does `6n + 2` blow up memory on huge strings?*).
- **Excluded keys are a runtime lookup.** Types with `jsonifierExcludedKeys` do a set lookup per member in both passes.
- **Registration required.** Like the parser, the fast path needs `jsonifier::core<T>`; there is no reflection-free serializer for arbitrary types.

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
