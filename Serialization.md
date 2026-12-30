# Jsonifier Serialization: Design and Performance

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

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

Nearly every copy on the write path has a power-of-2 size fixed at compile time: 2, 4 or 8 bytes. `pow2_memcpy::template impl<size>` takes the size as a template argument and `static_assert`s `std::has_single_bit(size)`, so a copy of any other size will not compile. A `memcpy` of 2, 4 or 8 bytes known at compile time lowers to a single unaligned load and store, with no call, no length branch and no tail loop.

What this does to the generated code:

| Copy | Typical x86-64 | Typical ARM64 |
| --- | --- | --- |
| `std::memcpy`, runtime length | `call memcpy` (or an inline length dispatch with branches and a tail loop) | `bl memcpy` |
| `jsonifierMemcpy`, runtime length up to 256 bytes | at most five compare-and-branch steps on the length (no jump table), then a few overlapping fixed-size copies anchored at both ends, each split into register-width load–store pairs | the same, with `ldr`/`str` or `ldr q`/`str q` pairs |
| `jsonifierMemcpy`, runtime length over 256 bytes | `call memcpy` | `bl memcpy` |
| Compile-time 7 bytes | two overlapping 4-byte moves, or 4 + 2 + 1 | several loads and stores |
| Compile-time 2 / 4 / 8 bytes | one `mov` load, one `mov` store | one `ldrh`/`ldr` and one `strh`/`str` |
| Compile-time 2 / 4 / 8 bytes of constant data | 2 or 4 bytes: one immediate store, no load (`mov dword ptr [rdi], imm32`); 8 bytes: one `movabs` of the constant into a register, then one `mov` store (a single `mov qword ptr [rdi], imm32` only when the value fits a sign-extended 32-bit immediate) | a constant materialized in a register, then one `str` |

- **No call.** A call to `memcpy` clobbers every caller-saved register, so live values have to be spilled and reloaded around it. Without the call, the buffer pointer and the values being written stay in registers across every member write of the object.
- **No length branches.** A runtime `memcpy` has to dispatch on the length before it copies anything. A fixed-size copy has no branch to predict or mispredict.
- **Constants become immediates.** Key headers, `true`/`false` and the empty `{}`/`[]`/`""` literals are compile-time data. Their copies can fold into immediate stores, so writing a member header needs no memory read at all.
- **Runtime lengths stay short.** Copies whose length is only known at run time, such as the runs that Minify and Prettify carry over, go through `jsonifierMemcpy` (`utility.hpp`). Lengths of 4 to 16 bytes take four overlapping 4-byte copies, and 1 to 3 bytes take the first, middle and last byte. Above that, one pair of 16, 32, 64 or 128-byte copies, anchored at the start and at the end, covers everything up to 32, 64, 128 or 256 bytes. The two copies overlap, so there is no loop and no tail. Blocks wider than the vector register are split into register-width moves: a 128-byte block is 4 moves on AVX2, 2 on AVX-512 and 8 on SSE or NEON. Only lengths over 256 bytes reach `std::memcpy`. `jsonifierMemcpyUpTo<maxBytes>` takes a compile-time upper bound and leaves out every size class above it, so a caller whose length is bounded never pays for the cases it cannot hit.
- **The size class is chosen by compares, not a jump table.** `fold_dispatcher` tests the size classes in order, smallest first, so a length is placed in at most five conditional branches, with no `lzcnt` and no indirect jump. The harness we compare copy routines in is [memcpy-decomp](https://github.com/nihilai-collective/memcpy-decomp) [2].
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
| 256 or more | 351 | 0.03% | 1 | 0.00% |
| **Total** | **1,126,943** | | **429,209** | |

Two lengths dominate `jsonifierMemcpy`: exactly 16 bytes (659,358 calls, 58.5%) and exactly 32 bytes (146,188 calls, 13.0%), with a smaller spike at exactly 64 (3,688 calls). That matches the member-header blit, whose length `lengthToCopy` is the key literal rounded up to 16, 32 or 64 bytes. Those calls carry a template-constant length, so they fold to fixed-size vector stores. Of the 1,126,943 calls, 99.69% are 64 bytes or less, and only 351 (0.03%) are 256 bytes or more, the range where `std::memcpy` takes over.

`jsonifierMemcpyUpTo` is narrower still. 95.8% of its 429,209 calls fall in the 8–15 bucket, led by 10 bytes (31.8%) and 9 bytes (22.4%), and every call but one is 31 bytes or less. The one exception was a single 339-byte copy, which took the `std::memcpy` fallback.

That is why the writers round up and overstore instead of copying exact lengths. A 5-byte `false` is one 8-byte store. A 3-digit group is a 4-byte load followed by a 2-byte and a 1-byte store. A 7-byte key literal is one 8-byte store. The pointer then advances by the true length, and the size pass's slack absorbs the extra bytes.

Key literals longer than 8 bytes copy 16 bytes, or a multiple of 32, through `jsonifierMemcpy` rather than `pow2_memcpy::impl`. That is why they appear in the counts above, but `lengthToCopy` is still a compile-time constant, so the force-inlined call folds its length dispatch away. When serializing an object, the copies whose length is known only at runtime are off the common path: the clean runs and escape sequences of a string block that holds an escapable byte (see *Strings*), raw JSON passthrough, and the memset for indents deeper than 8 levels. The Minify and Prettify reformatters are the exception: they copy each run of input between structural characters at its runtime length, through `jsonifierMemcpy`, as their common path.

### Booleans: one subtraction, one store

A `bool` becomes JSON with no branch and no table lookup. Two 64-bit constants are built at compile time, each in the native byte order:

- `falseVInt` holds the bytes `false` packed into one word (435728179558, `0x65736C6166` on little-endian).
- `trueVInt` holds the difference between the `false` word and the `true` word (434025983730), not the `true` word itself.

The writer computes `state = falseVInt - value × trueVInt`. When `value` is 0 the result is the `false` word. When it is 1 the difference cancels and the `true` word is left. One 8-byte store writes it, and the pointer advances by `5 - value`, so `true` moves 4 bytes and `false` moves 5. The extra bytes land in the slack the size pass reserved (5 bytes per bool plus 64 at the end) and are overwritten by whatever comes next.

On the Bool test this writer leads Glaze by 9.80–18.65× freshly allocated on the five AVX2 and NEON builds.

### Strings: picked by length

`string_serializer::impl` sorts every string into one of three length classes before it touches a byte. In all three the escapable bytes are the same: `"`, `\` and anything below 0x20.

1. **Under 16 bytes: one page-safe vector.** If the source does not sit within 16 bytes of the end of a 4 KiB page, `pageSafeShortImpl` loads a full 16-byte vector, masks its escape bits to the string's true length and, when nothing is set, stores all 16 bytes and advances by the length. A short clean key or value is one load, one test and one store, with no branch on its length. Reading past the string's end cannot fault, because the page check guarantees the 16 bytes are mapped; under ASan the load moves into a `JSONIFIER_NO_SANITIZE_ADDRESS` helper so the sanitizer does not flag it. Near a page end the string falls back to two overlapping 4- or 2-byte loads (`smallImpl`) below 8 bytes, or SWAR on 64-bit words (`swarFinish`) from 8 to 15.
2. **16 to 64 bytes: head and tail.** `mediumImpl` loads one vector from the start of the string and one ending at its last byte, tests both and, when both are clean, stores both. The two overlap in the middle, so any length in the range is covered with no loop and no remainder: 16-byte vectors up to 32 bytes, then 32-byte vectors on AVX2, or two 16-byte head-and-tail pairs over 32-byte halves where the widest register is 16 bytes. A string with any escapable byte returns `false` and takes the general path.
3. **Everything else: check first, then store.** The general path walks the widest available SIMD width down to the narrowest, testing each block before storing it. A clean block is stored and advances the full width; a dirty one is split into 16-byte lanes (`escapeLane`), which copy the clean runs at their exact lengths and write each escape from a 256-entry table. The last partial block is one 16-byte load ending at the string's last byte (`overlappedFinish`), with its escape mask shifted down to the bytes not yet written, and clean bytes are copied at their exact length.

### Integers: 4 digits per store, split at 10^8

Integers go through `to_chars` in `i_to_str.hpp`, which has one specialization per width (8, 16, 32 and 64-bit unsigned) plus one for every signed type.

1. **Sign.** A signed value stores `'-'` unconditionally and advances the pointer by one only when the value is negative, then takes its magnitude in the unsigned type of the same width (`0 - v` when negative), so `INT64_MIN` works too. The magnitude goes to the unsigned writer of that width.
2. **Below 10^8.** `writeBelow1e8` covers every value under 100,000,000 with at most two compares. Below 1,000 it copies 4 bytes from a 1,000-entry table whose entries carry their own digit count in the top byte, and advances by that count. Below 10,000 it copies 4 bytes from the 10,000-entry four-digit table, starting past the leading zeros. Otherwise it splits the value into two 4-digit halves, writes the high half the same way and the low half as a full 4-byte group.
3. **10^8 and above.** A 64-bit value splits once at 10^8 into a high part and an 8-digit low part, and splits the high part again when it is itself 10^8 or more, so a 20-digit value is a 1-to-4-digit head plus two 8-digit blocks. Every 8-digit block is two 4-byte stores from the four-digit table.

The 32-bit writer is separate: a tree of compares finds the digit count, and each count from 1 to 10 has its own specialization.

Inside an 8-digit block the split at 10^4 is a multiply by 109951163 and a shift right by 40. The 10^8 splits are plain divisions by a constant, which the compiler lowers to a multiply by a reciprocal.

So a 20-digit `uint64_t` is two 10^8 splits, one 10^4 split per 8-digit block and five 4-byte stores, with no loop and no per-digit work. Each table copy writes a full 2 or 4 bytes while the pointer advances only past the digits that count, so a short head can write a few bytes beyond its digits; the next store overwrites them, and the 32 bytes the size estimate reserves per number cover the last one.

**Arrays of integers: a profiled width.** A vector of 8 or more integers is written by one `array_value_writer` for the whole array. It starts in the one-or-two-digit class, so each element costs one compare against 100 and one 2-byte table copy. The first element that does not fit calls `profile` once, which moves the writer to the class that value needs: up to four digits, up to eight, or any width. Any later element above the chosen class goes through the general writer. Shorter vectors write each element directly.

With the string reused, Jsonifier leads the fastest other library on all five AVX2 and NEON builds, by 1.52× to 2.37× on Int64 and by 1.47× to 2.63× on Uint64.

### Floats

Single floats and doubles go through `jsonifier::internal::to_chars` in `d_to_str.hpp`, which tries two cheap cases before the general one. A whole number below 10^8 is written by the integer writer followed by `.0`. Outside macOS, a magnitude from 10^-3 up to 10^6 that has at most seven decimals, checked by scaling by 10^7, rounding and dividing back, is written as a fixed-point number. Everything else goes to a shortest-round-trip formatter derived from zmij.

**Arrays of doubles: a profiled decimal count.** A vector of 8 or more doubles is written by one `array_value_writer` for the whole array. It starts by assuming whole numbers: a value below 10^15 that equals its own integer conversion is written as that integer through `to_chars<uint64_t>` followed by `.0`. The first value that does not fit calls `profile` once, which scales it by 10^9, checks that dividing back reproduces the value exactly, and strips trailing zero digits to find how many decimals the array uses. From then on, a value with magnitude from 10^-4 up to a bound that keeps the scaled value below 2^50 is scaled by that power of ten, rounded, and accepted when dividing back gives the same double and its last decimal is not zero. The whole part goes through the integer writer, then the fraction plus 10^d, so its leading zeros come for free, and the `1` that addition put in front is overwritten with the decimal point. Anything else, and every value after a failed profile, goes to the single-value writer above.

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

Jsonifier was fastest in 258 of the 275 write tests on five AVX2 and NEON builds, tied 9 and lost 8. With the output string reused across iterations it was fastest in 261 of 275, tied 6 and lost 8. Each build runs 55 write tests: five single-value tests, twelve corpus documents in minified and prettified form, the same twelve documents as "Small" cut-down copies (at most 5 KiB minified) in both forms, and the Minify and Prettify reformatting tests. Linux / Clang and Linux / GCC win all 55 in both runs. Windows / MSVC loses one test in each run. The rest are on macOS, mostly minified documents on macOS / GCC against simdjson's reflection writer, which exists only on GCC. Prettified documents are where the lead is widest: freshly allocated, full-size documents lead Glaze by 1.02–7.57× across the five builds and the reflection writer by 9–67× on the two GCC builds, and Small documents lead them by 1.29–11.60× and 10–60×. Six AVX-512 builds, three on AMD and three on Intel, are reported separately in *AVX-512 builds* below: there Jsonifier was fastest in 321 of 330 write tests freshly allocated and 323 of 330 reused.

These results come from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [4] sweep of December 26 and 27, 2026, with Jsonifier [0dbf0aa](https://github.com/nihilai-collective/jsonifier/commit/0dbf0aa) [5], Glaze [ee58258b](https://github.com/stephenberry/glaze/commit/ee58258b) [6] and simdjson [75070390e](https://github.com/simdjson/simdjson/commit/75070390e) [7] on every build. The BenchmarkSuite [8] commit is [e9bab72](https://github.com/nihilai-collective/benchmarksuite/commit/e9bab72) on Linux and macOS / Clang, and [0f2e7b7](https://github.com/nihilai-collective/benchmarksuite/commit/0f2e7b7) on Windows and macOS / GCC. Sampling and tie rules match those in [*Two Stages, On Demand*](https://github.com/nihilai-collective/jsonifier/blob/main/Two-Stages.md) [3]. `simdjson (reflection)` is simdjson 5's C++26 `to_json`. It only runs on GCC, which has P2996 reflection. Its writer has no single-pass pretty mode, so its prettified results are a small fraction of its minified throughput. The Minify and Prettify tests reformat existing JSON text instead of serializing objects; they compare Jsonifier against Glaze and simdjson On Demand and are counted with the rest.

### Method

**Hardware and builds.**

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | Intel Core i9-14900KF | Linux 7.0.0-56 | AVX2 | AVX2 / SSE4.1 | haswell |
| Linux / GCC 16.2 | Intel Core i9-14900KF | Linux 7.0.0-56 | AVX2 | AVX2 / SSE4.1 | haswell |
| macOS / Clang 23.1 | Apple M1 (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| macOS / GCC 16.2 | Apple M1 (virtual) | macOS 25.6.0 | NEON | NEON / NEON | arm64 |
| Windows / MSVC 19.52 | Intel Core i9-14900KF | Windows 10.0.26300 | AVX2 | AVX2 / SSE4.1 | haswell |

Each library picks its own instruction set at build or run time; the table lists what produced these results. Glaze reports a backend per subsystem, so its string escaper and float writer can differ within one build.

**What is timed.** Every test runs twice. In the freshly allocated run, each iteration constructs a new output string, serializes into it, and destroys it, all inside the timed region, so allocation and deallocation are part of every measurement. In the reused run, labelled "(Reused)" in the sweep, the string is created once and held across iterations; it is cleared, keeping its capacity, outside the timed region before each iteration, so only the serialize work is measured. Both runs are tabulated below, freshly allocated first. The "Small" documents are cut-down copies of each corpus document, at most 5 KiB minified, and measure per-call overhead more than steady-state throughput. CPU caches are cleared before iterations. All libraries serialize the same test data.

**Throughput.** MiB/s counts output bytes: each iteration is credited with the size of the JSON string that library produced, and throughput is total bytes over total time in the kept epoch window. MB here means 2²⁰ bytes. Output sizes can differ slightly between libraries for the same data, because each formats floats in its own way; on the Double test, for example, Glaze writes 1,798 bytes, while Jsonifier and simdjson's reflection writer write 1,997 each. Each library is credited with its own output size. Ratios are computed from unrounded throughput, so one recomputed from the rounded values shown can differ in the last digit.

**Sampling.**

1. Iterations start at 100 and double each epoch (100, 200, 400, …) up to 100,000.
2. Each epoch runs all its iterations and evaluates a trailing window of max(iterations / 10, 30) samples, capped at 100,000.
3. Sampling never stops early: epochs continue until 5 seconds have elapsed or the iteration cap is reached.
4. Every epoch after the first is scored by its relative standard error plus its epoch-over-epoch mean shift, and the lowest-scoring epoch is kept as the result.

**Convergence.** A kept epoch counts as converged only if its RSE is under 5% and its mean shift under 2.5%. Non-converged results are included in the rankings and in the win, tie and loss counts. Each one is marked n/c in the tables below, and a test with a non-converged result should be read with reduced statistical confidence.


**Ranking.** Libraries are ordered by throughput. Variance is Bessel-corrected, and two neighbouring libraries tie when Welch's t-test (two-sided, p < 0.05) on their per-call times cannot separate their kept epochs. Jsonifier is counted as a win when it ranks first and no other library is statistically tied with it, as a tie when it is statistically tied with another library at its rank, and as a loss when another library ranks above it and none is tied with it. Every tie in this sweep is at the top. Because the verdict is a significance test and not a ratio threshold, a lead of a few percent with tight samples is decisive: on Linux / GCC, Prettify reused (3,767 vs Glaze's 3,613 MiB/s) is a win of 1.04×, while on macOS / GCC an 8% lead with RSEs of 2.0% and 5.6% is a tie (see *Losses and ties*). Because the order follows MiB/s, which credits each library its own output size, a library that is faster per call can still rank below one that writes more bytes. No single-value verdict in this sweep turns on that: on Double and Int64, Jsonifier and the reflection writer write the same bytes, so the MiB/s order is also the per-call order.

**Caveats.** Keeping the quietest epoch favours each library's least-disturbed stretch, which raises absolute throughput somewhat, but the rule applies identically to every library. The M1 numbers were taken in a virtual machine, so absolute MiB/s may differ from bare metal; within a build, every library ran in the same environment.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 42 | 7 | 6 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 52 | 2 | 1 |
| **Total** | **275** | **258** | **9** | **8** |

Every write test per build follows, in MiB/s, freshly allocated run first and reused run after it. Results marked n/c did not converge. Bool, Double, Int64, String and Uint64 serialize individual values one at a time in a loop. The rest serialize whole documents, and each build's second table holds the two reformatting tests. *Lead* is Jsonifier's throughput divided by the fastest other library's, so a value under 1 is a loss.

### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 969 | 99 | 9.80× |
| Double | 587 | 160 | 3.67× |
| Int64 | 605 | 147 | 4.10× |
| String | 980 | 428 | 2.29× |
| Uint64 | 594 | 135 | 4.42× |
| Apache Builds (minified) | 12,529 | 4,049 | 3.09× |
| Apache Builds (prettified) | 11,518 | 4,647 | 2.48× |
| Canada (minified) | 1,248 | 858 | 1.45× |
| Canada (prettified) | 2,674 | 1,441 | 1.86× |
| CitmCatalog (minified) | 9,612 | 4,213 | 2.28× |
| CitmCatalog (prettified) | 4,057 | 1,940 | 2.09× |
| Discord (minified) | 11,073 | 4,255 | 2.60× |
| Discord (prettified) | 10,923 | 4,122 | 2.65× |
| Github Events (minified) | 11,615 | 5,505 | 2.11× |
| Github Events (prettified) | 9,907 | 3,245 | 3.05× |
| Google Maps Response (minified) | 9,590 | 3,480 | 2.76× |
| Google Maps Response (prettified) | 12,826 | 5,232 | 2.45× |
| Instruments (minified) | 13,838 | 4,175 | 3.31× |
| Instruments (prettified) | 13,349 | 3,938 | 3.39× |
| Marine IK (minified) | 1,497 | 578 | 2.59× |
| Marine IK (prettified) | 3,503 | 1,276 | 2.75× |
| Mesh (minified) | 1,451 | 872 | 1.66× |
| Mesh (prettified) | 2,086 | 1,405 | 1.49× |
| Semantic Scholar (minified) | 3,923 | 1,545 | 2.54× |
| Semantic Scholar (prettified) | 2,400 | 1,620 | 1.48× |
| Twitter (minified) | 14,915 | 5,068 | 2.94× |
| Twitter (prettified) | 7,243 | 1,805 | 4.01× |
| Update Center (minified) | 3,492 | 1,757 | 1.99× |
| Update Center (prettified) | 3,707 | 2,041 | 1.82× |
| Apache Builds Small (minified) | 9,654 | 3,661 | 2.64× |
| Apache Builds Small (prettified) | 9,563 | 3,958 | 2.42× |
| Canada Small (minified) | 1,698 | 1,158 | 1.47× |
| Canada Small (prettified) | 4,445 | 2,925 | 1.52× |
| CitmCatalog Small (minified) | 8,179 | 3,366 | 2.43× |
| CitmCatalog Small (prettified) | 7,846 | 4,256 | 1.84× |
| Discord Small (minified) | 9,666 | 3,911 | 2.47× |
| Discord Small (prettified) | 7,487 | 2,528 | 2.96× |
| Github Events Small (minified) | 9,715 | 4,389 | 2.21× |
| Github Events Small (prettified) | 9,054 | 4,025 | 2.25× |
| Google Maps Response Small (minified) | 9,804 | 3,547 | 2.76× |
| Google Maps Response Small (prettified) | 11,899 | 4,815 | 2.47× |
| Instruments Small (minified) | 12,746 | 3,399 (n/c) | 3.75× |
| Instruments Small (prettified) | 10,720 | 2,599 | 4.13× |
| Marine IK Small (minified) | 2,460 | 943 | 2.61× |
| Marine IK Small (prettified) | 7,433 | 3,124 | 2.38× |
| Mesh Small (minified) | 1,570 | 960 | 1.64× |
| Mesh Small (prettified) | 2,652 | 1,673 | 1.58× |
| Semantic Scholar Small (minified) | 12,829 | 5,033 | 2.55× |
| Semantic Scholar Small (prettified) | 8,748 | 4,960 | 1.76× |
| Twitter Small (minified) | 10,426 | 4,966 | 2.10× |
| Twitter Small (prettified) | 7,363 | 3,018 | 2.44× |
| Update Center Small (minified) | 11,506 | 5,535 | 2.08× |
| Update Center Small (prettified) | 9,976 | 5,262 | 1.90× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,494 | 1,838 | 10,763 | 1.16× |
| Prettify | 2,457 | 2,744 | 1,516 | 0.90× |

### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,055 | 212 | 14.42× |
| Double | 424 | 325 | 1.30× |
| Int64 | 1,201 | 308 | 3.90× |
| String | 3,233 | 830 | 3.90× |
| Uint64 | 1,223 | 283 | 4.32× |
| Apache Builds (minified) | 18,723 | 5,455 | 3.43× |
| Apache Builds (prettified) | 18,979 | 5,439 | 3.49× |
| Canada (minified) | 1,720 | 980 | 1.76× |
| Canada (prettified) | 4,539 | 3,185 | 1.42× |
| CitmCatalog (minified) | 10,056 | 5,102 | 1.97× |
| CitmCatalog (prettified) | 12,936 | 5,304 | 2.44× |
| Discord (minified) | 15,184 | 5,081 | 2.99× |
| Discord (prettified) | 16,428 | 4,169 | 3.94× |
| Github Events (minified) | 16,713 | 4,873 | 3.43× |
| Github Events (prettified) | 16,295 | 4,528 | 3.60× |
| Google Maps Response (minified) | 12,274 | 3,858 | 3.18× |
| Google Maps Response (prettified) | 15,725 | 5,264 | 2.99× |
| Instruments (minified) | 16,552 | 4,484 | 3.69× |
| Instruments (prettified) | 18,479 | 5,003 | 3.69× |
| Marine IK (minified) | 1,976 | 626 | 3.16× |
| Marine IK (prettified) | 7,287 | 3,044 | 2.39× |
| Mesh (minified) | 1,947 | 940 | 2.07× |
| Mesh (prettified) | 3,275 | 1,700 | 1.93× |
| Semantic Scholar (minified) | 11,573 | 3,735 | 3.10× |
| Semantic Scholar (prettified) | 4,920 | 3,840 | 1.28× |
| Twitter (minified) | 20,025 | 6,078 | 3.29× |
| Twitter (prettified) | 10,110 | 4,555 | 2.22× |
| Update Center (minified) | 14,514 | 3,149 | 4.61× |
| Update Center (prettified) | 4,293 | 3,330 | 1.29× |
| Apache Builds Small (minified) | 9,416 | 3,228 | 2.92× |
| Apache Builds Small (prettified) | 8,751 | 3,597 | 2.43× |
| Canada Small (minified) | 1,836 | 985 | 1.86× |
| Canada Small (prettified) | 4,644 | 3,422 | 1.36× |
| CitmCatalog Small (minified) | 7,316 | 2,778 | 2.63× |
| CitmCatalog Small (prettified) | 10,397 | 3,715 | 2.80× |
| Discord Small (minified) | 11,042 | 3,206 | 3.44× |
| Discord Small (prettified) | 10,053 | 2,590 | 3.88× |
| Github Events Small (minified) | 9,789 | 3,291 | 2.97× |
| Github Events Small (prettified) | 10,882 | 3,404 | 3.20× |
| Google Maps Response Small (minified) | 10,498 | 3,404 | 3.08× |
| Google Maps Response Small (prettified) | 17,240 | 4,458 | 3.87× |
| Instruments Small (minified) | 12,388 | 2,558 | 4.84× |
| Instruments Small (prettified) | 13,015 | 2,630 | 4.95× |
| Marine IK Small (minified) | 2,492 | 768 | 3.24× |
| Marine IK Small (prettified) | 8,200 | 3,465 | 2.37× |
| Mesh Small (minified) | 1,825 | 829 | 2.20× |
| Mesh Small (prettified) | 2,554 | 1,479 | 1.73× |
| Semantic Scholar Small (minified) | 9,305 | 4,690 | 1.98× |
| Semantic Scholar Small (prettified) | 11,970 | 3,856 | 3.10× |
| Twitter Small (minified) | 8,786 | 4,081 | 2.15× |
| Twitter Small (prettified) | 9,832 | 3,285 | 2.99× |
| Update Center Small (minified) | 14,695 | 5,319 | 2.76× |
| Update Center Small (prettified) | 14,231 | 4,397 | 3.24× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,940 | 2,646 | 11,021 | 1.17× |
| Prettify | 4,328 | 3,564 | 2,504 | 1.21× |

### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,793 | 232 | 228 | 12.02× |
| Double | 442 | 313 | 386 | 1.14× |
| Int64 | 1,445 | 309 | 326 | 4.43× |
| String | 2,960 | 972 | 1,295 | 2.29× |
| Uint64 | 1,503 | 284 | 274 | 5.28× |
| Apache Builds (minified) | 21,957 | 7,806 | 16,678 | 1.32× |
| Apache Builds (prettified) | 22,271 | 7,188 | 643 | 3.10× |
| Canada (minified) | 1,815 | 1,476 | 1,636 | 1.11× |
| Canada (prettified) | 4,658 | 3,374 | 449 | 1.38× |
| CitmCatalog (minified) | 12,507 | 5,900 | 12,149 | 1.03× |
| CitmCatalog (prettified) | 15,333 | 5,673 | 590 | 2.70× |
| Discord (minified) | 15,442 | 6,042 | 13,391 | 1.15× |
| Discord (prettified) | 17,390 | 6,121 | 552 | 2.84× |
| Github Events (minified) | 15,260 | 7,362 | 13,292 | 1.15× |
| Github Events (prettified) | 15,058 | 5,256 | 679 | 2.86× |
| Google Maps Response (minified) | 14,426 | 4,638 | 11,513 | 1.25× |
| Google Maps Response (prettified) | 17,622 | 6,731 | 539 | 2.62× |
| Instruments (minified) | 17,980 | 5,844 | 17,923 | 1.00× |
| Instruments (prettified) | 19,963 | 5,654 | 476 | 3.53× |
| Marine IK (minified) | 2,086 | 969 | 1,393 | 1.50× |
| Marine IK (prettified) | 7,783 | 3,092 | 433 | 2.52× |
| Mesh (minified) | 1,988 | 1,505 | 1,923 | 1.03× |
| Mesh (prettified) | 3,348 | 2,402 | 354 | 1.39× |
| Semantic Scholar (minified) | 11,394 | 4,297 | 3,111 | 2.65× |
| Semantic Scholar (prettified) | 5,335 | 3,970 | 334 | 1.34× |
| Twitter (minified) | 19,679 | 7,607 | 13,750 | 1.43× |
| Twitter (prettified) | 10,857 | 4,980 | 545 | 2.18× |
| Update Center (minified) | 15,402 | 3,358 | 9,878 | 1.56× |
| Update Center (prettified) | 4,543 | 3,687 | 479 | 1.23× |
| Apache Builds Small (minified) | 11,619 | 4,427 | 8,145 | 1.43× |
| Apache Builds Small (prettified) | 8,452 | 3,923 | 547 | 2.15× |
| Canada Small (minified) | 1,978 | 1,540 | 1,767 | 1.12× |
| Canada Small (prettified) | 4,623 | 3,589 | 454 | 1.29× |
| CitmCatalog Small (minified) | 8,739 | 3,268 | 7,772 | 1.12× |
| CitmCatalog Small (prettified) | 11,308 | 3,222 | 506 | 3.51× |
| Discord Small (minified) | 8,114 | 3,632 | 7,024 | 1.16× |
| Discord Small (prettified) | 11,909 | 2,933 | 504 | 4.06× |
| Github Events Small (minified) | 10,136 | 5,132 | 7,403 | 1.37× |
| Github Events Small (prettified) | 10,483 | 3,573 | 537 | 2.93× |
| Google Maps Response Small (minified) | 11,897 | 3,836 | 10,243 | 1.16× |
| Google Maps Response Small (prettified) | 17,266 | 5,425 | 520 | 3.18× |
| Instruments Small (minified) | 15,105 | 3,661 | 12,047 | 1.25× |
| Instruments Small (prettified) | 13,934 | 3,337 | 502 | 4.18× |
| Marine IK Small (minified) | 2,823 | 1,207 | 1,811 | 1.56× |
| Marine IK Small (prettified) | 8,598 | 3,409 | 520 | 2.52× |
| Mesh Small (minified) | 1,845 | 1,258 | 1,647 | 1.12× |
| Mesh Small (prettified) | 3,178 | 1,710 | 302 | 1.86× |
| Semantic Scholar Small (minified) | 13,549 | 5,169 | 10,951 | 1.24× |
| Semantic Scholar Small (prettified) | 11,097 | 4,518 | 546 | 2.46× |
| Twitter Small (minified) | 8,996 | 5,712 | 7,290 | 1.23× |
| Twitter Small (prettified) | 9,916 | 3,529 | 553 | 2.81× |
| Update Center Small (minified) | 16,297 | 6,016 | 13,974 | 1.17× |
| Update Center Small (prettified) | 15,773 | 5,379 | 708 | 2.93× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,917 | 2,598 | 11,013 | 1.17× |
| Prettify | 3,803 | 3,573 | 2,679 | 1.06× |

### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,534 (n/c) | 107 | 171 (n/c) | 8.98× |
| Double | 328 | 168 (n/c) | 253 | 1.30× |
| Int64 | 849 | 134 | 234 | 3.63× |
| String | 1,230 | 502 | 664 | 1.85× |
| Uint64 | 862 | 147 | 218 | 3.95× |
| Apache Builds (minified) | 13,954 | 4,018 | 10,181 | 1.37× |
| Apache Builds (prettified) | 12,332 | 3,029 | 277 | 4.07× |
| Canada (minified) | 1,464 | 1,263 | 1,603 | 0.91× |
| Canada (prettified) | 3,485 | 2,462 | 262 (n/c) | 1.42× |
| CitmCatalog (minified) | 7,671 | 1,570 | 7,466 | 1.03× |
| CitmCatalog (prettified) | 11,560 | 3,061 | 250 | 3.78× |
| Discord (minified) | 11,498 | 1,917 (n/c) | 8,484 | 1.36× |
| Discord (prettified) | 11,660 (n/c) | 1,646 (n/c) | 205 (n/c) | 7.08× |
| Github Events (minified) | 12,090 | 3,627 | 9,452 (n/c) | 1.28× |
| Github Events (prettified) | 6,412 (n/c) | 2,711 | 305 | 2.37× |
| Google Maps Response (minified) | 10,145 | 1,318 | 9,288 | 1.09× |
| Google Maps Response (prettified) | 12,800 | 3,786 (n/c) | 285 | 3.38× |
| Instruments (minified) | 12,444 | 1,408 | 12,507 | 0.99× |
| Instruments (prettified) | 15,473 | 2,044 | 230 (n/c) | 7.57× |
| Marine IK (minified) | 1,399 | 738 | 1,166 | 1.20× |
| Marine IK (prettified) | 4,436 | 2,277 (n/c) | 196 (n/c) | 1.95× |
| Mesh (minified) | 1,370 | 866 | 1,684 | 0.81× |
| Mesh (prettified) | 2,558 | 1,226 | 210 | 2.09× |
| Semantic Scholar (minified) | 4,201 | 2,573 | 4,671 (n/c) | 0.90× |
| Semantic Scholar (prettified) | 3,052 | 2,581 | 293 (n/c) | 1.18× |
| Twitter (minified) | 13,070 (n/c) | 2,876 (n/c) | 8,532 (n/c) | 1.53× |
| Twitter (prettified) | 7,272 | 2,812 (n/c) | 278 | 2.59× |
| Update Center (minified) | 9,521 (n/c) | 2,555 | 7,476 | 1.27× |
| Update Center (prettified) | 3,029 (n/c) | 2,440 (n/c) | 312 (n/c) | 1.24× |
| Apache Builds Small (minified) | 7,888 (n/c) | 2,911 | 7,283 (n/c) | 1.08× |
| Apache Builds Small (prettified) | 10,490 (n/c) | 2,194 (n/c) | 240 (n/c) | 4.78× |
| Canada Small (minified) | 1,548 | 1,414 | 1,739 | 0.89× |
| Canada Small (prettified) | 4,151 | 2,189 (n/c) | 259 | 1.90× |
| CitmCatalog Small (minified) | 7,446 (n/c) | 1,360 | 7,799 | 0.95× |
| CitmCatalog Small (prettified) | 11,042 (n/c) | 2,281 | 298 | 4.84× |
| Discord Small (minified) | 8,345 | 2,275 | 9,176 | 0.91× |
| Discord Small (prettified) | 11,882 (n/c) | 2,269 | 314 | 5.24× |
| Github Events Small (minified) | 10,390 (n/c) | 1,277 (n/c) | 8,840 (n/c) | 1.18× |
| Github Events Small (prettified) | 10,631 (n/c) | 2,729 | 309 (n/c) | 3.90× |
| Google Maps Response Small (minified) | 9,412 (n/c) | 1,639 | 8,248 | 1.14× |
| Google Maps Response Small (prettified) | 14,814 (n/c) | 3,577 (n/c) | 283 | 4.14× |
| Instruments Small (minified) | 10,464 (n/c) | 1,591 | 5,656 (n/c) | 1.85× |
| Instruments Small (prettified) | 12,199 (n/c) | 1,997 | 245 | 6.11× |
| Marine IK Small (minified) | 2,133 | 854 | 1,795 | 1.19× |
| Marine IK Small (prettified) | 5,170 | 2,444 | 255 | 2.12× |
| Mesh Small (minified) | 512 | 857 | 1,598 (n/c) | 0.32× |
| Mesh Small (prettified) | 2,012 | 1,125 | 212 | 1.79× |
| Semantic Scholar Small (minified) | 11,071 (n/c) | 3,078 | 10,269 (n/c) | 1.08× |
| Semantic Scholar Small (prettified) | 12,044 | 3,100 | 201 (n/c) | 3.88× |
| Twitter Small (minified) | 10,636 | 3,004 (n/c) | 8,118 | 1.31× |
| Twitter Small (prettified) | 12,753 | 1,100 | 371 (n/c) | 11.60× |
| Update Center Small (minified) | 14,206 (n/c) | 4,345 | 11,492 (n/c) | 1.24× |
| Update Center Small (prettified) | 15,016 | 1,561 | 379 | 9.62× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,415 | 1,255 | 5,921 | 1.08× |
| Prettify | 2,116 (n/c) | 1,821 | 1,253 (n/c) | 1.16× |

### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,146 | 115 | 18.65× |
| Double | 311 | 190 | 1.64× |
| Int64 | 1,125 (n/c) | 134 (n/c) | 8.42× |
| String | 1,282 | 437 | 2.93× |
| Uint64 | 1,202 | 145 | 8.28× |
| Apache Builds (minified) | 9,501 | 2,907 (n/c) | 3.27× |
| Apache Builds (prettified) | 10,033 | 2,989 | 3.36× |
| Canada (minified) | 1,063 (n/c) | 1,457 | 0.73× |
| Canada (prettified) | 4,514 (n/c) | 2,915 | 1.55× |
| CitmCatalog (minified) | 6,486 (n/c) | 1,631 | 3.98× |
| CitmCatalog (prettified) | 10,641 | 3,156 | 3.37× |
| Discord (minified) | 10,673 | 2,909 | 3.67× |
| Discord (prettified) | 9,730 | 1,471 (n/c) | 6.61× |
| Github Events (minified) | 11,609 | 4,011 | 2.89× |
| Github Events (prettified) | 11,390 | 3,432 | 3.32× |
| Google Maps Response (minified) | 7,803 | 1,992 | 3.92× |
| Google Maps Response (prettified) | 11,435 | 3,294 | 3.47× |
| Instruments (minified) | 9,835 | 2,015 | 4.88× |
| Instruments (prettified) | 12,804 | 2,493 | 5.14× |
| Marine IK (minified) | 1,323 | 687 | 1.93× |
| Marine IK (prettified) | 5,238 | 2,104 | 2.49× |
| Mesh (minified) | 1,502 | 962 | 1.56× |
| Mesh (prettified) | 2,738 | 1,405 | 1.95× |
| Semantic Scholar (minified) | 6,576 | 2,790 | 2.36× |
| Semantic Scholar (prettified) | 2,979 (n/c) | 2,919 (n/c) | 1.02× |
| Twitter (minified) | 13,413 | 3,385 | 3.96× |
| Twitter (prettified) | 7,581 | 3,407 | 2.23× |
| Update Center (minified) | 7,634 | 2,463 | 3.10× |
| Update Center (prettified) | 3,327 | 2,591 | 1.28× |
| Apache Builds Small (minified) | 7,651 | 2,864 | 2.67× |
| Apache Builds Small (prettified) | 8,780 | 2,941 | 2.98× |
| Canada Small (minified) | 1,736 | 1,283 | 1.35× |
| Canada Small (prettified) | 4,583 | 2,983 | 1.54× |
| CitmCatalog Small (minified) | 5,529 | 1,613 | 3.43× |
| CitmCatalog Small (prettified) | 10,576 | 2,608 | 4.05× |
| Discord Small (minified) | 9,639 | 2,306 | 4.18× |
| Discord Small (prettified) | 10,804 | 2,724 | 3.97× |
| Github Events Small (minified) | 7,308 | 2,512 | 2.91× |
| Github Events Small (prettified) | 9,130 | 2,915 | 3.13× |
| Google Maps Response Small (minified) | 7,716 | 2,028 | 3.80× |
| Google Maps Response Small (prettified) | 10,654 | 2,962 | 3.60× |
| Instruments Small (minified) | 8,624 | 1,843 | 4.68× |
| Instruments Small (prettified) | 12,212 | 2,738 | 4.46× |
| Marine IK Small (minified) | 2,169 | 932 | 2.33× |
| Marine IK Small (prettified) | 6,316 | 2,598 | 2.43× |
| Mesh Small (minified) | 1,592 | 847 | 1.88× |
| Mesh Small (prettified) | 2,874 | 1,274 | 2.26× |
| Semantic Scholar Small (minified) | 9,270 | 3,440 | 2.69× |
| Semantic Scholar Small (prettified) | 10,276 | 3,725 | 2.76× |
| Twitter Small (minified) | 9,145 | 3,280 | 2.79× |
| Twitter Small (prettified) | 10,246 | 2,940 | 3.48× |
| Update Center Small (minified) | 8,879 (n/c) | 3,624 | 2.45× |
| Update Center Small (prettified) | 12,092 | 3,393 | 3.56× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,575 | 1,554 | 5,888 | 1.29× |
| Prettify | 1,972 (n/c) | 1,999 | 1,456 (n/c) | 0.99× |

### Reused output strings

With the string's capacity kept across iterations, Jsonifier is fastest in 261 of the 275 write tests, ties 6 and loses 8. The losses and ties are listed in *Losses and ties* below.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 55 | 55 | 0 | 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 55 | 44 | 6 | 5 |
| macOS / Clang 23.1 (Apple M1, NEON) | 55 | 53 | 0 | 2 |
| **Total** | **275** | **261** | **6** | **8** |

#### Windows / MSVC 19.52 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,319 | 611 | 3.79× |
| Double | 1,056 | 435 | 2.43× |
| Int64 | 1,500 | 735 | 2.04× |
| String | 5,336 | 1,661 | 3.21× |
| Uint64 | 1,751 | 666 | 2.63× |
| Apache Builds (minified) | 13,051 | 4,516 | 2.89× |
| Apache Builds (prettified) | 11,604 | 5,120 | 2.27× |
| Canada (minified) | 1,560 | 1,128 | 1.38× |
| Canada (prettified) | 4,278 | 3,127 | 1.37× |
| CitmCatalog (minified) | 9,535 | 4,657 | 2.05× |
| CitmCatalog (prettified) | 11,495 | 7,267 | 1.58× |
| Discord (minified) | 11,677 | 4,789 | 2.44× |
| Discord (prettified) | 11,404 | 4,654 | 2.45× |
| Github Events (minified) | 11,775 | 6,726 | 1.75× |
| Github Events (prettified) | 10,160 | 4,541 | 2.24× |
| Google Maps Response (minified) | 10,957 | 4,012 | 2.73× |
| Google Maps Response (prettified) | 13,396 | 5,951 | 2.25× |
| Instruments (minified) | 14,196 | 4,527 | 3.14× |
| Instruments (prettified) | 13,805 | 4,471 | 3.09× |
| Marine IK (minified) | 1,901 | 722 | 2.63× |
| Marine IK (prettified) | 6,914 | 3,314 | 2.09× |
| Mesh (minified) | 1,819 | 1,158 | 1.57× |
| Mesh (prettified) | 2,843 | 1,971 | 1.44× |
| Semantic Scholar (minified) | 8,705 | 4,441 | 1.96× |
| Semantic Scholar (prettified) | 7,013 | 4,374 | 1.60× |
| Twitter (minified) | 15,195 | 5,703 | 2.66× |
| Twitter (prettified) | 7,310 | 3,386 | 2.16× |
| Update Center (minified) | 11,378 | 3,386 | 3.36× |
| Update Center (prettified) | 3,755 | 3,898 | 0.96× |
| Apache Builds Small (minified) | 10,464 | 4,150 | 2.52× |
| Apache Builds Small (prettified) | 11,230 | 4,602 | 2.44× |
| Canada Small (minified) | 1,700 | 1,250 | 1.36× |
| Canada Small (prettified) | 4,542 | 3,393 | 1.34× |
| CitmCatalog Small (minified) | 9,554 | 3,175 | 3.01× |
| CitmCatalog Small (prettified) | 8,372 | 5,314 | 1.58× |
| Discord Small (minified) | 11,178 | 4,845 | 2.31× |
| Discord Small (prettified) | 7,902 | 4,433 | 1.78× |
| Github Events Small (minified) | 12,268 | 5,425 | 2.26× |
| Github Events Small (prettified) | 10,771 | 5,037 | 2.14× |
| Google Maps Response Small (minified) | 10,353 | 4,067 | 2.55× |
| Google Maps Response Small (prettified) | 14,003 | 5,895 | 2.38× |
| Instruments Small (minified) | 14,679 | 4,328 (n/c) | 3.39× |
| Instruments Small (prettified) | 11,480 | 2,771 | 4.14× |
| Marine IK Small (minified) | 2,675 | 916 | 2.92× |
| Marine IK Small (prettified) | 7,848 | 3,755 | 2.09× |
| Mesh Small (minified) | 1,472 | 1,022 | 1.44× |
| Mesh Small (prettified) | 2,831 | 1,905 | 1.49× |
| Semantic Scholar Small (minified) | 15,820 | 6,512 | 2.43× |
| Semantic Scholar Small (prettified) | 11,568 | 6,174 | 1.87× |
| Twitter Small (minified) | 12,406 | 6,135 | 2.02× |
| Twitter Small (prettified) | 8,223 | 4,667 | 1.76× |
| Update Center Small (minified) | 16,425 | 7,451 | 2.20× |
| Update Center Small (prettified) | 13,702 | 6,399 | 2.14× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,557 | 1,850 | 10,902 | 1.15× |
| Prettify | 4,024 | 2,738 | 1,522 | 1.47× |

#### Linux / Clang 24.0 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 7,566 | 908 | 8.33× |
| Double | 1,254 | 769 | 1.63× |
| Int64 | 2,412 | 1,019 | 2.37× |
| String | 8,780 | 2,108 | 4.17× |
| Uint64 | 2,390 | 969 | 2.47× |
| Apache Builds (minified) | 18,584 | 6,034 | 3.08× |
| Apache Builds (prettified) | 19,659 | 5,929 | 3.32× |
| Canada (minified) | 1,710 | 1,003 | 1.70× |
| Canada (prettified) | 4,529 | 3,921 | 1.15× |
| CitmCatalog (minified) | 10,123 | 5,813 | 1.74× |
| CitmCatalog (prettified) | 14,166 | 7,066 | 2.00× |
| Discord (minified) | 15,346 | 5,718 | 2.68× |
| Discord (prettified) | 16,448 | 4,507 | 3.65× |
| Github Events (minified) | 17,254 | 5,686 | 3.03× |
| Github Events (prettified) | 16,499 | 4,948 | 3.33× |
| Google Maps Response (minified) | 12,842 | 4,347 | 2.95× |
| Google Maps Response (prettified) | 17,020 | 5,740 | 2.96× |
| Instruments (minified) | 16,604 | 4,883 | 3.40× |
| Instruments (prettified) | 18,624 | 5,782 | 3.22× |
| Marine IK (minified) | 1,991 | 651 | 3.06× |
| Marine IK (prettified) | 7,344 | 4,141 | 1.77× |
| Mesh (minified) | 1,947 | 963 | 2.02× |
| Mesh (prettified) | 3,294 | 1,766 | 1.86× |
| Semantic Scholar (minified) | 11,676 | 5,511 | 2.12× |
| Semantic Scholar (prettified) | 10,050 | 5,409 | 1.86× |
| Twitter (minified) | 20,294 | 6,622 | 3.06× |
| Twitter (prettified) | 10,109 | 5,590 | 1.81× |
| Update Center (minified) | 14,631 | 3,839 | 3.81× |
| Update Center (prettified) | 4,183 | 3,809 | 1.10× |
| Apache Builds Small (minified) | 11,753 | 3,659 | 3.21× |
| Apache Builds Small (prettified) | 12,833 | 4,022 | 3.19× |
| Canada Small (minified) | 1,879 | 1,023 | 1.84× |
| Canada Small (prettified) | 4,909 | 3,835 | 1.28× |
| CitmCatalog Small (minified) | 8,499 | 3,137 | 2.71× |
| CitmCatalog Small (prettified) | 10,768 | 3,985 | 2.70× |
| Discord Small (minified) | 11,797 | 3,653 | 3.23× |
| Discord Small (prettified) | 12,167 | 2,775 | 4.38× |
| Github Events Small (minified) | 12,385 | 3,897 | 3.18× |
| Github Events Small (prettified) | 12,191 | 3,896 | 3.13× |
| Google Maps Response Small (minified) | 11,483 | 4,074 | 2.82× |
| Google Maps Response Small (prettified) | 17,802 | 5,615 | 3.17× |
| Instruments Small (minified) | 13,400 | 2,911 | 4.60× |
| Instruments Small (prettified) | 15,691 | 2,676 | 5.86× |
| Marine IK Small (minified) | 2,763 | 857 | 3.22× |
| Marine IK Small (prettified) | 8,434 | 3,936 | 2.14× |
| Mesh Small (minified) | 1,888 | 844 | 2.24× |
| Mesh Small (prettified) | 2,504 | 1,637 | 1.53× |
| Semantic Scholar Small (minified) | 13,132 | 5,926 | 2.22× |
| Semantic Scholar Small (prettified) | 12,994 | 4,462 | 2.91× |
| Twitter Small (minified) | 10,802 | 4,344 | 2.49× |
| Twitter Small (prettified) | 11,224 | 3,973 | 2.82× |
| Update Center Small (minified) | 17,056 | 6,506 | 2.62× |
| Update Center Small (prettified) | 16,000 | 5,873 | 2.72× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,034 | 2,645 | 11,232 | 1.16× |
| Prettify | 4,430 | 3,562 | 2,475 | 1.24× |

#### Linux / GCC 16.2 (i9-14900KF, AVX2)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 6,535 | 831 | 2,620 | 2.49× |
| Double | 1,403 | 413 | 958 | 1.46× |
| Int64 | 3,939 | 1,164 | 2,600 | 1.52× |
| String | 7,217 | 3,491 | 4,886 | 1.48× |
| Uint64 | 4,461 | 1,079 | 2,477 | 1.80× |
| Apache Builds (minified) | 22,400 | 9,462 | 16,849 | 1.33× |
| Apache Builds (prettified) | 22,468 | 8,386 | 642 | 2.68× |
| Canada (minified) | 1,799 | 1,562 | 1,639 | 1.10× |
| Canada (prettified) | 4,643 | 3,995 | 442 | 1.16× |
| CitmCatalog (minified) | 12,620 | 6,943 | 12,287 | 1.03× |
| CitmCatalog (prettified) | 17,236 | 7,743 | 589 | 2.23× |
| Discord (minified) | 15,734 | 6,995 | 13,657 | 1.15× |
| Discord (prettified) | 17,461 | 7,068 | 551 | 2.47× |
| Github Events (minified) | 15,686 | 8,553 | 13,434 | 1.17× |
| Github Events (prettified) | 15,063 | 5,660 | 677 | 2.66× |
| Google Maps Response (minified) | 15,660 | 4,934 | 12,796 | 1.22× |
| Google Maps Response (prettified) | 18,523 | 7,523 | 541 | 2.46× |
| Instruments (minified) | 18,282 | 6,539 | 18,153 | 1.01× |
| Instruments (prettified) | 19,887 | 6,640 | 475 | 3.00× |
| Marine IK (minified) | 2,069 | 1,017 | 1,409 | 1.47× |
| Marine IK (prettified) | 7,922 | 4,100 | 433 | 1.93× |
| Mesh (minified) | 1,978 | 1,587 | 1,931 | 1.02× |
| Mesh (prettified) | 3,375 | 2,557 | 347 | 1.32× |
| Semantic Scholar (minified) | 11,513 | 6,525 | 8,793 | 1.31× |
| Semantic Scholar (prettified) | 10,128 | 5,839 | 411 | 1.73× |
| Twitter (minified) | 19,308 | 8,732 | 13,762 | 1.40× |
| Twitter (prettified) | 10,854 | 6,368 | 547 | 1.70× |
| Update Center (minified) | 15,683 | 4,258 | 10,246 | 1.53× |
| Update Center (prettified) | 4,519 | 4,347 | 474 | 1.04× |
| Apache Builds Small (minified) | 14,523 | 5,276 | 9,775 | 1.49× |
| Apache Builds Small (prettified) | 14,531 | 4,694 | 543 | 3.10× |
| Canada Small (minified) | 2,007 | 1,735 | 1,806 | 1.11× |
| Canada Small (prettified) | 4,845 | 4,242 | 460 | 1.14× |
| CitmCatalog Small (minified) | 9,919 | 4,138 | 8,477 | 1.17× |
| CitmCatalog Small (prettified) | 12,164 | 3,621 | 506 | 3.36× |
| Discord Small (minified) | 12,040 | 4,876 | 9,425 | 1.28× |
| Discord Small (prettified) | 12,578 | 3,486 | 506 | 3.61× |
| Github Events Small (minified) | 12,151 | 5,907 | 8,491 | 1.43× |
| Github Events Small (prettified) | 11,929 | 4,230 | 540 | 2.82× |
| Google Maps Response Small (minified) | 12,999 | 4,163 | 10,855 | 1.20× |
| Google Maps Response Small (prettified) | 19,423 | 7,130 | 519 | 2.72× |
| Instruments Small (minified) | 17,260 | 4,596 | 13,510 | 1.28× |
| Instruments Small (prettified) | 16,931 | 3,230 | 506 | 5.24× |
| Marine IK Small (minified) | 3,093 | 1,316 | 1,914 | 1.62× |
| Marine IK Small (prettified) | 8,649 | 3,617 | 517 | 2.39× |
| Mesh Small (minified) | 2,057 | 1,168 | 1,706 | 1.21× |
| Mesh Small (prettified) | 3,232 | 1,895 | 304 | 1.71× |
| Semantic Scholar Small (minified) | 15,107 | 7,360 | 11,968 | 1.26× |
| Semantic Scholar Small (prettified) | 14,547 | 5,417 | 547 | 2.69× |
| Twitter Small (minified) | 10,911 | 6,410 | 8,582 | 1.27× |
| Twitter Small (prettified) | 10,993 | 4,254 | 549 | 2.58× |
| Update Center Small (minified) | 18,972 | 8,784 | 15,916 | 1.19× |
| Update Center Small (prettified) | 17,818 | 6,687 | 709 | 2.66× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 12,866 | 2,578 | 11,064 | 1.16× |
| Prettify | 3,767 | 3,613 | 2,671 | 1.04× |

#### macOS / GCC 16.2 (Apple M1, NEON)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 3,955 (n/c) | 896 (n/c) | 2,623 | 1.51× |
| Double | 1,152 | 638 | 867 | 1.33× |
| Int64 | 2,813 | 693 | 1,676 | 1.68× |
| String | 5,893 | 2,704 | 4,335 | 1.36× |
| Uint64 | 2,642 | 1,041 | 1,801 | 1.47× |
| Apache Builds (minified) | 15,134 (n/c) | 5,465 | 8,711 | 1.74× |
| Apache Builds (prettified) | 11,279 (n/c) | 3,925 | 308 | 2.87× |
| Canada (minified) | 1,447 | 1,336 | 1,695 | 0.85× |
| Canada (prettified) | 3,845 | 2,455 (n/c) | 238 | 1.57× |
| CitmCatalog (minified) | 8,107 | 1,691 | 7,648 | 1.06× |
| CitmCatalog (prettified) | 13,247 | 3,585 (n/c) | 252 | 3.70× |
| Discord (minified) | 9,638 | 2,240 | 10,194 (n/c) | 0.95× |
| Discord (prettified) | 8,686 (n/c) | 1,748 (n/c) | 257 (n/c) | 4.97× |
| Github Events (minified) | 14,369 | 3,706 | 11,327 | 1.27× |
| Github Events (prettified) | 9,055 | 3,950 (n/c) | 314 | 2.29× |
| Google Maps Response (minified) | 10,162 | 1,375 | 7,753 (n/c) | 1.31× |
| Google Maps Response (prettified) | 15,640 | 4,557 | 285 | 3.43× |
| Instruments (minified) | 11,679 (n/c) | 1,558 | 12,399 | 0.94× |
| Instruments (prettified) | 11,408 (n/c) | 2,230 | 242 | 5.12× |
| Marine IK (minified) | 1,404 | 760 | 1,173 | 1.20× |
| Marine IK (prettified) | 4,160 | 2,463 (n/c) | 239 (n/c) | 1.69× |
| Mesh (minified) | 1,438 (n/c) | 864 | 1,714 | 0.84× |
| Mesh (prettified) | 2,558 | 1,285 | 205 | 1.99× |
| Semantic Scholar (minified) | 4,354 | 3,130 | 4,963 | 0.88× |
| Semantic Scholar (prettified) | 5,534 | 3,369 | 297 (n/c) | 1.64× |
| Twitter (minified) | 13,581 | 3,388 (n/c) | 10,563 (n/c) | 1.29× |
| Twitter (prettified) | 7,809 | 3,227 | 283 | 2.42× |
| Update Center (minified) | 10,378 (n/c) | 2,646 | 6,703 | 1.55× |
| Update Center (prettified) | 3,429 | 2,375 | 269 | 1.44× |
| Apache Builds Small (minified) | 9,790 | 3,393 | 7,839 (n/c) | 1.25× |
| Apache Builds Small (prettified) | 10,465 (n/c) | 3,282 | 317 | 3.19× |
| Canada Small (minified) | 1,409 (n/c) | 1,528 | 1,617 (n/c) | 0.87× |
| Canada Small (prettified) | 4,793 | 2,700 | 252 | 1.78× |
| CitmCatalog Small (minified) | 8,346 (n/c) | 1,464 | 8,792 (n/c) | 0.95× |
| CitmCatalog Small (prettified) | 10,529 | 2,554 | 292 | 4.12× |
| Discord Small (minified) | 11,161 | 2,231 | 9,914 | 1.13× |
| Discord Small (prettified) | 11,622 (n/c) | 2,448 | 304 (n/c) | 4.75× |
| Github Events Small (minified) | 12,718 | 3,288 | 10,988 | 1.16× |
| Github Events Small (prettified) | 13,910 | 3,369 | 335 | 4.13× |
| Google Maps Response Small (minified) | 9,528 | 1,576 | 9,365 | 1.02× |
| Google Maps Response Small (prettified) | 5,047 (n/c) | 4,607 | 261 | 1.10× |
| Instruments Small (minified) | 13,252 (n/c) | 1,476 (n/c) | 11,102 (n/c) | 1.19× |
| Instruments Small (prettified) | 14,491 | 2,066 | 280 | 7.01× |
| Marine IK Small (minified) | 1,913 (n/c) | 829 (n/c) | 1,899 | 1.01× |
| Marine IK Small (prettified) | 6,598 (n/c) | 2,833 | 244 | 2.33× |
| Mesh Small (minified) | 1,678 | 962 (n/c) | 1,425 (n/c) | 1.18× |
| Mesh Small (prettified) | 2,651 (n/c) | 1,399 | 159 | 1.89× |
| Semantic Scholar Small (minified) | 13,028 (n/c) | 3,203 (n/c) | 11,882 | 1.10× |
| Semantic Scholar Small (prettified) | 12,917 (n/c) | 3,450 | 318 (n/c) | 3.74× |
| Twitter Small (minified) | 12,604 | 1,610 | 9,638 (n/c) | 1.31× |
| Twitter Small (prettified) | 5,263 | 3,520 | 356 | 1.50× |
| Update Center Small (minified) | 14,657 (n/c) | 4,960 (n/c) | 14,008 | 1.05× |
| Update Center Small (prettified) | 15,963 (n/c) | 1,929 | 360 (n/c) | 8.27× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 6,477 (n/c) | 1,221 (n/c) | 5,761 | 1.12× |
| Prettify | 2,432 | 1,773 | 1,233 (n/c) | 1.37× |

#### macOS / Clang 23.1 (Apple M1, NEON)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 3,393 | 630 | 5.38× |
| Double | 986 | 616 | 1.60× |
| Int64 | 1,537 | 780 | 1.97× |
| String | 4,629 | 1,843 | 2.51× |
| Uint64 | 1,317 | 763 | 1.73× |
| Apache Builds (minified) | 10,747 | 3,118 | 3.45× |
| Apache Builds (prettified) | 9,395 | 3,018 | 3.11× |
| Canada (minified) | 1,321 (n/c) | 1,448 (n/c) | 0.91× |
| Canada (prettified) | 4,002 | 3,029 | 1.32× |
| CitmCatalog (minified) | 7,013 (n/c) | 2,146 | 3.27× |
| CitmCatalog (prettified) | 12,042 | 3,712 (n/c) | 3.24× |
| Discord (minified) | 10,826 | 3,145 | 3.44× |
| Discord (prettified) | 9,439 | 2,237 | 4.22× |
| Github Events (minified) | 13,220 | 5,418 | 2.44× |
| Github Events (prettified) | 4,051 | 4,329 | 0.94× |
| Google Maps Response (minified) | 8,280 | 2,138 | 3.87× |
| Google Maps Response (prettified) | 12,515 | 3,733 | 3.35× |
| Instruments (minified) | 10,147 | 2,190 | 4.63× |
| Instruments (prettified) | 12,614 | 3,111 | 4.05× |
| Marine IK (minified) | 1,250 | 689 | 1.81× |
| Marine IK (prettified) | 5,243 | 2,757 (n/c) | 1.90× |
| Mesh (minified) | 1,445 | 989 | 1.46× |
| Mesh (prettified) | 2,768 | 1,469 | 1.88× |
| Semantic Scholar (minified) | 6,443 | 2,859 (n/c) | 2.25× |
| Semantic Scholar (prettified) | 5,299 (n/c) | 3,272 | 1.62× |
| Twitter (minified) | 13,729 | 4,478 | 3.07× |
| Twitter (prettified) | 7,884 | 3,992 | 1.97× |
| Update Center (minified) | 10,004 | 2,807 | 3.56× |
| Update Center (prettified) | 3,692 | 3,071 | 1.20× |
| Apache Builds Small (minified) | 8,936 | 3,666 | 2.44× |
| Apache Builds Small (prettified) | 9,155 | 3,562 | 2.57× |
| Canada Small (minified) | 1,707 | 1,648 | 1.04× |
| Canada Small (prettified) | 5,130 | 3,069 | 1.67× |
| CitmCatalog Small (minified) | 7,330 | 1,464 | 5.01× |
| CitmCatalog Small (prettified) | 11,141 | 2,906 | 3.83× |
| Discord Small (minified) | 10,798 | 2,974 | 3.63× |
| Discord Small (prettified) | 11,529 | 3,233 | 3.57× |
| Github Events Small (minified) | 8,050 | 3,641 (n/c) | 2.21× |
| Github Events Small (prettified) | 9,360 | 3,711 | 2.52× |
| Google Maps Response Small (minified) | 8,574 | 2,394 | 3.58× |
| Google Maps Response Small (prettified) | 10,983 | 3,307 | 3.32× |
| Instruments Small (minified) | 9,898 | 2,130 | 4.65× |
| Instruments Small (prettified) | 13,571 | 3,173 | 4.28× |
| Marine IK Small (minified) | 2,230 | 1,026 | 2.17× |
| Marine IK Small (prettified) | 6,601 | 3,471 | 1.90× |
| Mesh Small (minified) | 1,709 | 978 | 1.75× |
| Mesh Small (prettified) | 3,083 | 1,501 | 2.05× |
| Semantic Scholar Small (minified) | 11,352 | 4,639 | 2.45× |
| Semantic Scholar Small (prettified) | 11,967 | 4,542 | 2.63× |
| Twitter Small (minified) | 10,670 | 4,385 | 2.43× |
| Twitter Small (prettified) | 10,284 | 4,045 | 2.54× |
| Update Center Small (minified) | 14,099 | 5,346 | 2.64× |
| Update Center Small (prettified) | 14,074 | 5,114 | 2.75× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 7,977 | 1,609 | 4,501 | 1.77× |
| Prettify | 2,600 | 2,047 | 1,346 (n/c) | 1.27× |

### Losses and ties

The eight freshly allocated losses:

- **Prettify, Windows / MSVC.** Glaze runs 2,744 vs Jsonifier's 2,457 MiB/s (0.90×), with simdjson On Demand at 1,516. Reused, Jsonifier wins by 1.47× (4,024 vs 2,738).
- **Canada (minified), macOS / Clang.** Glaze runs 1,457 vs 1,063 (n/c) MiB/s (0.73×). It also wins reused, 1,448 (n/c) vs 1,321 (n/c) MiB/s (0.91×).
- **Six minified documents, macOS / GCC,** all to the reflection writer:

| Test | Reflection writer | Jsonifier | Lead | Reused |
| --- | --- | --- | --- | --- |
| Canada | 1,603 | 1,464 | 0.91× | Loss (0.85×) |
| Mesh | 1,684 | 1,370 | 0.81× | Loss (0.84×) |
| Semantic Scholar | 4,671 (n/c) | 4,201 | 0.90× | Loss (0.88×) |
| Canada Small | 1,739 | 1,548 | 0.89× | Loss (0.87×) |
| Discord Small | 9,176 | 8,345 | 0.91× | Win |
| Mesh Small | 1,598 (n/c) | 512 | 0.32× | Win |

Mesh Small is also behind Glaze there, at 857 MiB/s.

Of the nine freshly allocated ties, seven are minified documents on macOS / GCC against the reflection writer: CitmCatalog, Instruments, and the Small copies of Apache Builds, CitmCatalog, Google Maps Response, Semantic Scholar and Update Center. The other two are on macOS / Clang against Glaze: prettified Semantic Scholar (2,979 vs 2,919 MiB/s, both n/c) and Prettify (1,972 n/c vs 1,999 MiB/s).

Reused, the eight losses are the five that repeat from above (Canada on both macOS builds, and Mesh, Semantic Scholar and Canada Small on macOS / GCC) plus three new ones: prettified Update Center on Windows / MSVC, to Glaze (3,898 vs 3,755 MiB/s, 0.96×), prettified Github Events on macOS / Clang, to Glaze (4,329 vs 4,051 MiB/s, 0.94×), and minified Discord on macOS / GCC, to the reflection writer (10,194 n/c vs 9,638 MiB/s, 0.95×). The six reused ties are all minified documents on macOS / GCC against the reflection writer: Instruments, and the Small copies of CitmCatalog, Google Maps Response, Instruments, Marine IK and Update Center.

On Linux / GCC Jsonifier beats the reflection writer on every test in both runs. Why the reflection writer edges ahead on macOS / GCC has not been profiled.

**Reformatting.** Jsonifier wins Minify on all five builds in both runs, by 1.08–1.29× freshly allocated and 1.12–1.77× reused over simdjson On Demand, the next-fastest library on Minify everywhere. It wins Prettify on all five reused, by 1.04–1.47×. Freshly allocated it wins three of the five, by 1.06–1.21×, ties macOS / Clang, and loses Windows / MSVC. Glaze is the next-fastest library on Prettify in every case.

## AVX-512 builds

The results above come from AVX2 and NEON builds. The same 55 write tests also ran on six AVX-512 builds on cloud-hosted CI runners: Windows / MSVC, Linux / Clang and Linux / GCC on an AMD EPYC 9V45 (Zen 5), and the same three compilers on Intel Xeons. The two Linux Intel builds ran on a Xeon 6975P-C and the Windows one on a Xeon Platinum 8573C, an older processor, so the Intel Windows numbers should not be compared with the Intel Linux ones. As on AVX2, simdjson's reflection writer runs only on the GCC builds.

Freshly allocated, Jsonifier was fastest in 321 of the 330 write tests, tied 4 and lost 5; reused, it was fastest in 323, tied 3 and lost 4. Linux / Clang wins all 55 tests in both runs on both processors.

| Build | Run | Test | Verdict | Fastest other library | Jsonifier | Lead |
| --- | --- | --- | --- | --- | --- | --- |
| AMD Windows / MSVC | Fresh | Prettify | Loss | Glaze 2,694 | 2,267 | 0.84× |
| AMD Linux / GCC | Fresh | CitmCatalog (minified) | Tie | Reflection writer 9,762 | 9,759 | 1.00× |
| AMD Linux / GCC | Fresh | Semantic Scholar (prettified) | Loss | Glaze 3,056 | 2,972 | 0.97× |
| AMD Linux / GCC | Fresh | CitmCatalog Small (minified) | Loss | Reflection writer 8,719 | 8,664 | 0.99× |
| AMD Linux / GCC | Reused | CitmCatalog (minified) | Loss | Reflection writer 9,904 | 9,751 | 0.98× |
| Intel Windows / MSVC | Fresh | Prettify | Loss | Glaze 1,396 | 1,341 | 0.96× |
| Intel Windows / MSVC | Reused | Update Center (prettified) | Loss | Glaze 2,134 | 1,897 | 0.89× |
| Intel Linux / GCC | Fresh | CitmCatalog (minified) | Loss | Reflection writer 8,440 | 8,098 | 0.96× |
| Intel Linux / GCC | Fresh | CitmCatalog Small (minified) | Tie | Reflection writer 4,288 | 4,294 | 1.00× |
| Intel Linux / GCC | Fresh | Github Events Small (minified) | Tie | Reflection writer 3,848 | 3,803 | 0.99× |
| Intel Linux / GCC | Fresh | Semantic Scholar Small (minified) | Tie | Reflection writer 5,707 | 5,745 | 1.01× |
| Intel Linux / GCC | Reused | CitmCatalog (minified) | Tie | Reflection writer 8,128 | 8,190 | 1.01× |
| Intel Linux / GCC | Reused | Canada Small (minified) | Tie | Reflection writer 1,222 | 1,213 | 0.99× |
| Intel Linux / GCC | Reused | CitmCatalog Small (minified) | Loss | Reflection writer 5,454 | 5,350 | 0.98× |
| Intel Linux / GCC | Reused | Semantic Scholar Small (minified) | Loss | Reflection writer 7,723 | 7,018 (n/c) | 0.91× |
| Intel Linux / GCC | Reused | Update Center Small (minified) | Tie | Reflection writer 9,723 | 9,939 | 1.02× |

Freshly allocated, prettified full-size documents lead Glaze by 0.97–5.23× on AMD and 1.11–4.60× on Intel, and prettified Small documents by 1.14–4.78× and 1.36–4.28×. Minify leads Glaze by 9.89–13.58× on AMD and 9.34–9.85× on Intel, and simdjson On Demand, the next-fastest library on Minify, by 1.10–1.61× and 1.09–1.25×.

### AVX-512 method

These results come from the Json-Performance branches `benchmarking-avx512-amd-main` and `benchmarking-avx512-intel-main`, run December 26, 2026, with the same Glaze and simdjson commits as above, BenchmarkSuite e9bab72, and Jsonifier [7a2065d](https://github.com/nihilai-collective/jsonifier/commit/7a2065d), whose library code is identical to 0dbf0aa. The Linux builds ran on Linux 7.0.0-1024 (AMD) and 7.0.0-1021 (Intel), and the Windows builds on Windows 10.0.26100. The tests, sampling, ranking and convergence limits are the same as above.

| Build | CPU | OS | Jsonifier | Glaze (string escape / float write) | simdjson |
| --- | --- | --- | --- | --- | --- |
| Linux / Clang 24.0 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1024-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Linux / GCC 16.2 | AMD EPYC 9V45 (cloud VM) | Linux 7.0.0-1024-azure | AVX-512 | AVX2 / SSE4.1 | icelake |
| Windows / MSVC 19.52 | AMD EPYC 9V45 (cloud VM) | Windows 10.0.26100 | AVX-512 | AVX2 / SSE4.1 | icelake |

Glaze uses AVX512BW for UTF-8 validation and structural skipping on these builds, but its string escaper stays on AVX2 and its float writer on SSE4.1. The runners are shared virtual machines, and the CPU and operating-system images differ from the AVX2 builds, so an AVX-512 result here cannot be compared with the matching AVX2 result to isolate the instruction set. Each comparison below is between libraries within one build.

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 52 | 1 | 2 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 51 | 3 | 1 |
| **Total** | **330** | **321** | **4** | **5** |

### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 770 | 84 | 9.20× |
| Double | 462 | 128 | 3.60× |
| Int64 | 491 | 115 | 4.26× |
| String | 1,035 | 369 | 2.81× |
| Uint64 | 475 | 111 | 4.28× |
| Apache Builds (minified) | 9,858 | 4,597 | 2.14× |
| Apache Builds (prettified) | 9,004 | 3,514 | 2.56× |
| Canada (minified) | 966 | 543 | 1.78× |
| Canada (prettified) | 1,798 | 925 | 1.94× |
| CitmCatalog (minified) | 7,515 | 2,761 | 2.72× |
| CitmCatalog (prettified) | 2,919 | 1,847 | 1.58× |
| Discord (minified) | 9,374 | 2,686 | 3.49× |
| Discord (prettified) | 9,038 | 2,757 | 3.28× |
| Github Events (minified) | 10,358 | 4,397 | 2.36× |
| Github Events (prettified) | 8,740 | 3,925 | 2.23× |
| Google Maps Response (minified) | 7,769 | 2,402 | 3.23× |
| Google Maps Response (prettified) | 9,761 | 3,466 | 2.82× |
| Instruments (minified) | 13,055 | 2,640 | 4.94× |
| Instruments (prettified) | 11,319 | 2,969 | 3.81× |
| Marine IK (minified) | 1,042 | 391 (n/c) | 2.66× |
| Marine IK (prettified) | 2,022 (n/c) | 921 | 2.19× |
| Mesh (minified) | 1,020 | 637 | 1.60× |
| Mesh (prettified) | 1,416 | 1,062 | 1.33× |
| Semantic Scholar (minified) | 3,323 | 1,307 (n/c) | 2.54× |
| Semantic Scholar (prettified) | 1,918 | 1,331 (n/c) | 1.44× |
| Twitter (minified) | 11,349 | 4,346 | 2.61× |
| Twitter (prettified) | 5,068 | 2,474 | 2.05× |
| Update Center (minified) | 2,812 | 1,956 | 1.44× |
| Update Center (prettified) | 3,750 | 1,972 | 1.90× |
| Apache Builds Small (minified) | 8,213 | 2,871 | 2.86× |
| Apache Builds Small (prettified) | 8,303 | 2,982 | 2.78× |
| Canada Small (minified) | 1,271 | 798 | 1.59× |
| Canada Small (prettified) | 3,394 | 2,206 | 1.54× |
| CitmCatalog Small (minified) | 5,254 | 2,399 | 2.19× |
| CitmCatalog Small (prettified) | 5,988 | 3,471 | 1.72× |
| Discord Small (minified) | 7,143 | 2,577 | 2.77× |
| Discord Small (prettified) | 6,286 | 2,675 | 2.35× |
| Github Events Small (minified) | 4,960 | 2,914 | 1.70× |
| Github Events Small (prettified) | 7,570 | 2,821 | 2.68× |
| Google Maps Response Small (minified) | 7,762 | 2,322 | 3.34× |
| Google Maps Response Small (prettified) | 9,662 | 3,363 | 2.87× |
| Instruments Small (minified) | 11,432 | 2,486 | 4.60× |
| Instruments Small (prettified) | 9,230 | 2,945 | 3.13× |
| Marine IK Small (minified) | 1,960 | 665 | 2.95× |
| Marine IK Small (prettified) | 6,285 | 2,666 | 2.36× |
| Mesh Small (minified) | 1,345 | 675 | 1.99× |
| Mesh Small (prettified) | 2,390 | 1,273 | 1.88× |
| Semantic Scholar Small (minified) | 8,658 | 3,666 | 2.36× |
| Semantic Scholar Small (prettified) | 4,400 | 3,862 | 1.14× |
| Twitter Small (minified) | 6,789 | 3,764 | 1.80× |
| Twitter Small (prettified) | 5,996 | 3,280 | 1.83× |
| Update Center Small (minified) | 8,435 | 4,406 | 1.91× |
| Update Center Small (prettified) | 6,634 | 3,851 | 1.72× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 22,394 | 1,649 | 20,284 | 1.10× |
| Prettify | 2,267 | 2,694 | 1,509 | 0.84× |

### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,718 | 190 | 14.31× |
| Double | 406 | 277 | 1.46× |
| Int64 | 1,213 | 279 | 4.35× |
| String | 3,505 | 839 | 4.18× |
| Uint64 | 1,146 | 252 | 4.54× |
| Apache Builds (minified) | 20,635 | 5,346 | 3.86× |
| Apache Builds (prettified) | 18,433 | 6,010 | 3.07× |
| Canada (minified) | 1,604 | 968 | 1.66× |
| Canada (prettified) | 4,472 | 2,904 | 1.54× |
| CitmCatalog (minified) | 9,601 | 3,830 | 2.51× |
| CitmCatalog (prettified) | 13,764 | 5,115 | 2.69× |
| Discord (minified) | 14,923 | 3,874 | 3.85× |
| Discord (prettified) | 17,213 | 3,305 | 5.21× |
| Github Events (minified) | 16,191 | 5,689 | 2.85× |
| Github Events (prettified) | 15,828 | 4,796 | 3.30× |
| Google Maps Response (minified) | 11,766 | 2,741 | 4.29× |
| Google Maps Response (prettified) | 16,846 | 4,828 | 3.49× |
| Instruments (minified) | 16,930 | 3,565 | 4.75× |
| Instruments (prettified) | 19,541 | 3,826 | 5.11× |
| Marine IK (minified) | 1,989 | 639 | 3.11× |
| Marine IK (prettified) | 7,539 | 2,919 | 2.58× |
| Mesh (minified) | 1,794 | 920 | 1.95× |
| Mesh (prettified) | 3,174 | 1,726 | 1.84× |
| Semantic Scholar (minified) | 9,974 (n/c) | 3,030 | 3.29× |
| Semantic Scholar (prettified) | 3,624 | 3,067 | 1.18× |
| Twitter (minified) | 17,473 | 5,391 | 3.24× |
| Twitter (prettified) | 8,788 | 4,421 | 1.99× |
| Update Center (minified) | 11,219 | 3,710 | 3.02× |
| Update Center (prettified) | 5,075 | 3,661 | 1.39× |
| Apache Builds Small (minified) | 11,023 | 3,983 | 2.77× |
| Apache Builds Small (prettified) | 11,290 | 4,084 | 2.76× |
| Canada Small (minified) | 1,710 | 974 | 1.76× |
| Canada Small (prettified) | 4,668 | 3,022 | 1.54× |
| CitmCatalog Small (minified) | 9,064 | 2,842 | 3.19× |
| CitmCatalog Small (prettified) | 10,649 | 3,807 | 2.80× |
| Discord Small (minified) | 9,228 | 3,485 | 2.65× |
| Discord Small (prettified) | 13,950 | 3,228 | 4.32× |
| Github Events Small (minified) | 13,082 | 4,515 | 2.90× |
| Github Events Small (prettified) | 13,012 | 4,048 | 3.21× |
| Google Maps Response Small (minified) | 11,306 | 2,766 | 4.09× |
| Google Maps Response Small (prettified) | 15,734 | 4,749 | 3.31× |
| Instruments Small (minified) | 15,090 | 3,605 | 4.19× |
| Instruments Small (prettified) | 17,923 | 3,747 | 4.78× |
| Marine IK Small (minified) | 2,583 | 819 | 3.15× |
| Marine IK Small (prettified) | 8,510 | 3,599 | 2.36× |
| Mesh Small (minified) | 1,813 | 749 | 2.42× |
| Mesh Small (prettified) | 3,320 | 1,518 | 2.19× |
| Semantic Scholar Small (minified) | 12,356 | 5,149 | 2.40× |
| Semantic Scholar Small (prettified) | 16,332 | 4,477 | 3.65× |
| Twitter Small (minified) | 11,818 | 5,141 | 2.30× |
| Twitter Small (prettified) | 9,955 | 3,782 | 2.63× |
| Update Center Small (minified) | 18,743 | 6,080 | 3.08× |
| Update Center Small (prettified) | 21,073 | 4,921 | 4.28× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,666 | 2,595 | 22,936 | 1.12× |
| Prettify | 5,681 | 3,541 | 2,585 | 1.60× |

### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 2,610 | 235 | 244 | 10.70× |
| Double | 463 | 310 | 329 | 1.41× |
| Int64 | 1,633 | 321 | 371 | 4.40× |
| String | 3,442 | 1,094 | 1,390 | 2.48× |
| Uint64 | 1,791 | 309 | 338 | 5.30× |
| Apache Builds (minified) | 25,662 | 6,022 | 16,956 | 1.51× |
| Apache Builds (prettified) | 23,167 | 5,853 | 600 | 3.96× |
| Canada (minified) | 1,531 | 1,288 | 1,194 | 1.19× |
| Canada (prettified) | 4,291 | 2,772 | 395 | 1.55× |
| CitmCatalog (minified) | 9,759 | 3,845 | 9,762 | 1.00× |
| CitmCatalog (prettified) | 14,069 | 4,838 | 550 | 2.91× |
| Discord (minified) | 15,463 | 5,192 | 13,375 | 1.16× |
| Discord (prettified) | 16,212 | 4,882 | 519 | 3.32× |
| Github Events (minified) | 14,097 | 6,628 | 12,353 | 1.14× |
| Github Events (prettified) | 14,661 | 5,280 | 666 | 2.78× |
| Google Maps Response (minified) | 14,888 | 3,427 | 12,410 | 1.20× |
| Google Maps Response (prettified) | 21,716 | 5,489 | 556 | 3.96× |
| Instruments (minified) | 17,093 | 2,362 | 16,499 | 1.04× |
| Instruments (prettified) | 20,212 | 3,863 | 443 | 5.23× |
| Marine IK (minified) | 1,750 | 867 | 1,051 | 1.66× |
| Marine IK (prettified) | 6,973 | 2,544 (n/c) | 366 | 2.74× |
| Mesh (minified) | 1,659 | 1,296 | 1,439 | 1.15× |
| Mesh (prettified) | 2,908 | 2,186 | 288 | 1.33× |
| Semantic Scholar (minified) | 7,957 | 3,060 | 1,727 | 2.60× |
| Semantic Scholar (prettified) | 2,972 | 3,056 | 275 | 0.97× |
| Twitter (minified) | 15,980 | 5,211 | 11,718 | 1.36× |
| Twitter (prettified) | 7,555 | 4,220 | 579 | 1.79× |
| Update Center (minified) | 12,583 | 4,174 | 10,962 | 1.15× |
| Update Center (prettified) | 5,912 | 4,153 | 481 | 1.42× |
| Apache Builds Small (minified) | 11,671 | 4,005 | 9,347 | 1.25× |
| Apache Builds Small (prettified) | 10,883 | 4,230 | 548 | 2.57× |
| Canada Small (minified) | 1,611 | 1,378 | 1,261 | 1.17× |
| Canada Small (prettified) | 4,607 | 3,094 | 470 | 1.49× |
| CitmCatalog Small (minified) | 8,664 | 2,565 | 8,719 | 0.99× |
| CitmCatalog Small (prettified) | 10,432 | 3,598 | 519 | 2.90× |
| Discord Small (minified) | 9,829 | 3,564 | 7,177 | 1.37× |
| Discord Small (prettified) | 10,832 | 3,871 | 521 | 2.80× |
| Github Events Small (minified) | 14,134 | 5,753 | 11,737 | 1.20× |
| Github Events Small (prettified) | 15,962 | 4,199 | 567 | 3.80× |
| Google Maps Response Small (minified) | 12,811 | 3,450 | 10,538 | 1.22× |
| Google Maps Response Small (prettified) | 19,770 | 5,018 | 553 | 3.94× |
| Instruments Small (minified) | 16,331 | 1,966 | 10,983 | 1.49× |
| Instruments Small (prettified) | 12,933 | 3,341 | 451 | 3.87× |
| Marine IK Small (minified) | 2,577 | 1,008 | 1,462 | 1.76× |
| Marine IK Small (prettified) | 7,934 | 3,429 | 529 | 2.31× |
| Mesh Small (minified) | 1,684 | 986 | 1,326 | 1.27× |
| Mesh Small (prettified) | 3,149 | 1,770 | 307 | 1.78× |
| Semantic Scholar Small (minified) | 17,224 | 5,740 | 15,745 | 1.09× |
| Semantic Scholar Small (prettified) | 14,322 | 5,038 | 586 | 2.84× |
| Twitter Small (minified) | 11,767 | 5,051 | 9,529 | 1.23× |
| Twitter Small (prettified) | 8,944 | 3,696 | 584 | 2.42× |
| Update Center Small (minified) | 19,965 | 6,739 | 17,512 | 1.14× |
| Update Center Small (prettified) | 19,406 | 4,882 | 696 | 3.98× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,757 | 2,470 | 16,007 | 1.61× |
| Prettify | 4,907 | 3,099 | 2,693 | 1.58× |

### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 610 | 68 | 8.93× |
| Double | 385 | 108 | 3.58× |
| Int64 | 416 | 97 | 4.31× |
| String | 811 | 292 | 2.78× |
| Uint64 | 420 | 94 | 4.46× |
| Apache Builds (minified) | 7,915 | 2,759 | 2.87× |
| Apache Builds (prettified) | 7,708 | 3,130 | 2.46× |
| Canada (minified) | 772 | 533 | 1.45× |
| Canada (prettified) | 1,387 | 835 (n/c) | 1.66× |
| CitmCatalog (minified) | 6,678 | 2,763 | 2.42× |
| CitmCatalog (prettified) | 2,210 | 1,063 | 2.08× |
| Discord (minified) | 6,540 | 2,720 | 2.40× |
| Discord (prettified) | 6,723 | 2,769 | 2.43× |
| Github Events (minified) | 7,499 | 3,379 | 2.22× |
| Github Events (prettified) | 6,374 | 2,212 | 2.88× |
| Google Maps Response (minified) | 6,455 | 2,390 | 2.70× |
| Google Maps Response (prettified) | 8,640 | 3,694 | 2.34× |
| Instruments (minified) | 7,218 | 2,554 | 2.83× |
| Instruments (prettified) | 9,329 | 2,903 | 3.21× |
| Marine IK (minified) | 925 (n/c) | 365 | 2.53× |
| Marine IK (prettified) | 1,826 | 754 | 2.42× |
| Mesh (minified) | 875 | 538 | 1.62× |
| Mesh (prettified) | 1,275 | 894 | 1.43× |
| Semantic Scholar (minified) | 2,230 | 940 | 2.37× |
| Semantic Scholar (prettified) | 1,484 | 1,000 | 1.48× |
| Twitter (minified) | 9,679 | 3,242 | 2.99× |
| Twitter (prettified) | 4,260 | 1,062 | 4.01× |
| Update Center (minified) | 1,950 | 1,001 | 1.95× |
| Update Center (prettified) | 1,788 | 598 | 2.99× |
| Apache Builds Small (minified) | 5,134 | 1,715 | 2.99× |
| Apache Builds Small (prettified) | 5,243 | 1,963 | 2.67× |
| Canada Small (minified) | 918 | 614 | 1.50× |
| Canada Small (prettified) | 2,539 | 1,605 | 1.58× |
| CitmCatalog Small (minified) | 3,842 | 1,910 | 2.01× |
| CitmCatalog Small (prettified) | 4,711 | 2,281 | 2.07× |
| Discord Small (minified) | 4,454 | 1,997 | 2.23× |
| Discord Small (prettified) | 4,158 | 1,888 | 2.20× |
| Github Events Small (minified) | 3,782 | 1,875 | 2.02× |
| Github Events Small (prettified) | 4,173 | 1,236 | 3.38× |
| Google Maps Response Small (minified) | 5,312 | 2,068 | 2.57× |
| Google Maps Response Small (prettified) | 6,943 | 2,734 | 2.54× |
| Instruments Small (minified) | 6,394 | 2,057 | 3.11× |
| Instruments Small (prettified) | 5,223 | 1,689 | 3.09× |
| Marine IK Small (minified) | 1,386 | 528 | 2.63× |
| Marine IK Small (prettified) | 3,787 | 1,770 | 2.14× |
| Mesh Small (minified) | 924 | 508 | 1.82× |
| Mesh Small (prettified) | 1,604 | 870 | 1.84× |
| Semantic Scholar Small (minified) | 5,673 | 2,299 | 2.47× |
| Semantic Scholar Small (prettified) | 5,001 | 2,787 | 1.79× |
| Twitter Small (minified) | 4,415 | 2,316 | 1.91× |
| Twitter Small (prettified) | 3,291 | 2,039 | 1.61× |
| Update Center Small (minified) | 6,505 | 2,641 | 2.46× |
| Update Center Small (prettified) | 5,836 | 2,679 | 2.18× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 9,699 | 984 | 8,886 | 1.09× |
| Prettify | 1,341 | 1,396 | 545 | 0.96× |

### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 2,216 | 155 | 14.34× |
| Double | 304 | 214 | 1.42× |
| Int64 | 749 | 209 | 3.59× |
| String | 2,172 | 607 | 3.58× |
| Uint64 | 754 | 190 | 3.96× |
| Apache Builds (minified) | 14,525 | 4,000 | 3.63× |
| Apache Builds (prettified) | 15,530 | 4,287 | 3.62× |
| Canada (minified) | 1,326 | 674 | 1.97× |
| Canada (prettified) | 3,379 | 2,079 | 1.63× |
| CitmCatalog (minified) | 7,504 | 2,975 | 2.52× |
| CitmCatalog (prettified) | 10,030 | 3,493 | 2.87× |
| Discord (minified) | 11,862 | 3,580 | 3.31× |
| Discord (prettified) | 13,401 | 2,914 | 4.60× |
| Github Events (minified) | 12,566 | 3,409 | 3.69× |
| Github Events (prettified) | 12,556 | 2,973 | 4.22× |
| Google Maps Response (minified) | 7,580 | 2,729 | 2.78× |
| Google Maps Response (prettified) | 12,348 | 3,703 | 3.33× |
| Instruments (minified) | 13,589 | 2,770 | 4.91× |
| Instruments (prettified) | 14,909 | 3,284 | 4.54× |
| Marine IK (minified) | 1,545 | 449 | 3.44× |
| Marine IK (prettified) | 5,163 | 2,028 | 2.55× |
| Mesh (minified) | 1,457 | 653 | 2.23× |
| Mesh (prettified) | 2,505 | 1,143 | 2.19× |
| Semantic Scholar (minified) | 7,950 | 2,715 | 2.93× |
| Semantic Scholar (prettified) | 3,216 | 2,764 | 1.16× |
| Twitter (minified) | 15,135 | 3,933 | 3.85× |
| Twitter (prettified) | 7,580 | 2,917 | 2.60× |
| Update Center (minified) | 8,857 | 1,960 | 4.52× |
| Update Center (prettified) | 3,147 | 1,003 | 3.14× |
| Apache Builds Small (minified) | 5,110 | 1,947 | 2.62× |
| Apache Builds Small (prettified) | 5,550 | 2,247 | 2.47× |
| Canada Small (minified) | 1,259 | 677 | 1.86× |
| Canada Small (prettified) | 3,627 | 2,034 | 1.78× |
| CitmCatalog Small (minified) | 4,047 | 1,748 | 2.31× |
| CitmCatalog Small (prettified) | 5,819 | 2,182 | 2.67× |
| Discord Small (minified) | 5,857 | 1,848 | 3.17× |
| Discord Small (prettified) | 6,376 | 1,631 | 3.91× |
| Github Events Small (minified) | 3,685 | 1,910 | 1.93× |
| Github Events Small (prettified) | 4,588 | 1,732 | 2.65× |
| Google Maps Response Small (minified) | 5,634 | 2,244 | 2.51× |
| Google Maps Response Small (prettified) | 9,924 | 3,118 | 3.18× |
| Instruments Small (minified) | 6,202 | 1,473 | 4.21× |
| Instruments Small (prettified) | 8,177 | 1,909 | 4.28× |
| Marine IK Small (minified) | 1,729 | 581 | 2.98× |
| Marine IK Small (prettified) | 5,642 | 2,195 | 2.57× |
| Mesh Small (minified) | 1,066 | 523 | 2.04× |
| Mesh Small (prettified) | 1,995 | 952 | 2.10× |
| Semantic Scholar Small (minified) | 6,488 | 2,350 | 2.76× |
| Semantic Scholar Small (prettified) | 7,050 | 2,394 | 2.94× |
| Twitter Small (minified) | 4,413 | 1,829 | 2.41× |
| Twitter Small (prettified) | 5,117 | 1,507 | 3.40× |
| Update Center Small (minified) | 7,580 | 2,854 | 2.66× |
| Update Center Small (prettified) | 8,110 | 2,903 | 2.79× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,568 | 1,951 | 16,865 | 1.10× |
| Prettify | 4,048 | 2,743 | 1,897 | 1.48× |

### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 1,713 | 164 | 171 | 10.00× |
| Double | 334 | 228 | 276 | 1.21× |
| Int64 | 919 | 231 | 236 | 3.89× |
| String | 1,946 | 678 | 858 | 2.27× |
| Uint64 | 930 | 208 | 209 | 4.44× |
| Apache Builds (minified) | 17,530 | 4,513 | 11,510 | 1.52× |
| Apache Builds (prettified) | 17,373 | 4,532 | 476 | 3.83× |
| Canada (minified) | 1,223 | 1,072 | 1,105 | 1.11× |
| Canada (prettified) | 3,270 | 2,303 | 337 | 1.42× |
| CitmCatalog (minified) | 8,098 | 3,438 | 8,440 | 0.96× |
| CitmCatalog (prettified) | 10,531 | 3,595 | 405 | 2.93× |
| Discord (minified) | 11,770 | 4,430 | 10,481 | 1.12× |
| Discord (prettified) | 12,396 | 4,175 | 387 | 2.97× |
| Github Events (minified) | 11,969 | 5,049 | 9,777 | 1.22× |
| Github Events (prettified) | 11,214 | 3,524 | 483 | 3.18× |
| Google Maps Response (minified) | 9,124 | 2,708 | 7,837 | 1.16× |
| Google Maps Response (prettified) | 13,429 | 4,306 | 384 | 3.12× |
| Instruments (minified) | 13,813 | 3,248 | 13,226 | 1.04× |
| Instruments (prettified) | 12,648 | 3,742 | 340 | 3.38× |
| Marine IK (minified) | 1,450 | 715 | 1,043 | 1.39× |
| Marine IK (prettified) | 4,955 | 2,211 | 347 | 2.24× |
| Mesh (minified) | 1,330 | 1,082 | 1,316 | 1.01× |
| Mesh (prettified) | 2,329 | 1,747 | 242 | 1.33× |
| Semantic Scholar (minified) | 7,701 | 2,993 | 2,338 | 2.57× |
| Semantic Scholar (prettified) | 3,235 | 2,926 | 263 (n/c) | 1.11× |
| Twitter (minified) | 13,520 | 5,031 | 11,841 | 1.14× |
| Twitter (prettified) | 7,139 | 2,957 | 375 | 2.41× |
| Update Center (minified) | 8,828 | 2,231 | 5,694 | 1.55× |
| Update Center (prettified) | 3,201 | 1,031 | 356 | 3.11× |
| Apache Builds Small (minified) | 5,519 | 2,591 | 4,581 | 1.20× |
| Apache Builds Small (prettified) | 6,088 | 2,429 | 375 | 2.51× |
| Canada Small (minified) | 1,187 | 1,109 | 1,149 | 1.03× |
| Canada Small (prettified) | 3,375 | 2,483 | 349 | 1.36× |
| CitmCatalog Small (minified) | 4,294 | 2,264 | 4,288 | 1.00× |
| CitmCatalog Small (prettified) | 5,802 | 2,086 | 368 | 2.78× |
| Discord Small (minified) | 6,102 | 2,596 | 5,165 | 1.18× |
| Discord Small (prettified) | 6,617 | 1,964 | 358 | 3.37× |
| Github Events Small (minified) | 3,803 | 2,394 | 3,848 | 0.99× |
| Github Events Small (prettified) | 4,604 | 2,004 | 357 | 2.30× |
| Google Maps Response Small (minified) | 6,605 | 2,207 | 5,827 | 1.13× |
| Google Maps Response Small (prettified) | 10,595 | 3,640 | 376 | 2.91× |
| Instruments Small (minified) | 6,209 | 2,572 | 5,271 | 1.18× |
| Instruments Small (prettified) | 7,266 | 1,958 | 357 | 3.71× |
| Marine IK Small (minified) | 1,771 | 766 | 1,266 | 1.40× |
| Marine IK Small (prettified) | 5,460 | 2,369 | 394 | 2.31× |
| Mesh Small (minified) | 1,154 | 750 | 995 | 1.16× |
| Mesh Small (prettified) | 2,017 | 1,074 | 213 | 1.88× |
| Semantic Scholar Small (minified) | 5,745 | 3,248 | 5,707 | 1.01× |
| Semantic Scholar Small (prettified) | 6,175 | 2,548 | 421 | 2.42× |
| Twitter Small (minified) | 4,720 | 3,056 | 4,199 | 1.12× |
| Twitter Small (prettified) | 5,203 | 1,849 | 377 | 2.81× |
| Update Center Small (minified) | 9,088 | 3,786 | 7,325 | 1.24× |
| Update Center Small (prettified) | 8,592 | 3,174 | 510 | 2.71× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 17,061 | 1,827 | 13,704 | 1.25× |
| Prettify | 3,292 | 2,550 | 1,791 | 1.29× |

### Reused output strings

| Platform / compiler | Write tests | Jsonifier fastest | Tied | Jsonifier lost |
| --- | --- | --- | --- | --- |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 55 | 54 | 0 | 1 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 55 | 54 | 0 | 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 55 | 55 | 0 | 0 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 55 | 50 | 3 | 2 |
| **Total** | **330** | **323** | **3** | **4** |

#### Windows / MSVC 19.52 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,960 | 531 | 3.69× |
| Double | 566 | 360 | 1.57× |
| Int64 | 1,307 | 690 | 1.89× |
| String | 4,775 | 1,800 | 2.65× |
| Uint64 | 1,394 | 622 | 2.24× |
| Apache Builds (minified) | 9,910 | 5,000 | 1.98× |
| Apache Builds (prettified) | 9,360 | 3,775 | 2.48× |
| Canada (minified) | 1,192 | 831 | 1.43× |
| Canada (prettified) | 3,164 | 2,311 | 1.37× |
| CitmCatalog (minified) | 7,881 | 3,007 | 2.62× |
| CitmCatalog (prettified) | 10,216 | 5,529 | 1.85× |
| Discord (minified) | 10,017 | 2,889 | 3.47× |
| Discord (prettified) | 9,333 | 2,985 | 3.13× |
| Github Events (minified) | 10,574 | 5,084 | 2.08× |
| Github Events (prettified) | 9,376 | 4,488 | 2.09× |
| Google Maps Response (minified) | 8,360 | 2,823 | 2.96× |
| Google Maps Response (prettified) | 10,587 | 4,016 | 2.64× |
| Instruments (minified) | 13,921 | 2,829 | 4.92× |
| Instruments (prettified) | 11,858 | 3,267 | 3.63× |
| Marine IK (minified) | 1,545 | 518 | 2.98× |
| Marine IK (prettified) | 5,272 | 2,203 | 2.39× |
| Mesh (minified) | 1,375 | 809 | 1.70× |
| Mesh (prettified) | 2,123 | 1,386 | 1.53× |
| Semantic Scholar (minified) | 5,947 | 2,900 | 2.05× |
| Semantic Scholar (prettified) | 5,207 | 3,120 | 1.67× |
| Twitter (minified) | 11,910 | 4,746 | 2.51× |
| Twitter (prettified) | 5,245 | 4,858 | 1.08× |
| Update Center (minified) | 8,621 | 3,527 | 2.44× |
| Update Center (prettified) | 3,674 | 3,634 | 1.01× |
| Apache Builds Small (minified) | 9,262 | 3,618 | 2.56× |
| Apache Builds Small (prettified) | 8,998 | 3,395 | 2.65× |
| Canada Small (minified) | 1,327 | 831 | 1.60× |
| Canada Small (prettified) | 3,794 | 2,355 | 1.61× |
| CitmCatalog Small (minified) | 7,958 | 2,505 | 3.18× |
| CitmCatalog Small (prettified) | 7,311 | 4,055 | 1.80× |
| Discord Small (minified) | 8,495 | 3,282 | 2.59× |
| Discord Small (prettified) | 7,087 | 3,050 | 2.32× |
| Github Events Small (minified) | 9,581 | 3,769 | 2.54× |
| Github Events Small (prettified) | 9,445 | 3,656 | 2.58× |
| Google Maps Response Small (minified) | 8,517 | 2,746 | 3.10× |
| Google Maps Response Small (prettified) | 11,445 | 3,921 | 2.92× |
| Instruments Small (minified) | 13,225 | 2,887 | 4.58× |
| Instruments Small (prettified) | 9,977 | 3,438 | 2.90× |
| Marine IK Small (minified) | 2,189 | 729 | 3.00× |
| Marine IK Small (prettified) | 6,832 | 3,065 | 2.23× |
| Mesh Small (minified) | 1,407 | 700 | 2.01× |
| Mesh Small (prettified) | 2,547 | 1,513 | 1.68× |
| Semantic Scholar Small (minified) | 14,354 | 4,717 | 3.04× |
| Semantic Scholar Small (prettified) | 11,585 | 4,747 | 2.44× |
| Twitter Small (minified) | 8,720 | 4,370 | 2.00× |
| Twitter Small (prettified) | 6,654 | 4,130 | 1.61× |
| Update Center Small (minified) | 15,941 | 6,073 | 2.62× |
| Update Center Small (prettified) | 10,147 | 5,500 | 1.84× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 22,325 | 1,574 | 21,028 | 1.06× |
| Prettify | 4,075 | 2,713 | 1,482 | 1.50× |

#### Linux / Clang 24.0 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 4,159 | 1,027 | 4.05× |
| Double | 1,162 | 569 | 2.04× |
| Int64 | 2,369 | 1,045 | 2.27× |
| String | 8,390 | 2,531 | 3.32× |
| Uint64 | 2,357 | 917 | 2.57× |
| Apache Builds (minified) | 20,712 | 5,862 | 3.53× |
| Apache Builds (prettified) | 19,019 | 6,454 | 2.95× |
| Canada (minified) | 1,631 | 994 | 1.64× |
| Canada (prettified) | 4,485 | 3,320 | 1.35× |
| CitmCatalog (minified) | 9,507 | 4,086 | 2.33× |
| CitmCatalog (prettified) | 15,332 | 6,063 | 2.53× |
| Discord (minified) | 15,568 | 4,011 | 3.88× |
| Discord (prettified) | 17,384 | 3,497 | 4.97× |
| Github Events (minified) | 16,407 | 6,293 | 2.61× |
| Github Events (prettified) | 15,306 | 5,479 | 2.79× |
| Google Maps Response (minified) | 11,890 | 3,203 | 3.71× |
| Google Maps Response (prettified) | 17,147 | 5,203 | 3.30× |
| Instruments (minified) | 17,212 | 3,779 | 4.55× |
| Instruments (prettified) | 18,984 | 4,131 | 4.60× |
| Marine IK (minified) | 1,947 | 653 | 2.98× |
| Marine IK (prettified) | 7,676 | 3,670 | 2.09× |
| Mesh (minified) | 1,796 | 942 | 1.91× |
| Mesh (prettified) | 3,286 | 1,852 | 1.77× |
| Semantic Scholar (minified) | 10,130 (n/c) | 4,066 (n/c) | 2.49× |
| Semantic Scholar (prettified) | 7,167 | 4,184 | 1.71× |
| Twitter (minified) | 16,706 | 6,166 | 2.71× |
| Twitter (prettified) | 8,505 | 5,174 | 1.64× |
| Update Center (minified) | 11,130 | 4,582 | 2.43× |
| Update Center (prettified) | 5,324 | 4,205 | 1.27× |
| Apache Builds Small (minified) | 12,447 | 4,169 | 2.99× |
| Apache Builds Small (prettified) | 14,364 | 4,508 | 3.19× |
| Canada Small (minified) | 1,726 | 1,008 | 1.71× |
| Canada Small (prettified) | 4,968 | 3,525 | 1.41× |
| CitmCatalog Small (minified) | 10,346 | 3,155 | 3.28× |
| CitmCatalog Small (prettified) | 11,141 | 4,019 | 2.77× |
| Discord Small (minified) | 13,685 | 4,034 | 3.39× |
| Discord Small (prettified) | 14,267 | 3,583 | 3.98× |
| Github Events Small (minified) | 15,168 | 4,969 | 3.05× |
| Github Events Small (prettified) | 16,007 | 4,899 | 3.27× |
| Google Maps Response Small (minified) | 11,470 | 2,874 | 3.99× |
| Google Maps Response Small (prettified) | 18,185 | 5,443 | 3.34× |
| Instruments Small (minified) | 16,734 | 4,071 | 4.11× |
| Instruments Small (prettified) | 18,280 | 4,158 | 4.40× |
| Marine IK Small (minified) | 2,837 | 831 | 3.42× |
| Marine IK Small (prettified) | 8,836 | 4,076 | 2.17× |
| Mesh Small (minified) | 1,805 | 763 | 2.37× |
| Mesh Small (prettified) | 3,489 | 1,622 | 2.15× |
| Semantic Scholar Small (minified) | 17,708 | 5,980 | 2.96× |
| Semantic Scholar Small (prettified) | 18,195 | 4,957 | 3.67× |
| Twitter Small (minified) | 12,675 | 5,454 | 2.32× |
| Twitter Small (prettified) | 12,013 | 4,476 | 2.68× |
| Update Center Small (minified) | 22,359 | 7,362 | 3.04× |
| Update Center Small (prettified) | 22,449 | 6,143 | 3.65× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 26,221 | 2,663 | 22,659 | 1.16× |
| Prettify | 5,782 | 3,487 | 2,605 | 1.66× |

#### Linux / GCC 16.2 (EPYC 9V45, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 6,557 | 1,874 | 2,546 | 2.58× |
| Double | 1,119 | 692 | 706 | 1.58× |
| Int64 | 3,407 | 1,778 | 2,512 | 1.36× |
| String | 8,182 | 4,097 | 4,631 | 1.77× |
| Uint64 | 4,057 | 1,774 | 2,550 | 1.59× |
| Apache Builds (minified) | 25,446 | 6,605 | 16,828 | 1.51× |
| Apache Builds (prettified) | 23,434 | 6,270 | 571 | 3.74× |
| Canada (minified) | 1,523 | 1,310 | 1,183 | 1.16× |
| Canada (prettified) | 4,334 | 3,268 | 402 | 1.33× |
| CitmCatalog (minified) | 9,751 | 4,219 | 9,904 | 0.98× |
| CitmCatalog (prettified) | 15,844 | 5,099 | 554 (n/c) | 3.11× |
| Discord (minified) | 15,683 | 5,669 | 13,841 | 1.13× |
| Discord (prettified) | 16,376 | 5,543 | 546 | 2.95× |
| Github Events (minified) | 14,005 | 7,870 | 12,417 | 1.13× |
| Github Events (prettified) | 14,677 | 5,919 | 657 | 2.48× |
| Google Maps Response (minified) | 15,469 | 3,780 | 12,686 | 1.22× |
| Google Maps Response (prettified) | 22,879 | 5,863 | 559 | 3.90× |
| Instruments (minified) | 17,093 | 2,401 | 16,886 | 1.01× |
| Instruments (prettified) | 19,874 | 4,175 | 499 | 4.76× |
| Marine IK (minified) | 1,863 | 912 | 1,043 | 1.79× |
| Marine IK (prettified) | 7,176 | 3,568 | 371 | 2.01× |
| Mesh (minified) | 1,660 | 1,337 | 1,434 | 1.16× |
| Mesh (prettified) | 2,858 | 2,274 | 281 | 1.26× |
| Semantic Scholar (minified) | 8,064 | 4,357 | 6,708 (n/c) | 1.20× |
| Semantic Scholar (prettified) | 5,796 (n/c) | 3,671 | 264 | 1.58× |
| Twitter (minified) | 15,782 | 6,089 | 11,944 | 1.32× |
| Twitter (prettified) | 7,546 | 4,934 | 587 | 1.53× |
| Update Center (minified) | 12,465 | 5,085 | 11,066 | 1.13× |
| Update Center (prettified) | 5,955 | 4,874 | 473 | 1.22× |
| Apache Builds Small (minified) | 14,617 | 4,449 | 11,104 | 1.32× |
| Apache Builds Small (prettified) | 16,451 | 4,628 | 531 | 3.55× |
| Canada Small (minified) | 1,653 | 1,488 | 1,321 | 1.11× |
| Canada Small (prettified) | 4,673 | 3,586 | 455 | 1.30× |
| CitmCatalog Small (minified) | 9,847 | 2,918 | 9,379 | 1.05× |
| CitmCatalog Small (prettified) | 11,492 | 3,709 | 518 | 3.10× |
| Discord Small (minified) | 14,744 | 4,388 | 9,807 | 1.50× |
| Discord Small (prettified) | 13,131 | 4,216 | 518 | 3.11× |
| Github Events Small (minified) | 15,234 | 6,496 | 13,676 | 1.11× |
| Github Events Small (prettified) | 17,301 | 5,365 | 576 | 3.22× |
| Google Maps Response Small (minified) | 13,911 | 3,738 | 12,108 | 1.15× |
| Google Maps Response Small (prettified) | 21,942 | 6,066 | 549 | 3.62× |
| Instruments Small (minified) | 17,163 | 2,054 | 13,369 | 1.28× |
| Instruments Small (prettified) | 15,155 | 3,637 | 495 | 4.17× |
| Marine IK Small (minified) | 2,700 | 1,048 | 1,490 | 1.81× |
| Marine IK Small (prettified) | 8,246 | 3,650 | 529 | 2.26× |
| Mesh Small (minified) | 1,715 | 1,025 | 1,317 | 1.30× |
| Mesh Small (prettified) | 3,258 | 1,993 | 303 | 1.63× |
| Semantic Scholar Small (minified) | 17,664 | 6,875 | 16,346 | 1.08× |
| Semantic Scholar Small (prettified) | 17,045 | 5,734 | 592 | 2.97× |
| Twitter Small (minified) | 14,271 | 5,343 | 11,445 | 1.25× |
| Twitter Small (prettified) | 10,822 | 4,475 | 593 | 2.42× |
| Update Center Small (minified) | 23,899 | 8,595 | 20,198 | 1.18× |
| Update Center Small (prettified) | 22,972 | 7,250 | 709 | 3.17× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 25,722 | 2,419 | 16,458 | 1.56× |
| Prettify | 4,930 | 3,099 | 2,686 | 1.59× |

#### Windows / MSVC 19.52 (Xeon 8573C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 1,523 | 398 | 3.83× |
| Double | 710 | 291 | 2.44× |
| Int64 | 1,019 | 319 | 3.19× |
| String | 3,794 | 1,122 | 3.38× |
| Uint64 | 1,151 | 300 | 3.84× |
| Apache Builds (minified) | 8,146 | 3,061 | 2.66× |
| Apache Builds (prettified) | 7,936 | 3,437 | 2.31× |
| Canada (minified) | 1,019 | 747 | 1.36× |
| Canada (prettified) | 2,776 | 2,076 | 1.34× |
| CitmCatalog (minified) | 6,700 | 3,091 | 2.17× |
| CitmCatalog (prettified) | 7,631 | 4,472 | 1.71× |
| Discord (minified) | 7,297 | 3,397 | 2.15× |
| Discord (prettified) | 7,144 | 3,037 | 2.35× |
| Github Events (minified) | 8,014 | 3,332 | 2.41× |
| Github Events (prettified) | 6,218 | 2,665 | 2.33× |
| Google Maps Response (minified) | 7,052 | 1,601 | 4.40× |
| Google Maps Response (prettified) | 9,526 | 4,058 | 2.35× |
| Instruments (minified) | 8,495 | 3,032 | 2.80× |
| Instruments (prettified) | 9,252 | 3,200 | 2.89× |
| Marine IK (minified) | 1,243 | 481 | 2.58× |
| Marine IK (prettified) | 4,194 | 2,198 | 1.91× |
| Mesh (minified) | 1,225 | 661 (n/c) | 1.85× |
| Mesh (prettified) | 1,980 | 1,325 | 1.49× |
| Semantic Scholar (minified) | 5,697 | 3,037 | 1.88× |
| Semantic Scholar (prettified) | 5,017 | 3,079 | 1.63× |
| Twitter (minified) | 9,725 | 3,761 | 2.59× |
| Twitter (prettified) | 4,298 | 2,131 | 2.02× |
| Update Center (minified) | 7,135 | 2,147 | 3.32× |
| Update Center (prettified) | 1,897 | 2,134 | 0.89× |
| Apache Builds Small (minified) | 6,154 | 1,499 | 4.10× |
| Apache Builds Small (prettified) | 6,095 | 2,524 | 2.41× |
| Canada Small (minified) | 950 | 690 | 1.38× |
| Canada Small (prettified) | 2,661 | 1,974 | 1.35× |
| CitmCatalog Small (minified) | 4,957 | 2,353 | 2.11× |
| CitmCatalog Small (prettified) | 5,168 | 2,692 | 1.92× |
| Discord Small (minified) | 5,825 | 2,746 | 2.12× |
| Discord Small (prettified) | 4,570 | 2,136 | 2.14× |
| Github Events Small (minified) | 6,898 | 3,114 | 2.22× |
| Github Events Small (prettified) | 5,948 | 2,827 | 2.10× |
| Google Maps Response Small (minified) | 5,686 | 2,388 | 2.38× |
| Google Maps Response Small (prettified) | 4,012 | 3,492 | 1.15× |
| Instruments Small (minified) | 8,080 | 2,457 (n/c) | 3.29× |
| Instruments Small (prettified) | 3,453 | 2,149 (n/c) | 1.61× |
| Marine IK Small (minified) | 1,562 | 555 | 2.82× |
| Marine IK Small (prettified) | 3,889 | 2,033 | 1.91× |
| Mesh Small (minified) | 1,097 | 571 | 1.92× |
| Mesh Small (prettified) | 1,745 | 883 | 1.98× |
| Semantic Scholar Small (minified) | 8,735 | 3,636 | 2.40× |
| Semantic Scholar Small (prettified) | 6,638 | 3,342 | 1.99× |
| Twitter Small (minified) | 6,926 | 3,311 | 2.09× |
| Twitter Small (prettified) | 4,241 | 2,406 | 1.76× |
| Update Center Small (minified) | 9,261 | 4,346 | 2.13× |
| Update Center Small (prettified) | 7,718 | 3,658 | 2.11× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 13,398 | 1,029 | 11,847 | 1.13× |
| Prettify | 2,353 | 1,472 | 572 | 1.60× |

#### Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | Lead |
| --- | --- | --- | --- |
| Bool | 4,946 | 685 | 7.23× |
| Double | 1,035 | 479 | 2.16× |
| Int64 | 1,825 | 755 | 2.42× |
| String | 5,577 | 1,641 | 3.40× |
| Uint64 | 1,672 | 683 | 2.45× |
| Apache Builds (minified) | 15,044 | 4,628 | 3.25× |
| Apache Builds (prettified) | 15,807 | 4,789 | 3.30× |
| Canada (minified) | 1,331 | 701 | 1.90× |
| Canada (prettified) | 3,451 | 2,522 | 1.37× |
| CitmCatalog (minified) | 7,578 | 3,619 | 2.09× |
| CitmCatalog (prettified) | 11,275 | 4,937 | 2.28× |
| Discord (minified) | 12,375 | 3,965 | 3.12× |
| Discord (prettified) | 13,913 | 3,202 | 4.34× |
| Github Events (minified) | 12,740 | 3,870 | 3.29× |
| Github Events (prettified) | 13,101 | 3,272 | 4.00× |
| Google Maps Response (minified) | 8,556 | 3,126 | 2.74× |
| Google Maps Response (prettified) | 12,948 | 4,065 | 3.19× |
| Instruments (minified) | 14,040 | 2,731 | 5.14× |
| Instruments (prettified) | 15,133 | 3,700 | 4.09× |
| Marine IK (minified) | 1,545 | 456 | 3.38× |
| Marine IK (prettified) | 5,219 | 2,713 | 1.92× |
| Mesh (minified) | 1,462 | 689 | 2.12× |
| Mesh (prettified) | 2,517 | 1,205 | 2.09× |
| Semantic Scholar (minified) | 7,960 | 3,866 | 2.06× |
| Semantic Scholar (prettified) | 6,880 | 3,807 | 1.81× |
| Twitter (minified) | 15,161 | 4,452 | 3.41× |
| Twitter (prettified) | 7,573 | 4,060 | 1.87× |
| Update Center (minified) | 8,960 | 2,600 | 3.45× |
| Update Center (prettified) | 3,137 | 2,911 | 1.08× |
| Apache Builds Small (minified) | 7,388 | 2,228 | 3.32× |
| Apache Builds Small (prettified) | 7,978 | 2,758 | 2.89× |
| Canada Small (minified) | 1,306 | 711 | 1.84× |
| Canada Small (prettified) | 3,852 | 2,282 | 1.69× |
| CitmCatalog Small (minified) | 5,016 | 2,035 | 2.46× |
| CitmCatalog Small (prettified) | 6,755 | 2,451 | 2.76× |
| Discord Small (minified) | 6,909 | 1,960 | 3.52× |
| Discord Small (prettified) | 7,681 | 1,797 | 4.28× |
| Github Events Small (minified) | 5,185 | 2,221 | 2.33× |
| Github Events Small (prettified) | 6,103 | 2,143 | 2.85× |
| Google Maps Response Small (minified) | 7,217 | 2,527 | 2.86× |
| Google Maps Response Small (prettified) | 11,552 | 3,734 | 3.09× |
| Instruments Small (minified) | 7,704 | 1,580 | 4.87× |
| Instruments Small (prettified) | 9,765 | 2,036 | 4.80× |
| Marine IK Small (minified) | 1,837 | 614 | 2.99× |
| Marine IK Small (prettified) | 5,865 | 2,626 | 2.23× |
| Mesh Small (minified) | 1,247 | 561 | 2.22× |
| Mesh Small (prettified) | 2,365 | 1,017 | 2.33× |
| Semantic Scholar Small (minified) | 8,750 | 2,896 | 3.02× |
| Semantic Scholar Small (prettified) | 9,360 | 2,630 | 3.56× |
| Twitter Small (minified) | 5,677 | 2,239 | 2.54× |
| Twitter Small (prettified) | 6,270 | 2,051 | 3.06× |
| Update Center Small (minified) | 10,724 | 3,706 | 2.89× |
| Update Center Small (prettified) | 10,246 | 3,786 | 2.71× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 18,695 | 1,961 | 17,462 | 1.07× |
| Prettify | 4,049 | 2,745 | 1,833 | 1.48× |

#### Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)

| Test | Jsonifier | Glaze | simdjson (reflection) | Lead |
| --- | --- | --- | --- | --- |
| Bool | 4,394 | 754 | 1,660 | 2.65× |
| Double | 961 | 545 | 639 | 1.50× |
| Int64 | 2,529 | 939 | 1,816 | 1.39× |
| String | 5,093 | 2,631 | 3,433 | 1.48× |
| Uint64 | 2,375 | 880 | 1,785 | 1.33× |
| Apache Builds (minified) | 18,546 | 5,241 | 11,158 | 1.66× |
| Apache Builds (prettified) | 17,876 | 5,021 | 469 | 3.56× |
| Canada (minified) | 1,223 | 1,138 | 1,097 | 1.08× |
| Canada (prettified) | 3,310 | 2,877 | 322 | 1.15× |
| CitmCatalog (minified) | 8,190 | 4,189 | 8,128 | 1.01× |
| CitmCatalog (prettified) | 11,678 | 5,256 | 404 | 2.22× |
| Discord (minified) | 12,283 | 4,940 | 10,835 | 1.13× |
| Discord (prettified) | 12,554 | 4,933 | 393 | 2.54× |
| Github Events (minified) | 12,405 | 5,991 | 10,216 | 1.21× |
| Github Events (prettified) | 11,533 | 4,302 | 483 | 2.68× |
| Google Maps Response (minified) | 10,674 | 3,077 | 8,789 | 1.21× |
| Google Maps Response (prettified) | 15,039 | 4,966 | 384 | 3.03× |
| Instruments (minified) | 13,904 | 3,756 | 13,596 | 1.02× |
| Instruments (prettified) | 12,833 | 4,218 | 340 | 3.04× |
| Marine IK (minified) | 1,451 | 758 | 1,040 | 1.39× |
| Marine IK (prettified) | 5,003 | 3,022 | 322 | 1.66× |
| Mesh (minified) | 1,347 | 1,155 | 1,323 | 1.02× |
| Mesh (prettified) | 2,339 | 1,923 | 240 | 1.22× |
| Semantic Scholar (minified) | 7,700 | 4,488 | 5,419 | 1.42× |
| Semantic Scholar (prettified) | 6,488 | 4,079 | 282 | 1.59× |
| Twitter (minified) | 13,825 | 6,351 | 12,120 | 1.14× |
| Twitter (prettified) | 7,150 | 4,033 | 370 | 1.77× |
| Update Center (minified) | 8,959 | 3,008 | 5,847 | 1.53× |
| Update Center (prettified) | 3,209 | 3,096 | 353 | 1.04× |
| Apache Builds Small (minified) | 7,698 | 3,215 | 5,972 | 1.29× |
| Apache Builds Small (prettified) | 7,519 | 2,806 | 378 | 2.68× |
| Canada Small (minified) | 1,213 | 1,209 | 1,222 | 0.99× |
| Canada Small (prettified) | 3,512 | 2,954 | 345 | 1.19× |
| CitmCatalog Small (minified) | 5,350 | 2,788 | 5,454 | 0.98× |
| CitmCatalog Small (prettified) | 6,609 | 2,286 | 364 | 2.89× |
| Discord Small (minified) | 7,424 | 3,385 | 6,096 | 1.22× |
| Discord Small (prettified) | 7,597 | 2,213 | 357 | 3.43× |
| Github Events Small (minified) | 5,376 | 3,761 | 5,250 | 1.02× |
| Github Events Small (prettified) | 6,210 | 2,678 | 367 | 2.32× |
| Google Maps Response Small (minified) | 8,839 | 2,460 | 7,582 | 1.17× |
| Google Maps Response Small (prettified) | 12,399 | 4,558 | 377 | 2.72× |
| Instruments Small (minified) | 7,782 | 3,096 | 6,534 | 1.19× |
| Instruments Small (prettified) | 8,252 | 2,146 | 356 | 3.85× |
| Marine IK Small (minified) | 1,856 | 928 | 1,302 | 1.43× |
| Marine IK Small (prettified) | 5,535 | 2,714 | 390 | 2.04× |
| Mesh Small (minified) | 1,305 | 842 | 1,123 | 1.16× |
| Mesh Small (prettified) | 2,201 | 1,238 | 224 | 1.78× |
| Semantic Scholar Small (minified) | 7,018 (n/c) | 4,776 | 7,723 | 0.91× |
| Semantic Scholar Small (prettified) | 8,077 | 3,175 | 443 | 2.54× |
| Twitter Small (minified) | 5,561 | 4,204 | 5,268 | 1.06× |
| Twitter Small (prettified) | 6,293 | 2,162 | 381 | 2.91× |
| Update Center Small (minified) | 9,939 | 5,756 | 9,723 | 1.02× |
| Update Center Small (prettified) | 10,426 | 3,939 | 511 | 2.65× |

| Reformatting test | Jsonifier | Glaze | simdjson (ondemand) | Lead |
| --- | --- | --- | --- | --- |
| Minify | 17,266 | 1,851 | 14,189 | 1.22× |
| Prettify | 3,244 | 2,537 | 1,795 | 1.28× |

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

Freshly allocated, Jsonifier runs String at 980 MiB/s under Windows / MSVC (2.29× Glaze's 428), 3,233 and 2,960 MiB/s on Linux / Clang and Linux / GCC (3.90× and 3.04×), and 1,230 and 1,282 MiB/s on macOS / GCC and macOS / Clang (2.45× and 2.93×). With the string reused the spread narrows: 5,336 MiB/s on Windows / MSVC (3.21×), 8,780 and 7,217 MiB/s on Linux / Clang and Linux / GCC (4.17× and 2.07×), and 5,893 and 4,629 MiB/s on macOS / GCC and macOS / Clang (2.18× and 2.51×).

So much of the freshly allocated gap sits in the allocation and release of the output string, which the reused run removes. What remains within one machine is a compiler or operating-system effect rather than an instruction-set one, since Windows and Linux run the same AVX2 code on the same CPU. That is an inference from the two runs, not a profile. Two features of the general loop are candidates for what remains across machines:

- Each block stops at its first escapable byte, writes that one escape, and reloads from the next byte. A string dense in escapes therefore pays one vector load per escape.
- Finding the first escapable byte needs a byte-mask extraction (`opBitMaskRaw`). x86 has a single instruction for this; NEON has to emulate it.

Neither has been isolated.

### Does simdjson's writer win doubles on GCC?

No, not in this sweep. Jsonifier and the reflection writer write the same 1,997 bytes, so MiB/s and per-call time agree. On Linux / GCC Jsonifier leads it by 1.14× freshly allocated (442 vs 386 MiB/s, 4,304 vs 4,928 ns) and 1.46× reused (1,403 vs 958 MiB/s); on macOS / GCC by 1.30× (328 vs 253 MiB/s, 5,798 vs 7,533 ns) and 1.33× (1,152 vs 867 MiB/s). It also leads it on both AVX-512 GCC builds in both runs, by 1.21× to 1.58×. Jsonifier beats Glaze on Double on every build in both runs.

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
