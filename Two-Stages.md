# Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier

*[Nihilai Collective](https://nihilai-collective.net)*  
*Jsonifier, December 2026*  

---

## Abstract

This paper is about the divergences between the stage-1 + stage-2 JSON parsing pipeline that was created in 2019 [1] by simdjson, and Jsonifier's "fused" pipeline. Jsonifier treats the stage-1 + stage-2 pipeline as one possibly superior regime, in certain cases, while asserting that the fused, or scalar structural iteration, pipeline is often superior in other contexts.

With both pipelines compiled into one binary, the fused one wins 207 of 240 full parses on five AVX2 and NEON builds, and 237 of 288 on six AVX-512 builds. When only some of the members are read, it wins 136 of 144 tests on AVX2, 64 of 96 on NEON and 188 of 288 on AVX-512. The two-stage pipeline does best on prettified, number-heavy documents on x86. The companion paper *Batched Drain, Fused Scan* [3] covers stage 1 itself.

---

## 1. Background: the canonical two-stage model

In simdjson [1, 2], stage-1 operates on the entire JSON document to identify structural characters, as a collection of offsets into the original string. Stage-2 then walks over these offsets, and where requested, converts the string data into concrete data structures.

The downside is that you wind up touching the memory location of every single byte of the values you parse twice - once when finding the structural characters, and again while validating/parsing into the final data structures.

## 2. The Jsonifier position: pay for the tape only when the tape pays for you

What our parser does when encountering the next key is look for the constexpr-defined pointer-to-data-member, by either checking against the next expected member, when using `knownOrder`, or by running a hashmap search for that member's index. We decided to try parsing this way when we saw that the benchmarks ran faster using this "direct-to-memory" location method, after discovering it in the Glaze library [6] and experimenting with it.

Jsonifier typically defaults to the fused path, unless you specify `partialRead == true` in the `parse_options`, in which case it runs the two-stage path.

It seems to be that running the tape/two-stage method, when parsing in a schema-aware context, is more efficient for parsing some prettified, number-heavy documents, primarily on x86 architectures.

### 2.1 Method: both paths in one binary

We put both paths in one binary so we could get measurements from within the same environment, to maximize consistency. They run back to back on each test, along with simdjson and Glaze, and the only difference between the two calls is `partialRead`.

We wanted to test for both new and reused objects, because we wanted to ensure that we were as performant as possible in as many reasonably realistic parsing contexts as there are. The same goes for the small copies of each document. With new ("freshly allocated") objects, the time includes allocating and freeing the memory. Reused objects are cleared off the clock and keep their capacity, so that only the parsing is timed.

A number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie between two or more contenders. Results that did not converge still count in the rankings, and are marked n/c in the tables. Most of those are on the M1.

The setup for §2.2 to §2.7:

- **Sweep:** [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [5], December 29 and 30, 2026.
- **Versions:** Jsonifier [d95b7fa](https://github.com/nihilai-collective/jsonifier/commit/d95b7fa), simdjson [3473141](https://github.com/simdjson/simdjson/commit/347314131), Glaze [ee58258](https://github.com/stephenberry/glaze/commit/ee58258b) and BenchmarkSuite [58bec3d](https://github.com/nihilai-collective/benchmarksuite/commit/58bec3d).
- **Machines:** an i9-14900KF for Windows and Linux, and a virtualized Apple M1 on CI for macOS. §2.8 lists the AVX-512 ones, which also ran on CI.
- **Tests:** twelve JSON documents, minified and prettified, "Small" copies of each (at most 5 KiB minified), and five POD-type tests (arrays of only Bool, Double, Int64, String or Uint64). That makes 53 tests with new objects, and 49 with reused ones, which only keep String of the POD types. The partial-reading (§2.6) and validation (§2.7) tests are separate.
- **Rules:** on full parses, every library parses fully into the target data structures and validates UTF-8. Every library gets the keys in document order, and reuses its parser.
- **Limits:** epochs start at 100 iterations, and stop at 5 seconds or 100,000 iterations. A result converges with an RSE below 5% and a mean shift below 2.5%. A tie is p ≥ 0.05, two-sided, between the two libraries or paths that a column names.
- **Names in the sweep:** "jsonifier" is the fused path, "jsonifier (two-stage)" is the two-stage path, and "simdjson (ondemand)" is what we compare against, unless a section says otherwise. The two-stage path is not registered on the five POD-type tests.

### 2.2 Fused against two-stage

Ranked head to head on the 240 corpus tests, the fused path wins 207, 13 are statistical ties, and the two-stage path wins 20:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 42 | 0 | 6 | 48 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 33 | 10 | 5 | 25 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 42 | 3 | 3 | 23 of 48 |
| **Aggregate** | **207** | **13** | **20** | **192 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 12 / 0 / 0 | 24 / 0 / 0 | 20 / 3 / 1 |
| Prettified corpus documents | 9 / 0 / 3 | 22 / 0 / 2 | 17 / 4 / 3 |
| Small minified documents | 12 / 0 / 0 | 24 / 0 / 0 | 19 / 4 / 1 |
| Small prettified documents | 9 / 0 / 3 | 20 / 0 / 4 | 19 / 2 / 3 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 51 / 1 / 1 | 49 / 2 / 2 |
| macOS / Clang 23.1 (Apple M1, NEON) | 52 / 1 / 0 | 51 / 1 / 1 |
| **Aggregate** | **262 / 2 / 1** | **259 / 3 / 3** |

**Reused objects.** With the target object held across iterations:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 41 | 3 | 4 | 46 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 44 | 2 | 2 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 42 | 2 | 4 | 24 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 42 | 3 | 3 | 24 of 48 |
| **Aggregate** | **214** | **10** | **16** | **190 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 12 / 0 / 0 | 24 / 0 / 0 | 24 / 0 / 0 |
| Prettified corpus documents | 9 / 1 / 2 | 21 / 2 / 1 | 20 / 4 / 0 |
| Small minified documents | 12 / 0 / 0 | 24 / 0 / 0 | 22 / 1 / 1 |
| Small prettified documents | 8 / 2 / 2 | 20 / 0 / 4 | 18 / 0 / 6 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 49 / 0 / 0 | 48 / 0 / 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 47 / 1 / 1 | 46 / 0 / 3 |
| macOS / Clang 23.1 (Apple M1, NEON) | 47 / 2 / 0 | 46 / 2 / 1 |
| **Aggregate** | **241 / 3 / 1** | **238 / 2 / 5** |

With objects reused, across the 240 corpus tests the fused path wins 214, ties 10 and loses 16 to the two-stage path. On x86 it wins all 72 minified documents and 58 of the 72 prettified ones, with 5 ties. On the M1 it wins 46 of 48 minified and 38 of 48 prettified. Against simdjson, the faster Jsonifier path wins 241 of 245, ties 3 and loses 1, prettified Github Events on macOS/GCC; the fused path alone wins 238, ties 2 and loses 5, four of them on the M1.

### 2.3 Per-test results

Throughput is in MiB/s. "Faster Jsonifier path" is the Welch's t-test verdict between the two Jsonifier paths, "Best Jsonifier path vs simdjson" is the verdict for whichever of the two has the higher throughput. Ratios here and in §2.4 are computed from unrounded throughput, so one recomputed from the rounded columns can differ in the last digit.

#### Freshly allocated objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,878 | n/a | 407 | n/a | n/a | Win |
| Double (POD) | 732 | n/a | 389 | n/a | n/a | Win |
| Int64 (POD) | 646 | n/a | 239 | n/a | n/a | Win |
| String (POD) | 1,044 | n/a | 804 | n/a | n/a | Win |
| Uint64 (POD) | 678 | n/a | 244 | n/a | n/a | Win |
| Apache Builds (minified) | 1,010 | 892 | 785 | 1.13× | Fused | Win |
| Apache Builds (prettified) | 1,204 | 989 | 971 | 1.22× | Fused | Win |
| Canada (minified) | 636 | 583 | 419 | 1.09× | Fused | Win |
| Canada (prettified) | 1,365 | 1,400 | 968 | 0.97× | Two-stage | Win |
| CitmCatalog (minified) | 1,432 | 1,057 | 611 | 1.36× | Fused | Win |
| CitmCatalog (prettified) | 2,371 | 2,272 | 1,272 | 1.04× | Fused | Win |
| Discord (minified) | 1,342 | 1,011 | 718 | 1.33× | Fused | Win |
| Discord (prettified) | 1,646 | 1,492 | 1,104 | 1.10× | Fused | Win |
| Github Events (minified) | 1,064 | 910 | 717 | 1.17× | Fused | Win |
| Github Events (prettified) | 1,033 | 936 | 753 | 1.10× | Fused | Win |
| Google Maps Response (minified) | 1,648 | 1,149 | 624 | 1.43× | Fused | Win |
| Google Maps Response (prettified) | 2,796 | 2,247 | 1,270 | 1.24× | Fused | Win |
| Instruments (minified) | 2,147 | 1,413 | 837 | 1.52× | Fused | Win |
| Instruments (prettified) | 2,921 | 2,231 | 1,456 | 1.31× | Fused | Win |
| Marine IK (minified) | 647 | 568 | 353 | 1.14× | Fused | Win |
| Marine IK (prettified) | 1,791 | 2,103 | 1,357 | 0.85× | Two-stage | Win |
| Mesh (minified) | 1,172 | 1,025 | 897 | 1.14× | Fused | Win |
| Mesh (prettified) | 1,446 | 1,714 | 1,424 | 0.84× | Two-stage | Win |
| Semantic Scholar (minified) | 879 | 700 | 633 | 1.26× | Fused | Win |
| Semantic Scholar (prettified) | 957 | 805 | 791 | 1.19× | Fused | Win |
| Twitter (minified) | 1,391 | 1,080 | 898 | 1.29× | Fused | Win |
| Twitter (prettified) | 1,575 | 1,414 | 1,160 | 1.11× | Fused | Win |
| Update Center (minified) | 735 | 612 | 546 | 1.20× | Fused | Win |
| Update Center (prettified) | 978 | 836 | 755 | 1.17× | Fused | Win |
| Apache Builds Small (minified) | 1,404 | 1,184 | 801 | 1.19× | Fused | Win |
| Apache Builds Small (prettified) | 1,659 | 1,416 | 1,012 | 1.17× | Fused | Win |
| Canada Small (minified) | 654 | 618 | 387 | 1.06× | Fused | Win |
| Canada Small (prettified) | 1,309 | 1,436 | 879 | 0.91× | Two-stage | Win |
| CitmCatalog Small (minified) | 875 | 715 | 478 | 1.22× | Fused | Win |
| CitmCatalog Small (prettified) | 1,329 | 1,261 | 848 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,384 | 1,073 | 755 | 1.29× | Fused | Win |
| Discord Small (prettified) | 1,555 | 1,347 | 1,006 | 1.15× | Fused | Win |
| Github Events Small (minified) | 1,289 | 1,021 | 726 | 1.26× | Fused | Win |
| Github Events Small (prettified) | 1,437 | 1,212 | 921 | 1.19× | Fused | Win |
| Google Maps Response Small (minified) | 1,413 | 1,036 | 604 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 2,448 | 2,001 | 1,252 | 1.22× | Fused | Win |
| Instruments Small (minified) | 2,454 | 1,500 | 886 | 1.64× | Fused | Win |
| Instruments Small (prettified) | 2,859 | 2,323 | 1,439 | 1.23× | Fused | Win |
| Marine IK Small (minified) | 551 | 468 | 320 | 1.18× | Fused | Win |
| Marine IK Small (prettified) | 1,463 | 1,741 | 1,207 | 0.84× | Two-stage | Win |
| Mesh Small (minified) | 733 | 661 | 359 | 1.11× | Fused | Win |
| Mesh Small (prettified) | 1,032 | 1,145 | 614 | 0.90× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,718 | 1,357 | 932 | 1.27× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,875 | 1,593 | 1,106 | 1.18× | Fused | Win |
| Twitter Small (minified) | 1,995 | 1,441 | 1,353 | 1.38× | Fused | Win |
| Twitter Small (prettified) | 2,022 | 1,791 | 1,814 | 1.13× | Fused | Win |
| Update Center Small (minified) | 1,476 | 1,257 | 1,205 | 1.17× | Fused | Win |
| Update Center Small (prettified) | 1,516 | 1,360 | 1,400 | 1.11× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,852 | n/a | 573 | n/a | n/a | Win |
| Double (POD) | 883 | n/a | 505 | n/a | n/a | Win |
| Int64 (POD) | 753 | n/a | 295 | n/a | n/a | Win |
| String (POD) | 1,829 | n/a | 1,559 | n/a | n/a | Win |
| Uint64 (POD) | 832 | n/a | 299 | n/a | n/a | Win |
| Apache Builds (minified) | 1,775 | 1,206 | 1,401 | 1.47× | Fused | Win |
| Apache Builds (prettified) | 2,140 | 1,453 | 1,798 | 1.47× | Fused | Win |
| Canada (minified) | 1,048 | 959 | 834 | 1.09× | Fused | Win |
| Canada (prettified) | 2,173 | 2,085 | 1,897 | 1.04× | Fused | Win |
| CitmCatalog (minified) | 2,113 | 1,629 | 1,359 | 1.30× | Fused | Win |
| CitmCatalog (prettified) | 3,596 | 3,299 | 2,842 | 1.09× | Fused | Win |
| Discord (minified) | 2,436 | 1,800 | 1,489 | 1.35× | Fused | Win |
| Discord (prettified) | 3,028 | 2,439 | 2,148 | 1.24× | Fused | Win |
| Github Events (minified) | 2,114 | 1,710 | 1,734 | 1.24× | Fused | Win |
| Github Events (prettified) | 2,421 | 1,961 | 2,094 | 1.23× | Fused | Win |
| Google Maps Response (minified) | 2,752 | 1,709 | 1,336 | 1.61× | Fused | Win |
| Google Maps Response (prettified) | 4,293 | 3,046 | 2,696 | 1.41× | Fused | Win |
| Instruments (minified) | 2,456 | 2,056 | 1,781 | 1.19× | Fused | Win |
| Instruments (prettified) | 3,683 | 3,135 | 2,864 | 1.18× | Fused | Win |
| Marine IK (minified) | 915 | 764 | 644 | 1.20× | Fused | Win |
| Marine IK (prettified) | 2,609 | 2,638 | 2,314 | 0.99× | Two-stage | Win |
| Mesh (minified) | 1,593 | 1,368 | 1,197 | 1.16× | Fused | Win |
| Mesh (prettified) | 2,201 | 2,187 | 1,898 | 1.01× | Fused | Win |
| Semantic Scholar (minified) | 1,743 | 1,369 | 1,326 | 1.27× | Fused | Win |
| Semantic Scholar (prettified) | 1,989 | 1,555 | 1,565 | 1.28× | Fused | Win |
| Twitter (minified) | 2,087 | 1,729 | 1,689 | 1.21× | Fused | Win |
| Twitter (prettified) | 2,632 | 2,173 | 2,201 | 1.21× | Fused | Win |
| Update Center (minified) | 1,297 | 961 | 930 | 1.35× | Fused | Win |
| Update Center (prettified) | 1,527 | 1,194 | 1,205 | 1.28× | Fused | Win |
| Apache Builds Small (minified) | 3,037 | 2,062 | 1,890 | 1.47× | Fused | Win |
| Apache Builds Small (prettified) | 3,213 | 2,414 | 2,335 | 1.33× | Fused | Win |
| Canada Small (minified) | 1,060 | 968 | 795 | 1.09× | Fused | Win |
| Canada Small (prettified) | 2,200 | 2,121 | 1,817 | 1.04× | Fused | Win |
| CitmCatalog Small (minified) | 1,730 | 1,398 | 1,201 | 1.24× | Fused | Win |
| CitmCatalog Small (prettified) | 2,539 | 2,236 | 2,083 | 1.14× | Fused | Win |
| Discord Small (minified) | 2,241 | 1,742 | 1,460 | 1.29× | Fused | Win |
| Discord Small (prettified) | 2,688 | 2,195 | 1,943 | 1.22× | Fused | Win |
| Github Events Small (minified) | 2,273 | 1,760 | 1,792 | 1.29× | Fused | Win |
| Github Events Small (prettified) | 2,586 | 2,059 | 2,196 | 1.26× | Fused | Win |
| Google Maps Response Small (minified) | 2,641 | 1,633 | 1,339 | 1.62× | Fused | Win |
| Google Maps Response Small (prettified) | 4,038 | 2,904 | 2,637 | 1.39× | Fused | Win |
| Instruments Small (minified) | 2,563 | 2,037 | 1,615 | 1.26× | Fused | Win |
| Instruments Small (prettified) | 3,825 | 3,093 | 2,576 | 1.24× | Fused | Win |
| Marine IK Small (minified) | 959 | 831 | 583 | 1.15× | Fused | Win |
| Marine IK Small (prettified) | 2,517 | 2,950 | 2,127 | 0.85× | Two-stage | Win |
| Mesh Small (minified) | 1,115 | 997 | 742 | 1.12× | Fused | Win |
| Mesh Small (prettified) | 1,673 | 1,758 | 1,289 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,899 | 2,175 | 1,982 | 1.33× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,260 | 2,550 | 2,388 | 1.28× | Fused | Win |
| Twitter Small (minified) | 2,897 | 2,360 | 2,209 | 1.23× | Fused | Win |
| Twitter Small (prettified) | 3,530 | 2,845 | 2,781 | 1.24× | Fused | Win |
| Update Center Small (minified) | 3,794 | 2,452 | 2,778 | 1.55× | Fused | Win |
| Update Center Small (prettified) | 3,770 | 2,726 | 3,126 | 1.38× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,667 | n/a | 570 | n/a | n/a | Win |
| Double (POD) | 873 | n/a | 506 | n/a | n/a | Win |
| Int64 (POD) | 976 | n/a | 309 | n/a | n/a | Win |
| String (POD) | 1,777 | n/a | 1,489 | n/a | n/a | Win |
| Uint64 (POD) | 1,014 | n/a | 312 | n/a | n/a | Win |
| Apache Builds (minified) | 1,697 | 1,261 | 1,305 | 1.35× | Fused | Win |
| Apache Builds (prettified) | 2,044 | 1,543 | 1,596 | 1.32× | Fused | Win |
| Canada (minified) | 1,085 | 995 | 882 | 1.09× | Fused | Win |
| Canada (prettified) | 2,297 | 2,155 | 1,979 | 1.07× | Fused | Win |
| CitmCatalog (minified) | 2,566 | 1,847 | 1,433 | 1.39× | Fused | Win |
| CitmCatalog (prettified) | 4,186 | 3,763 | 2,949 | 1.11× | Fused | Win |
| Discord (minified) | 2,792 | 1,970 | 1,459 | 1.42× | Fused | Win |
| Discord (prettified) | 3,350 | 2,652 | 2,137 | 1.26× | Fused | Win |
| Github Events (minified) | 2,196 | 1,747 | 1,694 | 1.26× | Fused | Win |
| Github Events (prettified) | 2,446 | 1,874 | 2,027 | 1.31× | Fused | Win |
| Google Maps Response (minified) | 3,115 | 1,823 | 1,280 | 1.71× | Fused | Win |
| Google Maps Response (prettified) | 4,597 | 3,232 | 2,574 | 1.42× | Fused | Win |
| Instruments (minified) | 2,885 | 2,264 | 1,617 | 1.27× | Fused | Win |
| Instruments (prettified) | 4,013 | 3,443 | 2,609 | 1.17× | Fused | Win |
| Marine IK (minified) | 902 | 741 | 626 | 1.22× | Fused | Win |
| Marine IK (prettified) | 2,646 | 2,671 | 2,283 | 0.99× | Two-stage | Win |
| Mesh (minified) | 1,646 | 1,321 | 1,211 | 1.25× | Fused | Win |
| Mesh (prettified) | 2,257 | 2,071 | 1,926 | 1.09× | Fused | Win |
| Semantic Scholar (minified) | 1,761 | 1,343 | 1,303 | 1.31× | Fused | Win |
| Semantic Scholar (prettified) | 1,936 | 1,510 | 1,539 | 1.28× | Fused | Win |
| Twitter (minified) | 2,153 | 1,765 | 1,463 | 1.22× | Fused | Win |
| Twitter (prettified) | 2,541 | 2,166 | 1,941 | 1.17× | Fused | Win |
| Update Center (minified) | 1,282 | 918 | 898 | 1.40× | Fused | Win |
| Update Center (prettified) | 1,483 | 1,134 | 1,159 | 1.31× | Fused | Win |
| Apache Builds Small (minified) | 3,243 | 2,132 | 1,784 | 1.52× | Fused | Win |
| Apache Builds Small (prettified) | 3,307 | 2,429 | 2,261 | 1.36× | Fused | Win |
| Canada Small (minified) | 1,065 | 942 | 856 | 1.13× | Fused | Win |
| Canada Small (prettified) | 2,197 | 2,059 | 1,948 | 1.07× | Fused | Win |
| CitmCatalog Small (minified) | 1,963 | 1,511 | 1,228 | 1.30× | Fused | Win |
| CitmCatalog Small (prettified) | 2,654 | 2,407 | 2,090 | 1.10× | Fused | Win |
| Discord Small (minified) | 2,503 | 1,770 | 1,387 | 1.41× | Fused | Win |
| Discord Small (prettified) | 2,732 | 2,210 | 1,874 | 1.24× | Fused | Win |
| Github Events Small (minified) | 2,479 | 1,737 | 1,778 | 1.43× | Fused | Win |
| Github Events Small (prettified) | 2,636 | 2,073 | 2,198 | 1.27× | Fused | Win |
| Google Maps Response Small (minified) | 2,848 | 1,733 | 1,242 | 1.64× | Fused | Win |
| Google Maps Response Small (prettified) | 4,490 | 3,061 | 2,461 | 1.47× | Fused | Win |
| Instruments Small (minified) | 3,119 | 2,311 | 1,542 | 1.35× | Fused | Win |
| Instruments Small (prettified) | 4,042 | 3,500 | 2,506 | 1.15× | Fused | Win |
| Marine IK Small (minified) | 950 | 817 | 566 | 1.16× | Fused | Win |
| Marine IK Small (prettified) | 2,652 | 2,833 | 2,093 | 0.94× | Two-stage | Win |
| Mesh Small (minified) | 1,154 | 1,005 | 708 | 1.15× | Fused | Win |
| Mesh Small (prettified) | 1,502 | 1,620 | 1,237 | 0.93× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,030 | 2,091 | 1,849 | 1.45× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,186 | 2,414 | 2,256 | 1.32× | Fused | Win |
| Twitter Small (minified) | 3,198 | 2,305 | 1,953 | 1.39× | Fused | Win |
| Twitter Small (prettified) | 3,313 | 2,611 | 2,486 | 1.27× | Fused | Win |
| Update Center Small (minified) | 3,842 | 2,457 | 2,650 | 1.56× | Fused | Win |
| Update Center Small (prettified) | 3,792 | 2,553 | 2,944 | 1.49× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,246 | n/a | 473 | n/a | n/a | Win |
| Double (POD) | 674 (n/c) | n/a | 299 | n/a | n/a | Win |
| Int64 (POD) | 669 | n/a | 200 | n/a | n/a | Win |
| String (POD) | 1,099 (n/c) | n/a | 794 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 694 | n/a | 209 | n/a | n/a | Win |
| Apache Builds (minified) | 842 | 841 (n/c) | 688 (n/c) | 1.00× | Tie | Win |
| Apache Builds (prettified) | 1,187 | 1,088 | 869 | 1.09× | Fused | Win |
| Canada (minified) | 584 | 601 (n/c) | 424 (n/c) | 0.97× | Tie | Win |
| Canada (prettified) | 1,071 | 1,276 (n/c) | 839 (n/c) | 0.84× | Two-stage | Win |
| CitmCatalog (minified) | 1,764 | 1,160 | 763 | 1.52× | Fused | Win |
| CitmCatalog (prettified) | 2,942 | 2,196 (n/c) | 1,804 | 1.34× | Fused | Win |
| Discord (minified) | 1,596 | 1,236 | 889 | 1.29× | Fused | Win |
| Discord (prettified) | 1,924 | 1,646 | 1,263 | 1.17× | Fused | Win |
| Github Events (minified) | 1,352 | 1,122 | 1,033 | 1.20× | Fused | Win |
| Github Events (prettified) | 1,198 | 1,290 | 1,250 | 0.93× | Two-stage | Win |
| Google Maps Response (minified) | 1,544 | 1,170 | 611 | 1.32× | Fused | Win |
| Google Maps Response (prettified) | 2,221 | 2,196 | 1,191 | 1.01× | Tie | Win |
| Instruments (minified) | 2,210 | 1,569 | 995 | 1.41× | Fused | Win |
| Instruments (prettified) | 2,476 | 2,141 | 1,707 | 1.16× | Fused | Win |
| Marine IK (minified) | 628 | 540 | 466 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,844 | 1,837 | 1,445 (n/c) | 1.00× | Tie | Win |
| Mesh (minified) | 951 (n/c) | 885 | 837 | 1.07× | Fused | Win |
| Mesh (prettified) | 1,296 | 1,164 (n/c) | 911 (n/c) | 1.11× | Fused | Win |
| Semantic Scholar (minified) | 858 (n/c) | 819 (n/c) | 738 (n/c) | 1.05× | Tie | Win |
| Semantic Scholar (prettified) | 984 | 972 | 957 (n/c) | 1.01× | Tie | Tie |
| Twitter (minified) | 1,736 (n/c) | 1,320 (n/c) | 965 | 1.32× | Fused | Win |
| Twitter (prettified) | 2,214 | 1,554 (n/c) | 1,358 | 1.42× | Fused | Win |
| Update Center (minified) | 926 | 811 | 615 (n/c) | 1.14× | Fused | Win |
| Update Center (prettified) | 965 (n/c) | 898 | 907 | 1.07× | Fused | Win |
| Apache Builds Small (minified) | 1,419 | 1,280 | 907 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 1,316 (n/c) | 1,276 | 936 (n/c) | 1.03× | Tie | Win |
| Canada Small (minified) | 636 | 619 (n/c) | 437 | 1.03× | Tie | Win |
| Canada Small (prettified) | 1,298 | 1,300 | 955 | 1.00× | Tie | Win |
| CitmCatalog Small (minified) | 1,121 | 876 | 707 | 1.28× | Fused | Win |
| CitmCatalog Small (prettified) | 1,657 | 1,464 | 1,172 | 1.13× | Fused | Win |
| Discord Small (minified) | 1,618 | 1,194 (n/c) | 801 | 1.36× | Fused | Win |
| Discord Small (prettified) | 1,896 | 1,598 | 1,086 | 1.19× | Fused | Win |
| Github Events Small (minified) | 1,237 | 1,077 | 976 | 1.15× | Fused | Win |
| Github Events Small (prettified) | 1,475 | 900 | 1,168 | 1.64× | Fused | Win |
| Google Maps Response Small (minified) | 1,229 | 1,010 | 617 | 1.22× | Fused | Win |
| Google Maps Response Small (prettified) | 2,236 | 1,896 | 1,243 | 1.18× | Fused | Win |
| Instruments Small (minified) | 2,138 | 1,456 | 995 | 1.47× | Fused | Win |
| Instruments Small (prettified) | 2,613 | 2,293 | 1,598 | 1.14× | Fused | Win |
| Marine IK Small (minified) | 382 (n/c) | 512 | 330 | 0.75× | Two-stage | Win |
| Marine IK Small (prettified) | 1,571 | 1,641 | 704 (n/c) | 0.96× | Two-stage | Win |
| Mesh Small (minified) | 647 | 592 | 442 | 1.09× | Fused | Win |
| Mesh Small (prettified) | 687 | 876 | 683 (n/c) | 0.78× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,416 | 1,258 | 981 | 1.13× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,722 | 527 | 1,341 | 3.27× | Fused | Win |
| Twitter Small (minified) | 1,931 | 1,469 (n/c) | 1,109 | 1.31× | Fused | Win |
| Twitter Small (prettified) | 2,415 (n/c) | 1,987 | 1,536 | 1.22× | Fused | Win |
| Update Center Small (minified) | 1,318 (n/c) | 1,279 (n/c) | 1,396 | 1.03× | Tie | Loss |
| Update Center Small (prettified) | 2,191 | 1,618 | 1,621 (n/c) | 1.35× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,062 | n/a | 346 (n/c) | n/a | n/a | Win |
| Double (POD) | 525 | n/a | 246 (n/c) | n/a | n/a | Win |
| Int64 (POD) | 452 | n/a | 183 | n/a | n/a | Win |
| String (POD) | 1,003 (n/c) | n/a | 668 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 437 (n/c) | n/a | 180 | n/a | n/a | Win |
| Apache Builds (minified) | 1,043 | 928 | 918 | 1.12× | Fused | Win |
| Apache Builds (prettified) | 1,432 | 1,214 | 1,215 | 1.18× | Fused | Win |
| Canada (minified) | 637 (n/c) | 551 (n/c) | 389 | 1.16× | Fused | Win |
| Canada (prettified) | 910 (n/c) | 842 (n/c) | 560 (n/c) | 1.08× | Tie | Win |
| CitmCatalog (minified) | 1,334 | 1,023 | 654 (n/c) | 1.30× | Fused | Win |
| CitmCatalog (prettified) | 2,821 (n/c) | 1,815 | 1,367 (n/c) | 1.55× | Fused | Win |
| Discord (minified) | 1,817 | 1,219 | 1,019 | 1.49× | Fused | Win |
| Discord (prettified) | 2,228 | 1,589 | 1,123 | 1.40× | Fused | Win |
| Github Events (minified) | 1,309 | 1,160 (n/c) | 1,278 (n/c) | 1.13× | Fused | Win |
| Github Events (prettified) | 1,524 | 1,077 (n/c) | 1,519 | 1.41× | Fused | Tie |
| Google Maps Response (minified) | 1,193 | 1,136 | 838 | 1.05× | Fused | Win |
| Google Maps Response (prettified) | 2,812 | 1,781 | 1,534 (n/c) | 1.58× | Fused | Win |
| Instruments (minified) | 1,805 | 1,465 | 673 (n/c) | 1.23× | Fused | Win |
| Instruments (prettified) | 3,155 | 1,598 (n/c) | 1,299 (n/c) | 1.97× | Fused | Win |
| Marine IK (minified) | 542 | 433 (n/c) | 300 | 1.25× | Fused | Win |
| Marine IK (prettified) | 1,593 (n/c) | 1,255 (n/c) | 1,058 (n/c) | 1.27× | Fused | Win |
| Mesh (minified) | 653 (n/c) | 819 (n/c) | 714 | 0.80× | Two-stage | Win |
| Mesh (prettified) | 1,352 | 1,409 (n/c) | 1,149 | 0.96× | Two-stage | Win |
| Semantic Scholar (minified) | 1,052 | 932 (n/c) | 773 | 1.13× | Fused | Win |
| Semantic Scholar (prettified) | 1,222 | 1,055 (n/c) | 889 (n/c) | 1.16× | Fused | Win |
| Twitter (minified) | 1,803 | 1,448 | 1,086 | 1.25× | Fused | Win |
| Twitter (prettified) | 2,068 (n/c) | 1,642 | 1,257 | 1.26× | Fused | Win |
| Update Center (minified) | 1,043 | 750 | 713 (n/c) | 1.39× | Fused | Win |
| Update Center (prettified) | 1,159 | 658 | 648 | 1.76× | Fused | Win |
| Apache Builds Small (minified) | 1,238 | 1,137 | 951 | 1.09× | Fused | Win |
| Apache Builds Small (prettified) | 1,619 | 382 (n/c) | 1,276 | 4.23× | Fused | Win |
| Canada Small (minified) | 642 | 594 | 393 | 1.08× | Fused | Win |
| Canada Small (prettified) | 1,338 | 1,253 | 877 | 1.07× | Fused | Win |
| CitmCatalog Small (minified) | 994 | 841 | 631 | 1.18× | Fused | Win |
| CitmCatalog Small (prettified) | 1,675 | 1,346 | 1,005 (n/c) | 1.24× | Fused | Win |
| Discord Small (minified) | 1,926 | 1,465 | 1,095 | 1.31× | Fused | Win |
| Discord Small (prettified) | 2,217 | 1,725 | 1,386 (n/c) | 1.29× | Fused | Win |
| Github Events Small (minified) | 1,401 | 1,210 | 1,190 | 1.16× | Fused | Win |
| Github Events Small (prettified) | 1,682 | 1,395 | 1,024 | 1.21× | Fused | Win |
| Google Maps Response Small (minified) | 1,391 | 1,015 | 633 | 1.37× | Fused | Win |
| Google Maps Response Small (prettified) | 2,264 | 1,790 (n/c) | 1,638 | 1.26× | Fused | Win |
| Instruments Small (minified) | 2,282 | 1,418 | 1,021 | 1.61× | Fused | Win |
| Instruments Small (prettified) | 2,963 | 2,222 | 1,616 | 1.33× | Fused | Win |
| Marine IK Small (minified) | 655 | 494 | 320 | 1.33× | Fused | Win |
| Marine IK Small (prettified) | 1,865 | 1,720 (n/c) | 1,129 | 1.08× | Fused | Win |
| Mesh Small (minified) | 635 | 626 | 408 | 1.01× | Tie | Win |
| Mesh Small (prettified) | 1,018 | 1,070 | 684 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,304 (n/c) | 1,310 | 850 (n/c) | 1.00× | Tie | Win |
| Semantic Scholar Small (prettified) | 1,797 | 1,403 | 470 | 1.28× | Fused | Win |
| Twitter Small (minified) | 1,823 (n/c) | 1,262 | 1,393 | 1.44× | Fused | Win |
| Twitter Small (prettified) | 2,170 (n/c) | 1,843 | 1,491 | 1.18× | Fused | Win |
| Update Center Small (minified) | 1,826 | 1,563 | 1,468 | 1.17× | Fused | Win |
| Update Center Small (prettified) | 2,037 | 1,642 | 1,710 | 1.24× | Fused | Win |

#### Reused objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,743 | n/a | 906 | n/a | n/a | Win |
| Apache Builds (minified) | 1,692 | 1,297 | 1,035 | 1.31× | Fused | Win |
| Apache Builds (prettified) | 1,935 | 1,431 | 1,426 | 1.35× | Fused | Win |
| Canada (minified) | 758 | 718 | 462 | 1.06× | Fused | Win |
| Canada (prettified) | 1,615 | 1,559 | 1,054 | 1.04× | Tie | Win |
| CitmCatalog (minified) | 1,751 | 1,196 | 686 | 1.46× | Fused | Win |
| CitmCatalog (prettified) | 2,718 | 2,544 | 1,386 | 1.07× | Fused | Win |
| Discord (minified) | 2,236 | 1,514 | 961 | 1.48× | Fused | Win |
| Discord (prettified) | 2,402 | 2,055 | 1,339 | 1.17× | Fused | Win |
| Github Events (minified) | 1,698 | 1,454 | 958 | 1.17× | Fused | Win |
| Github Events (prettified) | 1,881 | 1,646 | 1,057 | 1.14× | Fused | Win |
| Google Maps Response (minified) | 2,013 | 1,368 | 668 | 1.47× | Fused | Win |
| Google Maps Response (prettified) | 3,207 | 2,524 | 1,400 | 1.27× | Fused | Win |
| Instruments (minified) | 2,789 | 1,680 | 1,004 | 1.66× | Fused | Win |
| Instruments (prettified) | 3,534 | 2,641 | 1,562 | 1.34× | Fused | Win |
| Marine IK (minified) | 738 | 632 | 372 | 1.17× | Fused | Win |
| Marine IK (prettified) | 1,943 | 2,293 | 1,464 | 0.85× | Two-stage | Win |
| Mesh (minified) | 1,351 | 1,173 | 1,045 | 1.15× | Fused | Win |
| Mesh (prettified) | 1,598 | 1,823 | 1,629 | 0.88× | Two-stage | Win |
| Semantic Scholar (minified) | 1,340 | 1,100 | 934 | 1.22× | Fused | Win |
| Semantic Scholar (prettified) | 1,517 | 1,217 | 1,178 | 1.25× | Fused | Win |
| Twitter (minified) | 2,185 | 1,546 | 1,212 | 1.41× | Fused | Win |
| Twitter (prettified) | 2,333 | 1,948 | 1,584 | 1.20× | Fused | Win |
| Update Center (minified) | 980 | 786 | 679 | 1.25× | Fused | Win |
| Update Center (prettified) | 1,214 | 1,016 | 912 | 1.19× | Fused | Win |
| Apache Builds Small (minified) | 2,041 | 1,524 | 1,319 | 1.34× | Fused | Win |
| Apache Builds Small (prettified) | 2,146 | 1,767 | 1,654 | 1.21× | Fused | Win |
| Canada Small (minified) | 798 | 783 | 429 | 1.02× | Fused | Win |
| Canada Small (prettified) | 1,652 | 1,680 | 929 | 0.98× | Tie | Win |
| CitmCatalog Small (minified) | 1,231 | 942 | 678 | 1.31× | Fused | Win |
| CitmCatalog Small (prettified) | 1,609 | 1,607 | 1,236 | 1.00× | Tie | Win |
| Discord Small (minified) | 2,125 | 1,474 | 982 | 1.44× | Fused | Win |
| Discord Small (prettified) | 2,092 | 1,832 | 1,389 | 1.14× | Fused | Win |
| Github Events Small (minified) | 1,894 | 1,386 | 838 | 1.37× | Fused | Win |
| Github Events Small (prettified) | 1,904 (n/c) | 1,588 | 1,031 | 1.20× | Fused | Win |
| Google Maps Response Small (minified) | 1,801 | 1,235 | 681 | 1.46× | Fused | Win |
| Google Maps Response Small (prettified) | 2,870 | 2,331 | 1,385 | 1.23× | Fused | Win |
| Instruments Small (minified) | 2,796 | 1,676 | 969 | 1.67× | Fused | Win |
| Instruments Small (prettified) | 3,294 | 2,572 | 1,534 | 1.28× | Fused | Win |
| Marine IK Small (minified) | 696 | 569 | 370 | 1.22× | Fused | Win |
| Marine IK Small (prettified) | 1,756 | 1,966 | 1,368 | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 897 | 805 | 663 | 1.11× | Fused | Win |
| Mesh Small (prettified) | 1,278 | 1,430 | 1,092 | 0.89× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,183 | 1,714 (n/c) | 1,245 | 1.27× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,247 | 1,843 | 1,501 | 1.22× | Fused | Win |
| Twitter Small (minified) | 2,583 | 1,701 | 1,588 | 1.52× | Fused | Win |
| Twitter Small (prettified) | 2,448 | 2,089 | 2,026 | 1.17× | Fused | Win |
| Update Center Small (minified) | 2,189 | 1,740 | 1,596 | 1.26× | Fused | Win |
| Update Center Small (prettified) | 2,267 | 1,883 | 1,741 | 1.20× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,300 | n/a | 2,175 | n/a | n/a | Win |
| Apache Builds (minified) | 2,965 | 1,933 | 2,057 | 1.53× | Fused | Win |
| Apache Builds (prettified) | 3,390 | 2,159 | 2,614 | 1.57× | Fused | Win |
| Canada (minified) | 1,288 | 1,160 | 1,012 | 1.11× | Fused | Win |
| Canada (prettified) | 2,591 | 2,468 | 2,266 | 1.05× | Fused | Win |
| CitmCatalog (minified) | 2,640 | 1,941 | 1,614 | 1.36× | Fused | Win |
| CitmCatalog (prettified) | 4,270 | 3,849 | 3,330 | 1.11× | Fused | Win |
| Discord (minified) | 3,645 | 2,415 | 1,915 | 1.51× | Fused | Win |
| Discord (prettified) | 4,265 | 3,186 | 2,804 | 1.34× | Fused | Win |
| Github Events (minified) | 2,926 | 2,233 | 1,980 | 1.31× | Fused | Win |
| Github Events (prettified) | 3,313 | 2,533 | 2,374 | 1.31× | Fused | Win |
| Google Maps Response (minified) | 3,092 | 1,840 | 1,434 | 1.68× | Fused | Win |
| Google Maps Response (prettified) | 4,662 | 3,217 | 2,874 | 1.45× | Fused | Win |
| Instruments (minified) | 2,892 | 2,327 | 1,958 | 1.24× | Fused | Win |
| Instruments (prettified) | 4,260 | 3,603 | 3,135 | 1.18× | Fused | Win |
| Marine IK (minified) | 1,043 | 853 | 719 | 1.22× | Fused | Win |
| Marine IK (prettified) | 2,880 | 2,884 | 2,586 | 1.00× | Tie | Win |
| Mesh (minified) | 1,711 | 1,457 | 1,327 | 1.17× | Fused | Win |
| Mesh (prettified) | 2,326 | 2,323 | 2,123 | 1.00× | Tie | Win |
| Semantic Scholar (minified) | 2,620 | 1,887 | 1,910 | 1.39× | Fused | Win |
| Semantic Scholar (prettified) | 2,886 | 2,127 | 2,224 | 1.36× | Fused | Win |
| Twitter (minified) | 2,749 | 2,205 | 2,160 | 1.25× | Fused | Win |
| Twitter (prettified) | 3,366 | 2,717 | 2,793 | 1.24× | Fused | Win |
| Update Center (minified) | 1,929 | 1,266 | 1,318 | 1.52× | Fused | Win |
| Update Center (prettified) | 2,192 | 1,570 | 1,692 | 1.40× | Fused | Win |
| Apache Builds Small (minified) | 3,701 | 2,360 | 2,272 | 1.57× | Fused | Win |
| Apache Builds Small (prettified) | 3,827 | 2,670 | 2,893 | 1.43× | Fused | Win |
| Canada Small (minified) | 1,323 | 1,192 | 933 | 1.11× | Fused | Win |
| Canada Small (prettified) | 2,676 | 2,532 | 2,096 | 1.06× | Fused | Win |
| CitmCatalog Small (minified) | 2,184 | 1,612 | 1,408 | 1.35× | Fused | Win |
| CitmCatalog Small (prettified) | 3,016 | 2,592 | 2,371 | 1.16× | Fused | Win |
| Discord Small (minified) | 2,969 | 2,090 | 1,874 | 1.42× | Fused | Win |
| Discord Small (prettified) | 3,514 | 2,740 | 2,527 | 1.28× | Fused | Win |
| Github Events Small (minified) | 2,910 | 2,113 | 2,110 | 1.38× | Fused | Win |
| Github Events Small (prettified) | 3,285 | 2,463 | 2,673 | 1.33× | Fused | Win |
| Google Maps Response Small (minified) | 3,117 | 1,786 | 1,420 | 1.74× | Fused | Win |
| Google Maps Response Small (prettified) | 4,462 | 3,126 | 2,848 | 1.43× | Fused | Win |
| Instruments Small (minified) | 2,692 | 2,149 | 1,772 | 1.25× | Fused | Win |
| Instruments Small (prettified) | 3,988 | 3,226 | 2,854 | 1.24× | Fused | Win |
| Marine IK Small (minified) | 1,183 | 993 | 658 | 1.19× | Fused | Win |
| Marine IK Small (prettified) | 2,892 | 3,416 | 2,375 | 0.85× | Two-stage | Win |
| Mesh Small (minified) | 1,296 | 1,127 | 970 | 1.15× | Fused | Win |
| Mesh Small (prettified) | 1,904 | 2,008 | 1,677 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,439 | 2,470 | 2,412 | 1.39× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,781 | 2,853 | 2,921 | 1.33× | Fused | Win |
| Twitter Small (minified) | 3,330 | 2,601 | 2,426 | 1.28× | Fused | Win |
| Twitter Small (prettified) | 3,991 | 3,101 | 3,011 | 1.29× | Fused | Win |
| Update Center Small (minified) | 5,412 | 3,075 | 3,094 | 1.76× | Fused | Win |
| Update Center Small (prettified) | 5,191 | 3,351 | 3,510 | 1.55× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,261 | n/a | 2,079 | n/a | n/a | Win |
| Apache Builds (minified) | 3,108 | 2,060 | 1,895 | 1.51× | Fused | Win |
| Apache Builds (prettified) | 3,257 | 2,313 | 2,404 | 1.41× | Fused | Win |
| Canada (minified) | 1,335 | 1,201 | 1,081 | 1.11× | Fused | Win |
| Canada (prettified) | 2,738 | 2,588 | 2,380 | 1.06× | Fused | Win |
| CitmCatalog (minified) | 3,316 | 2,255 | 1,724 | 1.47× | Fused | Win |
| CitmCatalog (prettified) | 5,066 | 4,575 | 3,517 | 1.11× | Fused | Win |
| Discord (minified) | 4,251 | 2,634 | 1,879 | 1.61× | Fused | Win |
| Discord (prettified) | 4,651 | 3,440 | 2,735 | 1.35× | Fused | Win |
| Github Events (minified) | 3,114 | 2,288 | 1,916 | 1.36× | Fused | Win |
| Github Events (prettified) | 3,294 | 2,424 | 2,282 | 1.36× | Fused | Win |
| Google Maps Response (minified) | 3,591 | 1,964 | 1,378 | 1.83× | Fused | Win |
| Google Maps Response (prettified) | 5,028 | 3,465 | 2,729 | 1.45× | Fused | Win |
| Instruments (minified) | 3,466 | 2,615 | 1,753 | 1.33× | Fused | Win |
| Instruments (prettified) | 4,580 | 3,885 | 2,771 | 1.18× | Fused | Win |
| Marine IK (minified) | 1,030 | 831 | 695 | 1.24× | Fused | Win |
| Marine IK (prettified) | 2,893 | 2,938 | 2,522 | 0.98× | Two-stage | Win |
| Mesh (minified) | 1,758 | 1,404 | 1,351 | 1.25× | Fused | Win |
| Mesh (prettified) | 2,389 | 2,197 | 2,155 | 1.09× | Fused | Win |
| Semantic Scholar (minified) | 2,628 | 1,849 | 1,807 | 1.42× | Fused | Win |
| Semantic Scholar (prettified) | 2,750 | 2,039 | 2,155 | 1.35× | Fused | Win |
| Twitter (minified) | 2,814 | 2,206 | 1,816 | 1.28× | Fused | Win |
| Twitter (prettified) | 3,226 | 2,680 | 2,374 | 1.20× | Fused | Win |
| Update Center (minified) | 1,930 | 1,212 | 1,245 | 1.59× | Fused | Win |
| Update Center (prettified) | 2,091 | 1,464 | 1,608 | 1.43× | Fused | Win |
| Apache Builds Small (minified) | 3,998 | 2,434 | 1,940 | 1.64× | Fused | Win |
| Apache Builds Small (prettified) | 3,868 | 2,727 | 2,612 | 1.42× | Fused | Win |
| Canada Small (minified) | 1,315 | 1,138 | 978 | 1.15× | Fused | Win |
| Canada Small (prettified) | 2,638 | 2,474 | 2,222 | 1.07× | Fused | Win |
| CitmCatalog Small (minified) | 2,473 | 1,758 | 1,420 | 1.41× | Fused | Win |
| CitmCatalog Small (prettified) | 3,196 | 2,759 | 2,388 | 1.16× | Fused | Win |
| Discord Small (minified) | 3,353 | 2,192 | 1,656 | 1.53× | Fused | Win |
| Discord Small (prettified) | 3,479 | 2,688 | 2,197 | 1.29× | Fused | Win |
| Github Events Small (minified) | 3,258 | 2,071 | 2,128 | 1.57× | Fused | Win |
| Github Events Small (prettified) | 3,268 | 2,485 | 2,687 | 1.32× | Fused | Win |
| Google Maps Response Small (minified) | 3,449 | 1,865 | 1,371 | 1.85× | Fused | Win |
| Google Maps Response Small (prettified) | 5,103 | 3,282 | 2,784 | 1.55× | Fused | Win |
| Instruments Small (minified) | 3,340 | 2,408 | 1,659 | 1.39× | Fused | Win |
| Instruments Small (prettified) | 4,196 | 3,654 | 2,666 | 1.15× | Fused | Win |
| Marine IK Small (minified) | 1,178 | 975 | 615 | 1.21× | Fused | Win |
| Marine IK Small (prettified) | 3,091 | 3,281 | 2,272 | 0.94× | Two-stage | Win |
| Mesh Small (minified) | 1,303 | 1,070 | 933 | 1.22× | Fused | Win |
| Mesh Small (prettified) | 1,784 | 1,796 | 1,605 | 0.99× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,503 | 2,355 | 2,219 | 1.49× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,591 | 2,636 | 2,671 | 1.36× | Fused | Win |
| Twitter Small (minified) | 3,651 | 2,472 | 2,096 | 1.48× | Fused | Win |
| Twitter Small (prettified) | 3,675 | 2,875 | 2,635 | 1.28× | Fused | Win |
| Update Center Small (minified) | 5,457 | 3,041 | 2,913 | 1.79× | Fused | Win |
| Update Center Small (prettified) | 5,015 | 3,093 | 3,328 | 1.62× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,078 | n/a | 787 | n/a | n/a | Win |
| Apache Builds (minified) | 1,642 | 1,317 | 934 | 1.25× | Fused | Win |
| Apache Builds (prettified) | 1,648 | 1,563 | 1,179 | 1.05× | Fused | Win |
| Canada (minified) | 699 (n/c) | 643 | 472 (n/c) | 1.09× | Fused | Win |
| Canada (prettified) | 1,584 | 1,069 (n/c) | 967 (n/c) | 1.48× | Fused | Win |
| CitmCatalog (minified) | 2,185 | 1,255 (n/c) | 1,052 | 1.74× | Fused | Win |
| CitmCatalog (prettified) | 3,074 (n/c) | 2,209 | 1,977 | 1.39× | Fused | Win |
| Discord (minified) | 2,217 | 1,589 | 1,104 | 1.40× | Fused | Win |
| Discord (prettified) | 2,434 | 2,072 | 1,522 | 1.17× | Fused | Win |
| Github Events (minified) | 1,826 | 1,559 | 1,303 | 1.17× | Fused | Win |
| Github Events (prettified) | 1,700 (n/c) | 1,669 | 1,795 | 1.02× | Fused | Loss |
| Google Maps Response (minified) | 1,694 | 1,343 | 672 | 1.26× | Fused | Win |
| Google Maps Response (prettified) | 2,722 | 2,376 | 1,329 | 1.15× | Fused | Win |
| Instruments (minified) | 2,561 | 1,776 | 1,214 | 1.44× | Fused | Win |
| Instruments (prettified) | 3,033 | 2,438 (n/c) | 1,826 | 1.24× | Fused | Win |
| Marine IK (minified) | 721 | 616 | 515 | 1.17× | Fused | Win |
| Marine IK (prettified) | 2,175 | 1,937 | 1,724 | 1.12× | Fused | Win |
| Mesh (minified) | 1,207 | 940 | 740 | 1.28× | Fused | Win |
| Mesh (prettified) | 1,346 | 1,053 (n/c) | 1,273 | 1.28× | Fused | Win |
| Semantic Scholar (minified) | 1,211 (n/c) | 1,064 (n/c) | 1,101 (n/c) | 1.14× | Fused | Win |
| Semantic Scholar (prettified) | 1,413 (n/c) | 1,347 (n/c) | 1,289 | 1.05× | Tie | Win |
| Twitter (minified) | 2,341 | 1,872 | 1,175 | 1.25× | Fused | Win |
| Twitter (prettified) | 2,909 (n/c) | 2,355 | 1,664 (n/c) | 1.24× | Fused | Win |
| Update Center (minified) | 1,410 | 875 | 787 (n/c) | 1.61× | Fused | Win |
| Update Center (prettified) | 1,678 | 1,269 | 977 (n/c) | 1.32× | Fused | Win |
| Apache Builds Small (minified) | 1,927 | 1,503 | 1,262 | 1.28× | Fused | Win |
| Apache Builds Small (prettified) | 768 (n/c) | 1,589 | 1,371 | 0.48× | Two-stage | Win |
| Canada Small (minified) | 767 | 727 | 504 | 1.05× | Fused | Win |
| Canada Small (prettified) | 1,477 | 1,505 | 1,032 | 0.98× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,644 | 1,192 | 902 | 1.38× | Fused | Win |
| CitmCatalog Small (prettified) | 2,238 | 1,895 | 1,480 | 1.18× | Fused | Win |
| Discord Small (minified) | 2,251 | 1,607 (n/c) | 1,023 | 1.40× | Fused | Win |
| Discord Small (prettified) | 2,262 (n/c) | 2,015 | 1,419 | 1.12× | Fused | Win |
| Github Events Small (minified) | 1,693 | 1,615 | 1,151 (n/c) | 1.05× | Fused | Win |
| Github Events Small (prettified) | 1,859 | 1,402 (n/c) | 1,362 | 1.33× | Fused | Win |
| Google Maps Response Small (minified) | 1,786 | 1,226 | 709 | 1.46× | Fused | Win |
| Google Maps Response Small (prettified) | 2,557 | 2,142 | 1,448 | 1.19× | Fused | Win |
| Instruments Small (minified) | 2,366 (n/c) | 1,548 | 1,191 | 1.53× | Fused | Win |
| Instruments Small (prettified) | 3,158 (n/c) | 2,520 | 1,695 | 1.25× | Fused | Win |
| Marine IK Small (minified) | 745 (n/c) | 636 | 379 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 1,769 | 2,049 | 1,259 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 871 (n/c) | 730 | 555 | 1.19× | Fused | Win |
| Mesh Small (prettified) | 1,157 | 1,217 (n/c) | 1,215 | 0.95× | Two-stage | Tie |
| Semantic Scholar Small (minified) | 1,699 | 1,669 | 1,308 | 1.02× | Tie | Win |
| Semantic Scholar Small (prettified) | 2,073 | 1,880 | 1,607 | 1.10× | Fused | Win |
| Twitter Small (minified) | 2,379 | 1,921 | 1,185 (n/c) | 1.24× | Fused | Win |
| Twitter Small (prettified) | 3,106 | 2,443 | 1,640 | 1.27× | Fused | Win |
| Update Center Small (minified) | 2,458 | 1,997 | 1,497 | 1.23× | Fused | Win |
| Update Center Small (prettified) | 2,711 | 1,519 (n/c) | 1,801 | 1.78× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,298 (n/c) | n/a | 754 | n/a | n/a | Win |
| Apache Builds (minified) | 1,569 | 1,328 | 1,161 | 1.18× | Fused | Win |
| Apache Builds (prettified) | 1,772 | 1,330 | 1,517 | 1.33× | Fused | Win |
| Canada (minified) | 750 (n/c) | 644 (n/c) | 393 | 1.16× | Fused | Win |
| Canada (prettified) | 1,080 (n/c) | 1,082 (n/c) | 887 (n/c) | 1.00× | Tie | Win |
| CitmCatalog (minified) | 1,847 (n/c) | 851 | 648 (n/c) | 2.17× | Fused | Win |
| CitmCatalog (prettified) | 3,135 (n/c) | 2,042 | 2,034 | 1.54× | Fused | Win |
| Discord (minified) | 2,432 | 1,366 | 1,174 (n/c) | 1.78× | Fused | Win |
| Discord (prettified) | 2,571 | 1,896 | 1,414 | 1.36× | Fused | Win |
| Github Events (minified) | 1,795 | 1,609 (n/c) | 1,816 | 1.12× | Fused | Tie |
| Github Events (prettified) | 1,910 (n/c) | 1,890 | 2,026 | 1.01× | Tie | Tie |
| Google Maps Response (minified) | 1,446 (n/c) | 789 | 910 | 1.83× | Fused | Win |
| Google Maps Response (prettified) | 2,579 | 1,892 | 1,774 | 1.36× | Fused | Win |
| Instruments (minified) | 2,409 | 1,378 (n/c) | 1,121 | 1.75× | Fused | Win |
| Instruments (prettified) | 3,005 (n/c) | 1,717 | 1,854 | 1.75× | Fused | Win |
| Marine IK (minified) | 546 (n/c) | 441 | 301 (n/c) | 1.24× | Fused | Win |
| Marine IK (prettified) | 1,585 (n/c) | 1,488 | 1,098 (n/c) | 1.07× | Tie | Win |
| Mesh (minified) | 1,006 | 807 | 820 (n/c) | 1.25× | Fused | Win |
| Mesh (prettified) | 1,589 | 1,487 (n/c) | 1,137 (n/c) | 1.07× | Fused | Win |
| Semantic Scholar (minified) | 1,534 (n/c) | 1,213 (n/c) | 1,046 | 1.26× | Fused | Win |
| Semantic Scholar (prettified) | 1,687 (n/c) | 1,420 | 1,204 | 1.19× | Fused | Win |
| Twitter (minified) | 2,347 | 1,746 | 1,631 | 1.34× | Fused | Win |
| Twitter (prettified) | 2,646 | 2,128 | 1,683 (n/c) | 1.24× | Fused | Win |
| Update Center (minified) | 1,307 | 1,044 (n/c) | 953 | 1.25× | Fused | Win |
| Update Center (prettified) | 1,558 | 973 (n/c) | 1,003 (n/c) | 1.60× | Fused | Win |
| Apache Builds Small (minified) | 1,840 | 1,492 | 1,373 | 1.23× | Fused | Win |
| Apache Builds Small (prettified) | 1,899 | 1,684 | 1,746 | 1.13× | Fused | Win |
| Canada Small (minified) | 783 | 685 (n/c) | 287 | 1.14× | Fused | Win |
| Canada Small (prettified) | 1,424 | 1,457 | 982 | 0.98× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,504 | 1,154 | 903 | 1.30× | Fused | Win |
| CitmCatalog Small (prettified) | 2,307 | 1,619 (n/c) | 1,495 (n/c) | 1.43× | Fused | Win |
| Discord Small (minified) | 2,124 | 1,777 | 1,473 | 1.19× | Fused | Win |
| Discord Small (prettified) | 2,658 | 1,877 | 1,867 | 1.42× | Fused | Win |
| Github Events Small (minified) | 1,888 | 1,547 | 1,575 | 1.22× | Fused | Win |
| Github Events Small (prettified) | 2,205 | 1,764 | 1,900 | 1.25× | Fused | Win |
| Google Maps Response Small (minified) | 1,636 | 919 (n/c) | 893 | 1.78× | Fused | Win |
| Google Maps Response Small (prettified) | 2,735 | 1,719 | 2,053 | 1.59× | Fused | Win |
| Instruments Small (minified) | 2,613 | 1,634 | 1,059 | 1.60× | Fused | Win |
| Instruments Small (prettified) | 3,274 | 2,345 | 1,891 | 1.40× | Fused | Win |
| Marine IK Small (minified) | 848 | 643 | 367 | 1.32× | Fused | Win |
| Marine IK Small (prettified) | 2,213 | 2,002 | 1,207 | 1.11× | Fused | Win |
| Mesh Small (minified) | 885 | 776 | 574 | 1.14× | Fused | Win |
| Mesh Small (prettified) | 1,117 (n/c) | 1,274 | 972 | 0.88× | Two-stage | Win |
| Semantic Scholar Small (minified) | 696 | 1,651 | 1,419 | 0.42× | Two-stage | Win |
| Semantic Scholar Small (prettified) | 2,232 | 1,843 | 1,491 (n/c) | 1.21× | Fused | Win |
| Twitter Small (minified) | 2,592 | 1,786 | 1,732 | 1.45× | Fused | Win |
| Twitter Small (prettified) | 2,969 | 2,168 | 2,059 | 1.37× | Fused | Win |
| Update Center Small (minified) | 2,474 | 2,078 | 1,893 | 1.19× | Fused | Win |
| Update Center Small (prettified) | 2,824 | 2,052 | 2,090 | 1.38× | Fused | Win |

### 2.4 What the results show

We were expecting the two-stage path to win on prettified documents. On x86 it only wins on the number-heavy ones: freshly allocated, the fused path wins 60 of the 72 prettified documents, and the tape's 12 wins are Marine IK, Marine IK Small and Mesh Small on all three builds, plus Mesh, Canada and Canada Small under MSVC. Its widest margin is 1.19× (Marine IK Small on Windows/MSVC).

On minified documents the fused path wins 111 of 120, ties 7 and loses 2, all on the M1. On the M1's prettified documents it wins 36 of 48, with 6 ties, but many of those rows did not converge.

Against simdjson, the faster Jsonifier path wins 262 of the 265 freshly allocated tests, ties 2 and loses 1, minified Update Center Small on macOS/GCC, which did not converge.

We leave the choice of path to the caller, through `partialRead`, to allow them to choose for themselves, as well as to support the case where people's configurations diverge from our own measured performance profiles.

### 2.5 Stage 1 + reflection: two-stage Jsonifier against simdjson's reflection reader

simdjson 5 adds a C++26 static-reflection reader (`document.get<T>()`), which, like our two-stage path, builds the structural index first and then lets the reflected type drive the parsing. We were more interested in comparing our two-stage path against our own fused path (§2.2) than against their reflection reader, but the sweep runs both, so here are the results. The reader needs P2996 reflection, so it only runs on GCC. The sweep also runs it on the POD-type tests, but our two-stage path is not registered on those, so they are not compared here. Non-converged results are kept and marked n/c.

#### Freshly allocated objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,261 | 1,328 | 0.95× | **Loss** |
| Apache Builds (prettified) | 1,543 | 1,633 | 0.94× | **Loss** |
| Canada (minified) | 995 | 902 | 1.10× | Win |
| Canada (prettified) | 2,155 | 2,015 | 1.07× | Win |
| CitmCatalog (minified) | 1,847 | 1,615 | 1.14× | Win |
| CitmCatalog (prettified) | 3,763 | 3,285 | 1.15× | Win |
| Discord (minified) | 1,970 | 1,656 | 1.19× | Win |
| Discord (prettified) | 2,652 | 2,337 | 1.14× | Win |
| Github Events (minified) | 1,747 | 1,892 | 0.92× | **Loss** |
| Github Events (prettified) | 1,874 | 2,222 | 0.84× | **Loss** |
| Google Maps Response (minified) | 1,823 | 1,518 | 1.20× | Win |
| Google Maps Response (prettified) | 3,232 | 3,016 | 1.07× | Win |
| Instruments (minified) | 2,264 | 1,798 | 1.26× | Win |
| Instruments (prettified) | 3,443 | 2,858 | 1.20× | Win |
| Marine IK (minified) | 741 | 727 | 1.02× | Win |
| Marine IK (prettified) | 2,671 | 2,613 | 1.02× | Win |
| Mesh (minified) | 1,321 | 1,215 | 1.09× | Win |
| Mesh (prettified) | 2,071 | 1,925 | 1.08× | Win |
| Semantic Scholar (minified) | 1,343 | 1,379 | 0.97× | **Loss** |
| Semantic Scholar (prettified) | 1,510 | 1,620 | 0.93× | **Loss** |
| Twitter (minified) | 1,765 | 1,666 | 1.06× | Win |
| Twitter (prettified) | 2,166 | 2,164 | 1.00× | Tie |
| Update Center (minified) | 918 | 971 | 0.95× | **Loss** |
| Update Center (prettified) | 1,134 | 1,268 | 0.89× | **Loss** |
| Apache Builds Small (minified) | 2,132 | 1,747 | 1.22× | Win |
| Apache Builds Small (prettified) | 2,429 | 2,214 | 1.10× | Win |
| Canada Small (minified) | 942 | 872 | 1.08× | Win |
| Canada Small (prettified) | 2,059 | 1,983 | 1.04× | Win |
| CitmCatalog Small (minified) | 1,511 | 1,246 | 1.21× | Win |
| CitmCatalog Small (prettified) | 2,407 | 2,136 | 1.13× | Win |
| Discord Small (minified) | 1,770 | 1,540 | 1.15× | Win |
| Discord Small (prettified) | 2,210 | 2,038 | 1.08× | Win |
| Github Events Small (minified) | 1,737 | 1,774 | 0.98× | **Loss** |
| Github Events Small (prettified) | 2,073 | 2,195 | 0.94× | **Loss** |
| Google Maps Response Small (minified) | 1,733 | 1,447 | 1.20× | Win |
| Google Maps Response Small (prettified) | 3,061 | 2,854 | 1.07× | Win |
| Instruments Small (minified) | 2,311 | 1,801 | 1.28× | Win |
| Instruments Small (prettified) | 3,500 | 2,885 | 1.21× | Win |
| Marine IK Small (minified) | 817 | 685 | 1.19× | Win |
| Marine IK Small (prettified) | 2,833 | 2,445 | 1.16× | Win |
| Mesh Small (minified) | 1,005 | 727 | 1.38× | Win |
| Mesh Small (prettified) | 1,620 | 1,255 | 1.29× | Win |
| Semantic Scholar Small (minified) | 2,091 | 2,035 | 1.03× | Win |
| Semantic Scholar Small (prettified) | 2,414 | 2,374 | 1.02× | Win |
| Twitter Small (minified) | 2,305 | 2,117 | 1.09× | Win |
| Twitter Small (prettified) | 2,611 | 2,655 | 0.98× | **Loss** |
| Update Center Small (minified) | 2,457 | 2,531 | 0.97× | **Loss** |
| Update Center Small (prettified) | 2,553 | 2,891 | 0.88× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 841 (n/c) | 722 | 1.16× | Win |
| Apache Builds (prettified) | 1,088 | 985 | 1.11× | Win |
| Canada (minified) | 601 (n/c) | 484 | 1.24× | Win |
| Canada (prettified) | 1,276 (n/c) | 978 | 1.30× | Win |
| CitmCatalog (minified) | 1,160 | 1,039 (n/c) | 1.12× | Win |
| CitmCatalog (prettified) | 2,196 (n/c) | 2,168 | 1.01× | Tie |
| Discord (minified) | 1,236 | 998 | 1.24× | Win |
| Discord (prettified) | 1,646 | 1,393 | 1.18× | Win |
| Github Events (minified) | 1,122 | 1,006 | 1.12× | Win |
| Github Events (prettified) | 1,290 | 1,148 | 1.12× | Win |
| Google Maps Response (minified) | 1,170 | 974 | 1.20× | Win |
| Google Maps Response (prettified) | 2,196 | 1,887 | 1.16× | Win |
| Instruments (minified) | 1,569 | 1,206 | 1.30× | Win |
| Instruments (prettified) | 2,141 | 1,696 | 1.26× | Win |
| Marine IK (minified) | 540 | 556 | 0.97× | **Loss** |
| Marine IK (prettified) | 1,837 | 1,771 (n/c) | 1.04× | Win |
| Mesh (minified) | 885 | 738 | 1.20× | Win |
| Mesh (prettified) | 1,164 (n/c) | 1,074 | 1.08× | Win |
| Semantic Scholar (minified) | 819 (n/c) | 764 (n/c) | 1.07× | Win |
| Semantic Scholar (prettified) | 972 | 782 | 1.24× | Win |
| Twitter (minified) | 1,320 (n/c) | 984 (n/c) | 1.34× | Win |
| Twitter (prettified) | 1,554 (n/c) | 1,473 | 1.05× | Win |
| Update Center (minified) | 811 | 547 | 1.48× | Win |
| Update Center (prettified) | 898 | 815 (n/c) | 1.10× | Win |
| Apache Builds Small (minified) | 1,280 | 956 | 1.34× | Win |
| Apache Builds Small (prettified) | 1,276 | 1,168 | 1.09× | Win |
| Canada Small (minified) | 619 (n/c) | 548 | 1.13× | Win |
| Canada Small (prettified) | 1,300 | 1,194 | 1.09× | Win |
| CitmCatalog Small (minified) | 876 | 760 | 1.15× | Win |
| CitmCatalog Small (prettified) | 1,464 | 1,288 | 1.14× | Win |
| Discord Small (minified) | 1,194 (n/c) | 908 | 1.31× | Win |
| Discord Small (prettified) | 1,598 | 1,275 | 1.25× | Win |
| Github Events Small (minified) | 1,077 | 878 | 1.23× | Win |
| Github Events Small (prettified) | 900 | 1,167 | 0.77× | **Loss** |
| Google Maps Response Small (minified) | 1,010 | 860 | 1.18× | Win |
| Google Maps Response Small (prettified) | 1,896 | 1,682 | 1.13× | Win |
| Instruments Small (minified) | 1,456 | 1,118 | 1.30× | Win |
| Instruments Small (prettified) | 2,293 | 546 | 4.20× | Win |
| Marine IK Small (minified) | 512 | 431 | 1.19× | Win |
| Marine IK Small (prettified) | 1,641 | 1,323 | 1.24× | Win |
| Mesh Small (minified) | 592 | 493 | 1.20× | Win |
| Mesh Small (prettified) | 876 | 934 | 0.94× | **Loss** |
| Semantic Scholar Small (minified) | 1,258 | 1,179 | 1.07× | Win |
| Semantic Scholar Small (prettified) | 527 | 1,361 | 0.39× | **Loss** |
| Twitter Small (minified) | 1,469 (n/c) | 1,088 | 1.35× | Win |
| Twitter Small (prettified) | 1,987 | 1,452 | 1.37× | Win |
| Update Center Small (minified) | 1,279 (n/c) | 1,460 | 0.88× | Tie |
| Update Center Small (prettified) | 1,618 | 1,689 | 0.96× | **Loss** |

#### Reused objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,060 | 1,723 | 1.20× | Win |
| Apache Builds (prettified) | 2,313 | 2,181 | 1.06× | Win |
| Canada (minified) | 1,201 | 1,083 | 1.11× | Win |
| Canada (prettified) | 2,588 | 2,404 | 1.08× | Win |
| CitmCatalog (minified) | 2,255 | 1,953 | 1.15× | Win |
| CitmCatalog (prettified) | 4,575 | 3,882 | 1.18× | Win |
| Discord (minified) | 2,634 | 1,872 | 1.41× | Win |
| Discord (prettified) | 3,440 | 2,646 | 1.30× | Win |
| Github Events (minified) | 2,288 | 2,008 | 1.14× | Win |
| Github Events (prettified) | 2,424 | 2,381 | 1.02× | Win |
| Google Maps Response (minified) | 1,964 | 1,617 | 1.21× | Win |
| Google Maps Response (prettified) | 3,465 | 3,190 | 1.09× | Win |
| Instruments (minified) | 2,615 | 1,841 | 1.42× | Win |
| Instruments (prettified) | 3,885 | 2,883 | 1.35× | Win |
| Marine IK (minified) | 831 | 825 | 1.01× | Win |
| Marine IK (prettified) | 2,938 | 2,909 | 1.01× | Win |
| Mesh (minified) | 1,404 | 1,300 | 1.08× | Win |
| Mesh (prettified) | 2,197 | 2,039 | 1.08× | Win |
| Semantic Scholar (minified) | 1,849 | 1,736 | 1.07× | Win |
| Semantic Scholar (prettified) | 2,039 | 2,057 | 0.99× | **Loss** |
| Twitter (minified) | 2,206 | 1,940 | 1.14× | Win |
| Twitter (prettified) | 2,680 | 2,518 | 1.06× | Win |
| Update Center (minified) | 1,212 | 1,403 | 0.86× | **Loss** |
| Update Center (prettified) | 1,464 | 1,808 | 0.81× | **Loss** |
| Apache Builds Small (minified) | 2,434 | 1,858 | 1.31× | Win |
| Apache Builds Small (prettified) | 2,727 | 2,445 | 1.12× | Win |
| Canada Small (minified) | 1,138 | 1,015 | 1.12× | Win |
| Canada Small (prettified) | 2,474 | 2,268 | 1.09× | Win |
| CitmCatalog Small (minified) | 1,758 | 1,382 | 1.27× | Win |
| CitmCatalog Small (prettified) | 2,759 | 2,329 | 1.18× | Win |
| Discord Small (minified) | 2,192 | 1,840 | 1.19× | Win |
| Discord Small (prettified) | 2,688 | 2,423 | 1.11× | Win |
| Github Events Small (minified) | 2,071 | 1,996 | 1.04× | Win |
| Github Events Small (prettified) | 2,485 | 2,492 | 1.00× | Tie |
| Google Maps Response Small (minified) | 1,865 | 1,590 | 1.17× | Win |
| Google Maps Response Small (prettified) | 3,282 | 3,120 | 1.05× | Win |
| Instruments Small (minified) | 2,408 | 1,862 | 1.29× | Win |
| Instruments Small (prettified) | 3,654 | 2,986 | 1.22× | Win |
| Marine IK Small (minified) | 975 | 774 | 1.26× | Win |
| Marine IK Small (prettified) | 3,281 | 2,734 | 1.20× | Win |
| Mesh Small (minified) | 1,070 | 835 | 1.28× | Win |
| Mesh Small (prettified) | 1,796 | 1,464 | 1.23× | Win |
| Semantic Scholar Small (minified) | 2,355 | 2,216 | 1.06× | Win |
| Semantic Scholar Small (prettified) | 2,636 | 2,653 | 0.99× | **Loss** |
| Twitter Small (minified) | 2,472 | 2,284 | 1.08× | Win |
| Twitter Small (prettified) | 2,875 | 2,863 | 1.00× | Win |
| Update Center Small (minified) | 3,041 | 3,108 | 0.98× | **Loss** |
| Update Center Small (prettified) | 3,093 | 3,504 | 0.88× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,317 | 880 | 1.50× | Win |
| Apache Builds (prettified) | 1,563 | 1,238 | 1.26× | Win |
| Canada (minified) | 643 | 605 | 1.06× | Win |
| Canada (prettified) | 1,069 (n/c) | 1,349 | 0.79× | **Loss** |
| CitmCatalog (minified) | 1,255 (n/c) | 1,207 (n/c) | 1.04× | Win |
| CitmCatalog (prettified) | 2,209 | 2,378 (n/c) | 0.93× | **Loss** |
| Discord (minified) | 1,589 | 1,134 | 1.40× | Win |
| Discord (prettified) | 2,072 | 1,492 | 1.39× | Win |
| Github Events (minified) | 1,559 | 1,088 | 1.43× | Win |
| Github Events (prettified) | 1,669 | 1,362 | 1.23× | Win |
| Google Maps Response (minified) | 1,343 | 1,035 | 1.30× | Win |
| Google Maps Response (prettified) | 2,376 | 2,087 | 1.14× | Win |
| Instruments (minified) | 1,776 | 1,325 | 1.34× | Win |
| Instruments (prettified) | 2,438 (n/c) | 1,758 | 1.39× | Win |
| Marine IK (minified) | 616 | 606 (n/c) | 1.02× | Win |
| Marine IK (prettified) | 1,937 | 1,655 (n/c) | 1.17× | Win |
| Mesh (minified) | 940 | 773 | 1.22× | Win |
| Mesh (prettified) | 1,053 (n/c) | 1,036 | 1.02× | Tie |
| Semantic Scholar (minified) | 1,064 (n/c) | 941 (n/c) | 1.13× | Win |
| Semantic Scholar (prettified) | 1,347 (n/c) | 1,234 | 1.09× | Win |
| Twitter (minified) | 1,872 | 1,072 | 1.75× | Win |
| Twitter (prettified) | 2,355 | 1,786 (n/c) | 1.32× | Win |
| Update Center (minified) | 875 | 862 (n/c) | 1.02× | Tie |
| Update Center (prettified) | 1,269 | 906 | 1.40× | Win |
| Apache Builds Small (minified) | 1,503 | 1,090 | 1.38× | Win |
| Apache Builds Small (prettified) | 1,589 | 1,272 (n/c) | 1.25× | Win |
| Canada Small (minified) | 727 | 667 | 1.09× | Win |
| Canada Small (prettified) | 1,505 | 1,375 | 1.09× | Win |
| CitmCatalog Small (minified) | 1,192 | 966 | 1.23× | Win |
| CitmCatalog Small (prettified) | 1,895 | 1,592 | 1.19× | Win |
| Discord Small (minified) | 1,607 (n/c) | 1,118 | 1.44× | Win |
| Discord Small (prettified) | 2,015 | 1,510 | 1.33× | Win |
| Github Events Small (minified) | 1,615 | 1,119 | 1.44× | Win |
| Github Events Small (prettified) | 1,402 (n/c) | 1,396 | 1.00× | Tie |
| Google Maps Response Small (minified) | 1,226 | 1,025 | 1.20× | Win |
| Google Maps Response Small (prettified) | 2,142 | 1,787 (n/c) | 1.20× | Win |
| Instruments Small (minified) | 1,548 | 1,179 | 1.31× | Win |
| Instruments Small (prettified) | 2,520 | 1,824 | 1.38× | Win |
| Marine IK Small (minified) | 636 | 522 | 1.22× | Win |
| Marine IK Small (prettified) | 2,049 | 1,666 | 1.23× | Win |
| Mesh Small (minified) | 730 | 568 | 1.29× | Win |
| Mesh Small (prettified) | 1,217 (n/c) | 975 | 1.25× | Win |
| Semantic Scholar Small (minified) | 1,669 | 1,209 | 1.38× | Win |
| Semantic Scholar Small (prettified) | 1,880 | 1,319 (n/c) | 1.43× | Win |
| Twitter Small (minified) | 1,921 | 1,171 | 1.64× | Win |
| Twitter Small (prettified) | 2,443 | 1,609 | 1.52× | Win |
| Update Center Small (minified) | 1,997 | 1,643 | 1.22× | Win |
| Update Center Small (prettified) | 1,519 (n/c) | 2,075 | 0.73× | **Loss** |

With new objects, our two-stage path wins 75 of 96 tests, ties 3 and loses 18. With reused objects, it wins 83, ties 4 and loses 9. Our fused path wins 92, ties 1 and loses 3 with new objects, and wins 94 and loses 2 with reused ones.

### 2.6 Partial reading

`partialRead` is a mode where the skipping of individual members that exist within the JSON document, but not within your intended destinations in C++ structures, is done efficiently, by applying our two-stage architecture. It is meant for when you intend to parse less than the entire document. The sweep has a version of every test document that only reads some of the members, without assuming their order. Both of our paths run it, and simdjson On Demand reads the same members.

We generally don't exclude any potential path when exploring possible "winning paths" when trying to optimize something within a given library, so even though partial reading is the workload that the tape exists for, we also gave the fused path SIMD skipping (§5).

Freshly allocated, the fused path wins 136 of the 144 sparse tests on AVX2. On the M1 it wins 64 of 96, and the tape wins 24. The fused path's largest lead is on minified Marine IK, at 4.4× to 6.3×. §2.8 has the AVX-512 results.

We would say to enable `partialRead` whenever you are parsing documents that appear to run more rapidly with it than with our fused path, in the benchmarks presented here, or when tested on your own hardware.

Against simdjson On Demand, the faster Jsonifier path wins 238 of the 240 freshly allocated tests, ties 1 and loses 1, both on the M1.

In the per-test tables, each cell gives the fused path's throughput divided by the two-stage path's, then the faster Jsonifier path's divided by simdjson On Demand's. Rows marked n/c contain a result that did not converge.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 43 | 2 | 3 | 46 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 0 | 1 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 46 | 0 | 2 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 33 | 6 | 9 | 29 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 31 | 2 | 15 | 36 of 48 |
| **Aggregate** | **200** | **10** | **30** | **207 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 47 / 0 / 1 | 45 / 0 / 3 |
| macOS / Clang 23.1 (Apple M1, NEON) | 47 / 1 / 0 | 40 / 2 / 6 |
| **Aggregate** | **238 / 1 / 1** | **229 / 2 / 9** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.18× / 1.42× | 1.34× / 1.43× | 1.23× / 1.52× | 0.86× / 1.54× | 0.96× / 1.04× |
| Apache Builds (prettified) | 1.11× / 1.17× | 1.32× / 1.21× | 1.18× / 1.29× | 1.02× / 1.20× (n/c) | 1.07× / 1.09× (n/c) |
| Canada (minified) | 3.38× / 4.38× | 3.65× / 4.49× | 3.28× / 4.13× | 2.55× / 3.03× | 2.88× / 4.18× (n/c) |
| Canada (prettified) | 2.72× / 3.35× | 2.68× / 3.13× | 2.49× / 2.93× | 2.11× / 2.25× (n/c) | 1.79× / 2.23× (n/c) |
| CitmCatalog (minified) | 1.59× / 2.01× | 1.52× / 1.78× | 1.80× / 1.96× | 1.69× / 1.89× | 1.61× / 1.66× |
| CitmCatalog (prettified) | 2.04× / 2.48× | 1.96× / 2.27× | 1.90× / 2.18× | 1.82× / 2.15× | 1.66× / 2.10× |
| Discord (minified) | 1.11× / 1.49× | 1.31× / 1.39× | 1.26× / 1.50× | 1.27× / 1.58× | 1.16× / 1.13× |
| Discord (prettified) | 1.17× / 1.39× | 1.25× / 1.24× | 1.20× / 1.35× | 1.07× / 1.35× | 1.37× / 1.31× |
| Github Events (minified) | 1.27× / 1.79× | 1.40× / 1.73× | 1.28× / 1.63× | 1.12× / 1.53× (n/c) | 1.10× / 1.65× |
| Github Events (prettified) | 1.19× / 1.51× | 1.43× / 1.57× | 1.30× / 1.48× | 1.24× / 1.50× | 1.00× / 1.24× |
| Google Maps Response (minified) | 1.21× / 2.11× | 1.16× / 1.31× | 1.04× / 1.32× | 1.02× / 1.36× | 1.14× / 1.17× (n/c) |
| Google Maps Response (prettified) | 0.97× / 1.65× | 0.99× / 1.06× | 0.91× / 1.18× | 0.98× / 1.37× | 0.96× / 1.19× (n/c) |
| Instruments (minified) | 1.64× / 2.00× | 1.54× / 1.54× | 1.43× / 1.54× | 1.40× / 1.33× | 1.50× / 1.34× |
| Instruments (prettified) | 1.40× / 1.61× | 1.38× / 1.35× | 1.30× / 1.40× | 1.19× / 1.33× | 1.25× / 1.18× |
| Marine IK (minified) | 6.29× / 6.74× | 5.78× / 7.08× | 5.67× / 6.87× | 5.68× / 6.29× (n/c) | 4.43× / 5.64× (n/c) |
| Marine IK (prettified) | 2.63× / 3.11× | 2.43× / 2.74× | 2.53× / 2.91× | 2.52× / 2.57× (n/c) | 2.03× / 2.25× (n/c) |
| Mesh (minified) | 1.38× / 1.69× | 1.41× / 1.70× | 1.49× / 1.62× | 1.44× / 1.68× | 1.33× / 1.63× |
| Mesh (prettified) | 1.04× / 1.19× | 1.13× / 1.35× | 1.28× / 1.39× | 1.32× / 1.48× | 1.28× / 1.52× (n/c) |
| Semantic Scholar (minified) | 1.26× / 1.46× | 1.31× / 1.41× | 1.30× / 1.43× | 1.08× / 1.23× (n/c) | 0.93× / 1.48× (n/c) |
| Semantic Scholar (prettified) | 1.23× / 1.39× (n/c) | 1.27× / 1.31× | 1.21× / 1.34× | 1.25× / 1.31× (n/c) | 1.05× / 1.37× |
| Twitter (minified) | 1.35× / 2.32× | 1.40× / 1.73× | 1.32× / 1.67× | 1.18× / 1.79× | 1.01× / 1.30× (n/c) |
| Twitter (prettified) | 1.34× / 2.09× | 1.39× / 1.59× | 1.29× / 1.53× | 1.47× / 1.59× | 1.23× / 1.39× |
| Update Center (minified) | 1.02× / 1.18× | 1.07× / 1.11× | 1.04× / 1.12× | 0.75× / 1.27× | 0.74× / 1.04× (n/c) |
| Update Center (prettified) | 1.09× / 1.16× | 1.07× / 1.07× | 1.05× / 1.12× | 1.01× / 0.93× (n/c) | 0.75× / 1.11× |
| Apache Builds Small (minified) | 1.18× / 2.08× | 1.51× / 1.79× | 1.37× / 1.68× | 0.95× / 1.45× (n/c) | 0.92× / 1.19× |
| Apache Builds Small (prettified) | 1.05× / 1.64× | 1.23× / 1.30× | 1.22× / 1.35× | 1.00× / 1.38× | 0.98× / 0.98× (n/c) |
| Canada Small (minified) | 2.13× / 2.75× | 2.75× / 2.93× | 2.57× / 3.02× | 2.02× / 2.47× | 1.99× / 2.27× |
| Canada Small (prettified) | 1.79× / 2.28× | 1.91× / 2.17× | 1.75× / 2.07× | 1.66× / 1.91× | 1.58× / 1.83× |
| CitmCatalog Small (minified) | 1.40× / 1.80× | 1.49× / 1.68× | 1.45× / 1.72× | 1.37× / 1.64× | 1.23× / 1.55× |
| CitmCatalog Small (prettified) | 1.36× / 1.82× | 1.39× / 1.58× | 1.32× / 1.52× | 1.43× / 1.75× | 1.32× / 1.53× |
| Discord Small (minified) | 1.25× / 1.52× (n/c) | 1.37× / 1.36× | 1.36× / 1.53× | 1.10× / 1.38× | 1.03× / 1.18× |
| Discord Small (prettified) | 1.12× / 1.31× | 1.27× / 1.19× | 1.29× / 1.32× | 1.07× / 1.33× | 1.07× / 1.10× |
| Github Events Small (minified) | 1.12× / 1.46× | 1.45× / 1.53× | 1.39× / 1.56× | 0.90× / 1.34× (n/c) | 0.89× / 1.23× |
| Github Events Small (prettified) | 1.13× / 1.34× | 1.29× / 1.22× | 1.20× / 1.27× | 1.01× / 1.36× (n/c) | 0.97× / 1.05× |
| Google Maps Response Small (minified) | 1.20× / 1.94× | 1.23× / 1.36× | 1.18× / 1.50× | 1.03× / 1.25× | 0.93× / 1.16× |
| Google Maps Response Small (prettified) | 0.98× / 1.49× | 1.07× / 1.07× | 0.95× / 1.13× | 0.88× / 1.47× (n/c) | 0.77× / 1.21× |
| Instruments Small (minified) | 1.79× / 2.00× | 1.69× / 1.69× | 1.58× / 1.74× | 1.37× / 1.63× | 1.40× / 1.77× |
| Instruments Small (prettified) | 1.29× / 1.51× | 1.43× / 1.39× | 1.30× / 1.42× | 1.39× / 1.50× | 1.26× / 1.40× |
| Marine IK Small (minified) | 2.30× / 2.46× | 2.84× / 3.00× | 2.77× / 2.98× | 2.80× / 3.18× (n/c) | 2.60× / 2.75× |
| Marine IK Small (prettified) | 1.82× / 2.13× | 2.00× / 2.35× | 1.84× / 2.25× | 2.36× / 1.80× (n/c) | 2.21× / 1.72× |
| Mesh Small (minified) | 1.19× / 2.13× | 1.29× / 1.48× | 1.31× / 1.62× | 0.60× / 1.16× (n/c) | 1.12× / 1.50× |
| Mesh Small (prettified) | 0.96× / 1.79× | 1.09× / 1.22× | 1.14× / 1.33× | 1.23× / 1.49× | 1.11× / 1.84× |
| Semantic Scholar Small (minified) | 1.18× / 1.79× | 1.38× / 1.44× | 1.23× / 1.44× | 1.02× / 1.25× (n/c) | 0.81× / 1.31× |
| Semantic Scholar Small (prettified) | 1.11× / 1.57× | 1.22× / 1.19× | 1.03× / 1.16× | 0.83× / 1.44× (n/c) | 0.93× / 1.09× |
| Twitter Small (minified) | 1.21× / 1.66× | 1.24× / 1.30× | 1.21× / 1.35× | 1.28× / 1.35× (n/c) | 1.02× / 1.21× |
| Twitter Small (prettified) | 1.13× / 1.40× | 1.19× / 1.16× | 1.10× / 1.19× | 1.11× / 1.12× | 1.07× / 1.17× |
| Update Center Small (minified) | 1.11× / 1.28× | 1.32× / 1.25× | 1.14× / 1.25× | 0.77× / 1.36× (n/c) | 0.77× / 1.13× |
| Update Center Small (prettified) | 1.08× / 1.17× | 1.28× / 1.12× | 1.15× / 1.21× | 0.84× / 1.44× | 0.79× / 1.03× |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 44 | 1 | 3 | 47 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 0 | 1 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 30 | 7 | 11 | 30 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 36 | 2 | 10 | 32 of 48 |
| **Aggregate** | **202** | **10** | **28** | **205 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 46 / 1 / 1 | 42 / 4 / 2 |
| macOS / Clang 23.1 (Apple M1, NEON) | 46 / 1 / 1 | 40 / 1 / 7 |
| **Aggregate** | **236 / 2 / 2** | **226 / 5 / 9** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.31× / 1.56× | 1.49× / 1.50× | 1.33× / 1.70× | 0.94× / 1.45× | 1.02× / 1.09× |
| Apache Builds (prettified) | 1.13× / 1.15× | 1.36× / 1.22× | 1.22× / 1.34× | 0.99× / 1.43× (n/c) | 0.93× / 1.13× |
| Canada (minified) | 3.32× / 4.26× | 3.43× / 4.36× | 3.32× / 4.17× | 2.46× / 2.98× (n/c) | 2.09× / 3.54× (n/c) |
| Canada (prettified) | 2.71× / 3.21× | 2.58× / 3.02× | 2.49× / 2.91× | 1.62× / 1.85× (n/c) | 1.58× / 2.02× (n/c) |
| CitmCatalog (minified) | 1.62× / 1.89× | 1.53× / 1.80× | 1.82× / 1.96× | 1.84× / 2.05× | 1.68× / 1.80× |
| CitmCatalog (prettified) | 1.95× / 2.32× | 1.95× / 2.30× | 1.92× / 2.21× | 1.82× / 2.20× | 1.82× / 1.95× (n/c) |
| Discord (minified) | 1.29× / 1.55× | 1.43× / 1.44× | 1.34× / 1.62× | 1.21× / 1.69× | 1.00× / 1.04× |
| Discord (prettified) | 1.18× / 1.35× | 1.31× / 1.27× | 1.23× / 1.41× | 1.10× / 1.37× | 1.12× / 0.98× |
| Github Events (minified) | 1.25× / 1.68× | 1.42× / 1.68× | 1.32× / 1.64× | 1.08× / 1.85× | 1.33× / 1.41× (n/c) |
| Github Events (prettified) | 1.28× / 1.51× | 1.42× / 1.53× | 1.29× / 1.44× | 1.24× / 1.39× | 1.08× / 1.13× |
| Google Maps Response (minified) | 1.31× / 2.10× | 1.21× / 1.36× | 1.03× / 1.30× | 0.95× / 1.32× | 1.04× / 1.18× |
| Google Maps Response (prettified) | 1.07× / 1.64× | 0.97× / 1.06× | 0.90× / 1.17× | 1.03× / 1.44× | 1.11× / 1.07× (n/c) |
| Instruments (minified) | 1.81× / 1.98× | 1.58× / 1.55× | 1.45× / 1.57× | 1.39× / 1.41× | 1.77× / 1.74× (n/c) |
| Instruments (prettified) | 1.39× / 1.60× | 1.40× / 1.35× | 1.32× / 1.42× | 1.27× / 1.60× | 1.46× / 1.41× |
| Marine IK (minified) | 6.05× / 6.48× | 5.82× / 6.98× | 5.76× / 6.89× | 6.65× / 5.68× | 7.69× / 6.19× (n/c) |
| Marine IK (prettified) | 2.68× / 3.21× | 2.46× / 2.80× | 2.52× / 2.88× | 2.22× / 2.01× (n/c) | 1.83× / 2.49× (n/c) |
| Mesh (minified) | 1.45× / 1.61× | 1.45× / 1.66× | 1.48× / 1.54× | 1.40× / 1.64× (n/c) | 1.33× / 1.26× (n/c) |
| Mesh (prettified) | 0.98× / 1.18× | 1.14× / 1.30× | 1.29× / 1.32× | 1.27× / 1.64× | 1.20× / 1.33× (n/c) |
| Semantic Scholar (minified) | 1.23× / 1.43× | 1.34× / 1.42× | 1.32× / 1.42× | 1.07× / 1.29× (n/c) | 1.01× / 1.40× (n/c) |
| Semantic Scholar (prettified) | 1.25× / 1.38× | 1.28× / 1.30× | 1.23× / 1.34× | 1.23× / 1.44× (n/c) | 1.06× / 1.30× (n/c) |
| Twitter (minified) | 1.32× / 2.51× | 1.40× / 1.73× | 1.33× / 1.71× | 1.14× / 1.56× | 1.06× / 1.40× |
| Twitter (prettified) | 1.29× / 2.16× | 1.41× / 1.59× | 1.31× / 1.55× | 1.61× / 1.52× | 1.23× / 1.58× (n/c) |
| Update Center (minified) | 0.97× / 1.19× | 1.10× / 1.10× | 0.99× / 1.08× | 0.71× / 1.21× (n/c) | 0.61× / 1.28× |
| Update Center (prettified) | 1.07× / 1.14× | 1.07× / 1.02× | 1.04× / 1.08× | 0.91× / 0.97× (n/c) | 0.76× / 1.22× |
| Apache Builds Small (minified) | 1.09× / 1.47× | 1.53× / 1.51× | 1.38× / 1.54× | 0.84× / 1.32× | 0.86× / 1.05× |
| Apache Builds Small (prettified) | 1.05× / 1.24× | 1.23× / 1.10× | 1.25× / 1.25× | 0.81× / 1.24× (n/c) | 0.88× / 2.80× |
| Canada Small (minified) | 2.42× / 3.03× | 2.78× / 2.99× | 2.66× / 3.04× | 2.00× / 2.47× | 2.08× / 2.43× |
| Canada Small (prettified) | 1.92× / 2.46× | 1.90× / 2.17× | 1.78× / 2.10× | 1.72× / 2.03× | 1.79× / 1.88× |
| CitmCatalog Small (minified) | 1.47× / 1.87× | 1.48× / 1.62× | 1.44× / 1.70× | 1.35× / 1.51× | 1.25× / 1.49× |
| CitmCatalog Small (prettified) | 1.46× / 1.92× | 1.38× / 1.50× | 1.32× / 1.45× | 1.47× / 1.51× (n/c) | 1.16× / 1.11× |
| Discord Small (minified) | 1.34× / 1.21× | 1.41× / 1.31× | 1.37× / 1.41× | 1.14× / 1.33× | 1.02× / 1.07× |
| Discord Small (prettified) | 1.18× / 1.06× | 1.27× / 1.10× | 1.26× / 1.22× | 1.00× / 1.15× | 1.06× / 1.03× |
| Github Events Small (minified) | 1.02× / 1.22× | 1.43× / 1.46× | 1.34× / 1.54× | 1.03× / 1.20× | 0.95× / 1.36× |
| Github Events Small (prettified) | 1.16× / 1.32× | 1.34× / 1.21× | 1.21× / 1.22× | 0.95× / 1.06× (n/c) | 1.10× / 0.99× (n/c) |
| Google Maps Response Small (minified) | 1.18× / 1.91× | 1.24× / 1.34× | 1.17× / 1.43× | 0.98× / 1.30× | 1.04× / 1.16× |
| Google Maps Response Small (prettified) | 1.01× / 1.52× | 1.06× / 1.04× | 0.95× / 1.10× | 0.88× / 1.29× | 1.02× / 1.02× (n/c) |
| Instruments Small (minified) | 1.91× / 1.90× | 1.67× / 1.59× | 1.60× / 1.70× | 1.42× / 1.48× | 1.42× / 1.53× |
| Instruments Small (prettified) | 1.35× / 1.42× | 1.46× / 1.32× | 1.30× / 1.35× | 1.41× / 1.46× | 1.25× / 1.27× |
| Marine IK Small (minified) | 2.64× / 2.78× | 2.91× / 3.04× | 2.81× / 3.06× | 3.15× / 2.92× | 2.44× / 2.71× |
| Marine IK Small (prettified) | 1.84× / 2.11× | 1.98× / 2.36× | 1.83× / 2.29× | 4.91× / 2.00× | 1.68× / 1.72× (n/c) |
| Mesh Small (minified) | 1.26× / 1.39× | 1.29× / 1.28× | 1.33× / 1.40× | 1.32× / 1.36× (n/c) | 1.15× / 1.30× |
| Mesh Small (prettified) | 0.95× / 1.26× | 1.10× / 1.07× | 1.17× / 1.16× | 1.20× / 1.19× | 1.22× / 1.20× |
| Semantic Scholar Small (minified) | 1.21× / 1.75× | 1.47× / 1.45× | 1.27× / 1.43× | 0.87× / 1.41× (n/c) | 0.88× / 1.22× |
| Semantic Scholar Small (prettified) | 1.06× / 1.46× | 1.22× / 1.16× | 1.05× / 1.15× | 1.01× / 1.03× | 0.80× / 1.04× |
| Twitter Small (minified) | 1.16× / 1.63× | 1.23× / 1.27× | 1.23× / 1.40× | 0.93× / 1.19× (n/c) | 1.06× / 1.23× |
| Twitter Small (prettified) | 1.17× / 1.46× (n/c) | 1.22× / 1.15× | 1.10× / 1.16× | 0.86× / 1.30× (n/c) | 1.08× / 1.15× |
| Update Center Small (minified) | 1.10× / 1.29× | 1.32× / 1.26× | 1.15× / 1.31× | 0.75× / 1.30× (n/c) | 0.74× / 1.15× |
| Update Center Small (prettified) | 1.12× / 1.21× | 1.26× / 1.07× | 1.15× / 1.20× | 0.97× / 1.30× (n/c) | 0.77× / 1.07× |

### 2.7 Validation

The sweep's "Validate" test checks that a 617 KiB document is well-formed, without storing anything, against Glaze's validator. simdjson is not registered for it, and it runs freshly allocated only. Jsonifier uses a separate validator here that builds no tape, unless it has to locate an error. It wins on four of the five builds, by 1.25× to 2.67×, and ties on macOS/GCC, where neither result converged:

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 5,125 | 2,455 | 2.09× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 5,109 | 2,714 | 1.88× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 5,714 | 2,137 | 2.67× | Win |
| macOS / GCC 16.2 (Apple M1, NEON) | 1,469 (n/c) | 1,464 (n/c) | 1.00× | Tie |
| macOS / Clang 23.1 (Apple M1, NEON) | 1,467 (n/c) | 1,172 (n/c) | 1.25× | Win |

### 2.8 AVX-512 builds

At one point we performed poorly on Intel CPUs compared to AMD for AVX-512, and we wanted to ensure that we covered our bases across both microarchitectures. So the same tests also ran on six AVX-512 builds, with MSVC, Clang and GCC on each.

On full parses the fused path wins 237 of 288 tests, ties 8 and loses 43, mostly on the same number-heavy documents as before. Against simdjson, the faster Jsonifier path wins 315 of 318, ties 1 and loses 2.

On partial reads the tape does much better than it does on AVX2: it wins 95 of 288, while the fused path wins 188 and ties 5.

Against simdjson's reflection reader, our two-stage path wins 34 of 48 on AMD, with 2 ties, and 36 of 48 on Intel, with 3 ties. All of these are with freshly allocated objects, and the reused results are in the tables below.

- **AMD:** EPYC 9V45 (Zen 5), from the Json-Performance branch `benchmarking-avx512-amd-main`.
- **Intel:** Xeon 6975P-C on Linux and Xeon Platinum 8573C, an older one, on Windows, from `benchmarking-avx512-intel-main`.
- **Versions:** the same compilers and commits as §2.1. The sweep ran on December 29 and 30, 2026.
- **Comparing:** these are shared virtual machines with different CPUs, so only compare results within one build, and not against the AVX2 ones.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 37 | 2 | 9 | 44 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 36 | 2 | 10 | 47 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 40 | 1 | 7 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 39 | 1 | 8 | 45 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 42 | 0 | 6 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 43 | 2 | 3 | 48 of 48 |
| **Aggregate** | **237** | **8** | **43** | **279 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 50 / 1 / 2 | 50 / 1 / 2 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 52 / 0 / 1 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 52 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| **Aggregate** | **315 / 1 / 2** | **313 / 1 / 4** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,811 | n/a | 383 (n/c) | n/a | n/a | Win |
| Double (POD) | 634 | n/a | 282 (n/c) | n/a | n/a | Win |
| Int64 (POD) | 670 | n/a | 234 | n/a | n/a | Win |
| String (POD) | 655 (n/c) | n/a | 349 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 641 | n/a | 245 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 980 | 905 | 793 | 1.08× | Fused | Win |
| Apache Builds (prettified) | 1,138 | 1,057 | 1,018 | 1.08× | Fused | Win |
| Canada (minified) | 239 | 240 | 198 (n/c) | 1.00× | Tie | Win |
| Canada (prettified) | 547 | 583 | 452 | 0.94× | Two-stage | Win |
| CitmCatalog (minified) | 1,247 | 1,008 | 607 | 1.24× | Fused | Win |
| CitmCatalog (prettified) | 2,233 | 2,127 | 1,371 | 1.05× | Fused | Win |
| Discord (minified) | 1,085 | 1,030 | 801 | 1.05× | Fused | Win |
| Discord (prettified) | 1,552 | 1,421 | 1,157 | 1.09× | Fused | Win |
| Github Events (minified) | 1,123 | 1,014 | 700 | 1.11× | Fused | Win |
| Github Events (prettified) | 1,244 | 1,156 | 834 | 1.08× | Fused | Win |
| Google Maps Response (minified) | 1,455 | 1,199 | 661 (n/c) | 1.21× | Fused | Win |
| Google Maps Response (prettified) | 2,397 | 2,135 | 1,321 | 1.12× | Fused | Win |
| Instruments (minified) | 1,548 | 1,183 | 844 | 1.31× | Fused | Win |
| Instruments (prettified) | 2,087 | 1,931 | 1,452 | 1.08× | Fused | Win |
| Marine IK (minified) | 619 | 582 | 218 | 1.06× | Fused | Win |
| Marine IK (prettified) | 1,851 | 2,164 | 840 | 0.86× | Two-stage | Win |
| Mesh (minified) | 1,172 | 1,058 | 582 | 1.11× | Fused | Win |
| Mesh (prettified) | 1,358 | 1,767 | 899 | 0.77× | Two-stage | Win |
| Semantic Scholar (minified) | 530 (n/c) | 443 (n/c) | 439 | 1.20× | Fused | Win |
| Semantic Scholar (prettified) | 565 (n/c) | 562 (n/c) | 551 | 1.00× | Tie | Tie |
| Twitter (minified) | 1,343 | 1,118 | 1,145 | 1.20× | Fused | Win |
| Twitter (prettified) | 1,509 | 1,416 | 1,423 | 1.07× | Fused | Win |
| Update Center (minified) | 672 | 624 | 602 | 1.08× | Fused | Win |
| Update Center (prettified) | 789 | 812 | 829 | 0.97× | Two-stage | Loss |
| Apache Builds Small (minified) | 1,334 | 1,163 | 834 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 1,507 | 1,334 | 1,032 | 1.13× | Fused | Win |
| Canada Small (minified) | 241 | 250 | 179 | 0.96× | Two-stage | Win |
| Canada Small (prettified) | 559 | 567 | 438 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 652 | 560 | 444 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 1,017 | 968 | 790 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,063 | 970 | 706 | 1.10× | Fused | Win |
| Discord Small (prettified) | 1,338 | 1,248 | 965 | 1.07× | Fused | Win |
| Github Events Small (minified) | 1,208 | 1,035 | 643 | 1.17× | Fused | Win |
| Github Events Small (prettified) | 1,320 | 1,204 | 826 | 1.10× | Fused | Win |
| Google Maps Response Small (minified) | 1,270 | 1,088 | 617 | 1.17× | Fused | Win |
| Google Maps Response Small (prettified) | 2,250 | 2,043 | 1,290 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,529 | 1,125 | 843 | 1.36× | Fused | Win |
| Instruments Small (prettified) | 1,973 | 1,767 | 1,344 | 1.12× | Fused | Win |
| Marine IK Small (minified) | 238 | 222 | 187 | 1.07× | Fused | Win |
| Marine IK Small (prettified) | 785 | 848 | 704 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 285 | 286 | 185 | 0.99× | Two-stage | Win |
| Mesh Small (prettified) | 455 | 483 | 320 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,582 | 1,364 | 1,044 | 1.16× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,704 | 1,598 | 1,298 | 1.07× | Fused | Win |
| Twitter Small (minified) | 1,602 | 1,271 | 1,419 | 1.26× | Fused | Win |
| Twitter Small (prettified) | 1,744 | 1,648 | 1,927 | 1.06× | Fused | Loss |
| Update Center Small (minified) | 1,438 | 1,293 | 1,214 | 1.11× | Fused | Win |
| Update Center Small (prettified) | 1,541 | 1,453 | 1,422 | 1.06× | Fused | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,128 | n/a | 505 | n/a | n/a | Win |
| Double (POD) | 791 | n/a | 425 | n/a | n/a | Win |
| Int64 (POD) | 603 | n/a | 244 | n/a | n/a | Win |
| String (POD) | 1,958 | n/a | 1,278 | n/a | n/a | Win |
| Uint64 (POD) | 634 | n/a | 239 | n/a | n/a | Win |
| Apache Builds (minified) | 1,506 | 1,395 | 1,247 | 1.08× | Fused | Win |
| Apache Builds (prettified) | 1,879 | 1,609 | 1,627 | 1.17× | Fused | Win |
| Canada (minified) | 863 | 861 | 724 | 1.00× | Tie | Win |
| Canada (prettified) | 1,867 | 1,811 | 1,673 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 2,078 | 1,753 | 1,403 | 1.19× | Fused | Win |
| CitmCatalog (prettified) | 3,485 | 3,505 | 2,903 | 0.99× | Two-stage | Win |
| Discord (minified) | 2,255 | 1,965 | 1,434 | 1.15× | Fused | Win |
| Discord (prettified) | 2,816 | 2,653 | 2,069 | 1.06× | Fused | Win |
| Github Events (minified) | 1,903 | 1,626 | 1,626 | 1.17× | Fused | Win |
| Github Events (prettified) | 2,067 | 2,041 | 1,933 | 1.01× | Fused | Win |
| Google Maps Response (minified) | 2,219 | 2,033 | 1,301 | 1.09× | Fused | Win |
| Google Maps Response (prettified) | 3,463 | 3,205 | 2,580 | 1.08× | Fused | Win |
| Instruments (minified) | 2,903 | 2,577 | 1,643 | 1.13× | Fused | Win |
| Instruments (prettified) | 3,824 | 3,778 | 2,811 | 1.01× | Fused | Win |
| Marine IK (minified) | 888 | 780 | 700 | 1.14× | Fused | Win |
| Marine IK (prettified) | 2,653 | 2,914 | 2,391 | 0.91× | Two-stage | Win |
| Mesh (minified) | 1,410 | 1,357 | 1,143 | 1.04× | Fused | Win |
| Mesh (prettified) | 2,006 | 2,150 | 1,940 | 0.93× | Two-stage | Win |
| Semantic Scholar (minified) | 1,303 | 1,275 | 895 (n/c) | 1.02× | Fused | Win |
| Semantic Scholar (prettified) | 1,659 | 1,154 | 1,261 | 1.44× | Fused | Win |
| Twitter (minified) | 1,885 | 1,841 | 1,676 | 1.02× | Fused | Win |
| Twitter (prettified) | 2,352 | 2,341 | 2,123 | 1.00× | Tie | Win |
| Update Center (minified) | 1,125 | 960 | 892 | 1.17× | Fused | Win |
| Update Center (prettified) | 1,354 | 1,243 | 1,148 | 1.09× | Fused | Win |
| Apache Builds Small (minified) | 3,125 | 2,760 | 2,031 | 1.13× | Fused | Win |
| Apache Builds Small (prettified) | 3,168 | 2,974 | 2,632 | 1.07× | Fused | Win |
| Canada Small (minified) | 900 | 927 | 729 | 0.97× | Two-stage | Win |
| Canada Small (prettified) | 1,977 | 1,939 | 1,614 | 1.02× | Fused | Win |
| CitmCatalog Small (minified) | 1,901 | 1,646 | 1,288 | 1.15× | Fused | Win |
| CitmCatalog Small (prettified) | 2,622 | 2,734 | 2,241 | 0.96× | Two-stage | Win |
| Discord Small (minified) | 2,199 | 1,918 | 1,429 | 1.15× | Fused | Win |
| Discord Small (prettified) | 2,547 | 2,447 | 1,912 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,601 | 2,213 | 1,661 | 0.72× | Two-stage | Win |
| Github Events Small (prettified) | 2,588 | 2,692 | 2,021 | 0.96× | Two-stage | Win |
| Google Maps Response Small (minified) | 2,349 | 2,001 | 1,368 | 1.17× | Fused | Win |
| Google Maps Response Small (prettified) | 3,508 | 3,234 | 2,662 | 1.08× | Fused | Win |
| Instruments Small (minified) | 2,802 | 2,436 | 1,542 | 1.15× | Fused | Win |
| Instruments Small (prettified) | 3,596 | 3,465 | 2,416 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 1,031 | 883 | 597 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 2,663 | 3,096 | 2,160 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 1,134 | 1,192 | 801 | 0.95× | Two-stage | Win |
| Mesh Small (prettified) | 1,670 | 1,914 | 1,393 | 0.87× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,233 | 2,897 | 2,205 | 1.12× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,616 | 3,465 | 2,713 | 1.04× | Fused | Win |
| Twitter Small (minified) | 2,702 | 2,383 | 2,042 | 1.13× | Fused | Win |
| Twitter Small (prettified) | 3,041 | 2,986 | 2,591 | 1.02× | Fused | Win |
| Update Center Small (minified) | 4,178 | 2,892 | 2,739 | 1.44× | Fused | Win |
| Update Center Small (prettified) | 3,837 | 3,384 | 3,131 | 1.13× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,697 | n/a | 526 | n/a | n/a | Win |
| Double (POD) | 825 | n/a | 440 | n/a | n/a | Win |
| Int64 (POD) | 728 | n/a | 249 | n/a | n/a | Win |
| String (POD) | 1,852 | n/a | 1,157 | n/a | n/a | Win |
| Uint64 (POD) | 706 | n/a | 265 | n/a | n/a | Win |
| Apache Builds (minified) | 1,542 | 1,641 | 1,389 | 0.94× | Two-stage | Win |
| Apache Builds (prettified) | 1,928 | 1,727 | 1,710 | 1.12× | Fused | Win |
| Canada (minified) | 969 | 918 | 816 | 1.06× | Fused | Win |
| Canada (prettified) | 1,916 | 1,928 | 1,712 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 2,240 | 2,012 | 1,494 | 1.11× | Fused | Win |
| CitmCatalog (prettified) | 3,950 | 4,079 | 3,310 | 0.97× | Two-stage | Win |
| Discord (minified) | 2,468 | 2,180 | 1,516 | 1.13× | Fused | Win |
| Discord (prettified) | 2,926 | 2,897 | 2,124 | 1.01× | Fused | Win |
| Github Events (minified) | 2,234 | 1,551 | 1,657 | 1.44× | Fused | Win |
| Github Events (prettified) | 2,358 | 1,843 | 2,056 | 1.28× | Fused | Win |
| Google Maps Response (minified) | 2,232 | 1,899 | 1,255 | 1.17× | Fused | Win |
| Google Maps Response (prettified) | 3,697 | 3,273 | 2,573 | 1.13× | Fused | Win |
| Instruments (minified) | 2,654 | 2,539 | 1,435 | 1.05× | Fused | Win |
| Instruments (prettified) | 3,646 | 3,645 | 2,361 | 1.00× | Tie | Win |
| Marine IK (minified) | 867 | 767 | 660 | 1.13× | Fused | Win |
| Marine IK (prettified) | 2,709 | 2,698 | 2,382 | 1.00× | Fused | Win |
| Mesh (minified) | 1,439 | 1,222 | 1,127 | 1.18× | Fused | Win |
| Mesh (prettified) | 2,003 | 2,107 | 1,944 | 0.95× | Two-stage | Win |
| Semantic Scholar (minified) | 1,529 | 1,271 | 1,177 | 1.20× | Fused | Win |
| Semantic Scholar (prettified) | 1,701 | 1,316 (n/c) | 1,381 | 1.29× | Fused | Win |
| Twitter (minified) | 2,032 | 1,691 | 1,465 | 1.20× | Fused | Win |
| Twitter (prettified) | 2,323 | 2,060 | 1,875 | 1.13× | Fused | Win |
| Update Center (minified) | 1,145 | 929 | 946 | 1.23× | Fused | Win |
| Update Center (prettified) | 1,412 | 1,081 | 1,165 | 1.31× | Fused | Win |
| Apache Builds Small (minified) | 2,677 | 2,515 | 2,023 | 1.06× | Fused | Win |
| Apache Builds Small (prettified) | 3,173 | 2,707 | 2,635 | 1.17× | Fused | Win |
| Canada Small (minified) | 996 | 959 | 788 | 1.04× | Fused | Win |
| Canada Small (prettified) | 2,041 | 2,101 | 1,748 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,149 | 1,736 | 1,311 | 1.24× | Fused | Win |
| CitmCatalog Small (prettified) | 2,874 | 2,775 | 2,270 | 1.04× | Fused | Win |
| Discord Small (minified) | 2,143 | 1,796 | 1,351 | 1.19× | Fused | Win |
| Discord Small (prettified) | 2,457 | 2,209 | 1,811 | 1.11× | Fused | Win |
| Github Events Small (minified) | 2,473 | 1,873 | 1,678 | 1.32× | Fused | Win |
| Github Events Small (prettified) | 2,530 | 2,056 | 2,129 | 1.23× | Fused | Win |
| Google Maps Response Small (minified) | 2,279 | 1,951 | 1,333 | 1.17× | Fused | Win |
| Google Maps Response Small (prettified) | 3,620 | 3,277 | 2,590 | 1.10× | Fused | Win |
| Instruments Small (minified) | 2,852 | 2,465 | 1,302 | 1.16× | Fused | Win |
| Instruments Small (prettified) | 3,719 | 3,703 | 2,122 | 1.00× | Fused | Win |
| Marine IK Small (minified) | 969 | 890 | 604 | 1.09× | Fused | Win |
| Marine IK Small (prettified) | 2,732 | 2,948 | 2,171 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 1,289 | 1,183 | 801 | 1.09× | Fused | Win |
| Mesh Small (prettified) | 1,698 | 2,030 | 1,415 | 0.84× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,192 | 2,586 | 2,109 | 1.23× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,373 | 2,868 | 2,664 | 1.18× | Fused | Win |
| Twitter Small (minified) | 2,755 | 2,138 | 1,720 | 1.29× | Fused | Win |
| Twitter Small (prettified) | 2,994 | 2,556 | 2,204 | 1.17× | Fused | Win |
| Update Center Small (minified) | 4,027 | 2,637 | 2,665 | 1.53× | Fused | Win |
| Update Center Small (prettified) | 3,881 | 2,624 | 3,084 | 1.48× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 863 | n/a | 230 | n/a | n/a | Win |
| Double (POD) | 386 | n/a | 226 | n/a | n/a | Win |
| Int64 (POD) | 382 | n/a | 144 | n/a | n/a | Win |
| String (POD) | 632 | n/a | 474 | n/a | n/a | Win |
| Uint64 (POD) | 402 | n/a | 147 | n/a | n/a | Win |
| Apache Builds (minified) | 538 | 486 | 412 | 1.11× | Fused | Win |
| Apache Builds (prettified) | 675 | 588 | 533 | 1.15× | Fused | Win |
| Canada (minified) | 369 | 373 | 254 | 0.99× | Two-stage | Win |
| Canada (prettified) | 825 | 839 | 577 | 0.98× | Two-stage | Win |
| CitmCatalog (minified) | 950 | 733 | 385 | 1.29× | Fused | Win |
| CitmCatalog (prettified) | 1,562 | 1,495 | 813 | 1.04× | Fused | Win |
| Discord (minified) | 742 | 621 | 437 | 1.19× | Fused | Win |
| Discord (prettified) | 913 | 865 | 642 | 1.06× | Fused | Win |
| Github Events (minified) | 632 | 575 | 407 | 1.10× | Fused | Win |
| Github Events (prettified) | 718 | 655 | 492 | 1.10× | Fused | Win |
| Google Maps Response (minified) | 895 | 732 | 353 | 1.22× | Fused | Win |
| Google Maps Response (prettified) | 1,523 | 1,289 | 716 | 1.18× | Fused | Win |
| Instruments (minified) | 1,254 | 905 | 531 | 1.39× | Fused | Win |
| Instruments (prettified) | 1,619 | 1,442 | 871 | 1.12× | Fused | Win |
| Marine IK (minified) | 396 | 359 | 222 | 1.10× | Fused | Win |
| Marine IK (prettified) | 1,014 | 1,287 | 831 | 0.79× | Two-stage | Win |
| Mesh (minified) | 690 | 470 (n/c) | 327 | 1.47× | Fused | Win |
| Mesh (prettified) | 858 | 1,017 | 810 | 0.84× | Two-stage | Win |
| Semantic Scholar (minified) | 461 | 386 (n/c) | 360 (n/c) | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 524 | 460 | 450 (n/c) | 1.14× | Fused | Win |
| Twitter (minified) | 830 | 695 | 579 | 1.19× | Fused | Win |
| Twitter (prettified) | 941 | 873 | 758 | 1.08× | Fused | Win |
| Update Center (minified) | 437 | 386 | 318 | 1.13× | Fused | Win |
| Update Center (prettified) | 519 | 465 | 417 | 1.12× | Fused | Win |
| Apache Builds Small (minified) | 864 | 786 | 507 | 1.10× | Fused | Win |
| Apache Builds Small (prettified) | 1,015 | 944 | 621 | 1.07× | Fused | Win |
| Canada Small (minified) | 347 | 352 | 206 | 0.98× | Two-stage | Win |
| Canada Small (prettified) | 777 | 793 | 485 | 0.98× | Two-stage | Win |
| CitmCatalog Small (minified) | 524 | 459 | 336 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 802 | 799 | 596 | 1.00× | Tie | Win |
| Discord Small (minified) | 731 | 629 | 428 | 1.16× | Fused | Win |
| Discord Small (prettified) | 879 | 829 | 570 | 1.06× | Fused | Win |
| Github Events Small (minified) | 742 | 638 | 429 | 1.16× | Fused | Win |
| Github Events Small (prettified) | 821 | 772 | 524 | 1.06× | Fused | Win |
| Google Maps Response Small (minified) | 872 | 685 | 361 | 1.27× | Fused | Win |
| Google Maps Response Small (prettified) | 1,431 | 1,253 | 734 | 1.14× | Fused | Win |
| Instruments Small (minified) | 1,388 | 947 | 532 | 1.47× | Fused | Win |
| Instruments Small (prettified) | 1,655 | 1,512 | 880 | 1.09× | Fused | Win |
| Marine IK Small (minified) | 301 | 273 | 180 | 1.10× | Fused | Win |
| Marine IK Small (prettified) | 850 | 1,024 | 682 | 0.83× | Two-stage | Win |
| Mesh Small (minified) | 407 | 377 | 188 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 564 | 658 | 329 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 856 | 780 | 561 | 1.10× | Fused | Win |
| Semantic Scholar Small (prettified) | 977 | 926 | 690 | 1.06× | Fused | Win |
| Twitter Small (minified) | 1,005 | 840 | 766 | 1.20× | Fused | Win |
| Twitter Small (prettified) | 1,063 | 1,034 | 982 | 1.03× | Fused | Win |
| Update Center Small (minified) | 930 | 832 | 751 | 1.12× | Fused | Win |
| Update Center Small (prettified) | 982 | 926 | 885 | 1.06× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,127 | n/a | 403 | n/a | n/a | Win |
| Double (POD) | 602 | n/a | 359 | n/a | n/a | Win |
| Int64 (POD) | 535 | n/a | 190 | n/a | n/a | Win |
| String (POD) | 1,555 | n/a | 1,076 | n/a | n/a | Win |
| Uint64 (POD) | 574 | n/a | 193 | n/a | n/a | Win |
| Apache Builds (minified) | 1,236 | 1,139 | 1,079 | 1.08× | Fused | Win |
| Apache Builds (prettified) | 1,594 | 1,237 | 1,390 | 1.29× | Fused | Win |
| Canada (minified) | 764 | 731 | 621 | 1.05× | Fused | Win |
| Canada (prettified) | 1,601 | 1,562 | 1,402 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,560 | 1,291 | 1,041 | 1.21× | Fused | Win |
| CitmCatalog (prettified) | 2,618 | 2,492 | 2,124 | 1.05× | Fused | Win |
| Discord (minified) | 1,793 | 1,516 | 1,165 | 1.18× | Fused | Win |
| Discord (prettified) | 2,235 | 2,069 | 1,728 | 1.08× | Fused | Win |
| Github Events (minified) | 1,573 | 1,250 | 1,202 | 1.26× | Fused | Win |
| Github Events (prettified) | 1,834 | 1,459 | 1,462 | 1.26× | Fused | Win |
| Google Maps Response (minified) | 1,851 | 1,429 | 1,028 | 1.30× | Fused | Win |
| Google Maps Response (prettified) | 2,667 | 2,417 | 2,061 | 1.10× | Fused | Win |
| Instruments (minified) | 2,011 | 1,901 | 1,456 | 1.06× | Fused | Win |
| Instruments (prettified) | 2,892 | 2,778 | 2,339 | 1.04× | Fused | Win |
| Marine IK (minified) | 606 | 549 | 529 | 1.11× | Fused | Win |
| Marine IK (prettified) | 1,821 | 2,011 | 1,924 | 0.91× | Two-stage | Win |
| Mesh (minified) | 1,178 | 1,040 | 938 | 1.13× | Fused | Win |
| Mesh (prettified) | 1,593 | 1,609 | 1,473 | 0.99× | Two-stage | Win |
| Semantic Scholar (minified) | 1,272 | 1,158 | 1,037 | 1.10× | Fused | Win |
| Semantic Scholar (prettified) | 1,438 | 1,317 | 1,245 | 1.09× | Fused | Win |
| Twitter (minified) | 1,634 | 1,497 | 1,306 | 1.09× | Fused | Win |
| Twitter (prettified) | 2,009 | 1,850 | 1,699 | 1.09× | Fused | Win |
| Update Center (minified) | 924 | 774 | 685 | 1.19× | Fused | Win |
| Update Center (prettified) | 1,076 | 934 | 879 | 1.15× | Fused | Win |
| Apache Builds Small (minified) | 1,724 | 1,458 | 1,199 | 1.18× | Fused | Win |
| Apache Builds Small (prettified) | 1,823 | 1,724 | 1,507 | 1.06× | Fused | Win |
| Canada Small (minified) | 728 | 703 | 562 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,549 | 1,560 | 1,304 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,032 | 973 | 798 | 1.06× | Fused | Win |
| CitmCatalog Small (prettified) | 1,637 | 1,662 | 1,401 | 0.98× | Two-stage | Win |
| Discord Small (minified) | 1,267 | 1,181 | 938 | 1.07× | Fused | Win |
| Discord Small (prettified) | 1,540 | 1,528 | 1,271 | 1.01× | Fused | Win |
| Github Events Small (minified) | 1,111 | 1,082 | 848 | 1.03× | Fused | Win |
| Github Events Small (prettified) | 1,358 | 1,273 | 1,081 | 1.07× | Fused | Win |
| Google Maps Response Small (minified) | 1,703 | 1,293 | 982 | 1.32× | Fused | Win |
| Google Maps Response Small (prettified) | 2,469 | 2,274 | 1,964 | 1.09× | Fused | Win |
| Instruments Small (minified) | 1,517 | 1,448 | 1,129 | 1.05× | Fused | Win |
| Instruments Small (prettified) | 2,311 | 2,236 | 1,838 | 1.03× | Fused | Win |
| Marine IK Small (minified) | 638 | 599 | 417 | 1.06× | Fused | Win |
| Marine IK Small (prettified) | 1,749 | 2,131 | 1,534 | 0.82× | Two-stage | Win |
| Mesh Small (minified) | 678 | 652 | 516 | 1.04× | Fused | Win |
| Mesh Small (prettified) | 1,031 | 1,099 | 869 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,686 | 1,587 | 1,250 | 1.06× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,954 | 1,937 | 1,563 | 1.01× | Fused | Win |
| Twitter Small (minified) | 1,227 | 1,219 | 1,105 | 1.01× | Fused | Win |
| Twitter Small (prettified) | 1,612 | 1,571 | 1,429 | 1.03× | Fused | Win |
| Update Center Small (minified) | 2,145 | 1,712 | 1,482 | 1.25× | Fused | Win |
| Update Center Small (prettified) | 2,232 | 1,954 | 1,691 | 1.14× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 891 | n/a | 392 | n/a | n/a | Win |
| Double (POD) | 576 | n/a | 354 | n/a | n/a | Win |
| Int64 (POD) | 671 | n/a | 209 | n/a | n/a | Win |
| String (POD) | 1,528 | n/a | 1,103 | n/a | n/a | Win |
| Uint64 (POD) | 660 | n/a | 207 | n/a | n/a | Win |
| Apache Builds (minified) | 1,238 | 1,139 | 1,040 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 1,498 | 1,254 | 1,251 | 1.19× | Fused | Win |
| Canada (minified) | 809 | 746 | 672 | 1.08× | Fused | Win |
| Canada (prettified) | 1,664 | 1,618 | 1,487 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 1,765 | 1,502 | 1,129 | 1.18× | Fused | Win |
| CitmCatalog (prettified) | 2,834 | 2,746 | 2,240 | 1.03× | Fused | Win |
| Discord (minified) | 1,881 | 1,593 | 1,124 | 1.18× | Fused | Win |
| Discord (prettified) | 2,296 | 2,142 | 1,657 | 1.07× | Fused | Win |
| Github Events (minified) | 1,440 | 1,329 | 1,260 | 1.08× | Fused | Win |
| Github Events (prettified) | 1,558 | 1,396 | 1,512 | 1.12× | Fused | Win |
| Google Maps Response (minified) | 1,805 | 1,420 | 960 | 1.27× | Fused | Win |
| Google Maps Response (prettified) | 2,627 | 2,412 | 1,927 | 1.09× | Fused | Win |
| Instruments (minified) | 2,086 | 1,955 | 1,316 | 1.07× | Fused | Win |
| Instruments (prettified) | 2,917 | 2,874 | 2,116 | 1.02× | Fused | Win |
| Marine IK (minified) | 628 | 544 | 495 | 1.15× | Fused | Win |
| Marine IK (prettified) | 1,925 | 2,023 | 1,809 | 0.95× | Two-stage | Win |
| Mesh (minified) | 1,188 | 977 | 962 | 1.22× | Fused | Win |
| Mesh (prettified) | 1,538 | 1,526 | 1,509 | 1.01× | Fused | Win |
| Semantic Scholar (minified) | 1,239 | 1,142 | 1,028 | 1.09× | Fused | Win |
| Semantic Scholar (prettified) | 1,410 | 1,275 | 1,218 | 1.11× | Fused | Win |
| Twitter (minified) | 1,623 | 1,416 | 1,170 | 1.15× | Fused | Win |
| Twitter (prettified) | 1,929 | 1,678 | 1,524 | 1.15× | Fused | Win |
| Update Center (minified) | 896 | 755 | 684 | 1.19× | Fused | Win |
| Update Center (prettified) | 1,048 | 884 | 868 | 1.19× | Fused | Win |
| Apache Builds Small (minified) | 1,729 | 1,451 | 1,137 | 1.19× | Fused | Win |
| Apache Builds Small (prettified) | 1,706 | 1,690 | 1,422 | 1.01× | Tie | Win |
| Canada Small (minified) | 765 | 692 | 602 | 1.10× | Fused | Win |
| Canada Small (prettified) | 1,577 | 1,547 | 1,401 | 1.02× | Fused | Win |
| CitmCatalog Small (minified) | 1,193 | 1,032 | 829 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 1,672 | 1,634 | 1,398 | 1.02× | Fused | Win |
| Discord Small (minified) | 1,248 | 1,158 | 915 | 1.08× | Fused | Win |
| Discord Small (prettified) | 1,488 | 1,429 | 1,277 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,131 | 996 | 887 | 1.14× | Fused | Win |
| Github Events Small (prettified) | 1,312 | 1,142 | 1,101 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 1,598 | 1,324 | 909 | 1.21× | Fused | Win |
| Google Maps Response Small (prettified) | 2,591 | 2,355 | 1,794 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,678 | 1,564 | 1,009 | 1.07× | Fused | Win |
| Instruments Small (prettified) | 2,380 | 2,368 | 1,658 | 1.01× | Tie | Win |
| Marine IK Small (minified) | 628 | 583 | 405 | 1.08× | Fused | Win |
| Marine IK Small (prettified) | 1,843 | 2,033 | 1,496 | 0.91× | Two-stage | Win |
| Mesh Small (minified) | 714 | 639 | 501 | 1.12× | Fused | Win |
| Mesh Small (prettified) | 936 | 1,063 | 879 | 0.88× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,581 | 1,479 | 1,232 | 1.07× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,841 | 1,701 | 1,462 | 1.08× | Fused | Win |
| Twitter Small (minified) | 1,257 | 1,186 | 978 | 1.06× | Fused | Win |
| Twitter Small (prettified) | 1,554 | 1,437 | 1,246 | 1.08× | Fused | Win |
| Update Center Small (minified) | 2,182 | 1,693 | 1,451 | 1.29× | Fused | Win |
| Update Center Small (prettified) | 2,200 | 1,654 | 1,630 | 1.33× | Fused | Win |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 39 | 1 | 8 | 44 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 38 | 3 | 7 | 46 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 42 | 0 | 6 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 38 | 1 | 9 | 44 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 42 | 0 | 6 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 43 | 2 | 3 | 48 of 48 |
| **Aggregate** | **242** | **7** | **39** | **277 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 47 / 1 / 1 | 47 / 0 / 2 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 49 / 0 / 0 | 47 / 0 / 2 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 49 / 0 / 0 | 48 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 47 / 1 / 1 | 47 / 0 / 2 |
| **Aggregate** | **290 / 2 / 2** | **287 / 0 / 7** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,283 | n/a | 352 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,446 | 1,264 | 1,176 | 1.14× | Fused | Win |
| Apache Builds (prettified) | 1,656 | 1,502 | 1,481 | 1.10× | Fused | Win |
| Canada (minified) | 257 | 259 | 209 | 0.99× | Tie | Win |
| Canada (prettified) | 592 | 611 | 476 | 0.97× | Two-stage | Win |
| CitmCatalog (minified) | 1,476 | 1,138 | 622 | 1.30× | Fused | Win |
| CitmCatalog (prettified) | 2,603 | 2,382 | 1,401 | 1.09× | Fused | Win |
| Discord (minified) | 1,442 | 1,321 | 1,062 | 1.09× | Fused | Win |
| Discord (prettified) | 2,097 | 1,788 | 1,489 | 1.17× | Fused | Win |
| Github Events (minified) | 1,681 | 1,514 | 862 | 1.11× | Fused | Win |
| Github Events (prettified) | 1,832 | 1,707 | 1,008 | 1.07× | Fused | Win |
| Google Maps Response (minified) | 1,598 (n/c) | 1,283 | 699 | 1.25× | Fused | Win |
| Google Maps Response (prettified) | 2,749 | 2,327 | 1,421 | 1.18× | Fused | Win |
| Instruments (minified) | 1,860 | 1,361 | 951 | 1.37× | Fused | Win |
| Instruments (prettified) | 2,389 | 2,101 | 1,467 | 1.14× | Fused | Win |
| Marine IK (minified) | 730 (n/c) | 629 (n/c) | 226 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,957 | 2,482 | 880 | 0.79× | Two-stage | Win |
| Mesh (minified) | 1,247 | 1,154 | 607 | 1.08× | Fused | Win |
| Mesh (prettified) | 1,490 | 1,876 | 1,022 | 0.79× | Two-stage | Win |
| Semantic Scholar (minified) | 1,123 | 971 (n/c) | 816 | 1.16× | Fused | Win |
| Semantic Scholar (prettified) | 1,151 (n/c) | 1,100 | 985 | 1.05× | Fused | Win |
| Twitter (minified) | 1,848 | 1,442 | 1,491 | 1.28× | Fused | Win |
| Twitter (prettified) | 2,078 | 1,818 | 1,881 | 1.14× | Fused | Win |
| Update Center (minified) | 839 | 782 | 789 | 1.07× | Fused | Win |
| Update Center (prettified) | 991 | 1,046 | 1,043 | 0.95× | Two-stage | Tie |
| Apache Builds Small (minified) | 1,813 | 1,557 | 1,323 | 1.16× | Fused | Win |
| Apache Builds Small (prettified) | 1,972 | 1,755 | 1,696 | 1.12× | Fused | Win |
| Canada Small (minified) | 260 | 266 | 195 | 0.98× | Two-stage | Win |
| Canada Small (prettified) | 610 | 619 | 463 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 834 | 692 | 527 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 1,264 | 1,185 | 941 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,511 | 1,267 | 571 | 1.19× | Fused | Win |
| Discord Small (prettified) | 1,848 | 1,621 | 1,323 | 1.14× | Fused | Win |
| Github Events Small (minified) | 1,619 | 787 | 770 | 2.06× | Fused | Win |
| Github Events Small (prettified) | 1,729 | 1,558 | 982 | 1.11× | Fused | Win |
| Google Maps Response Small (minified) | 1,481 | 1,219 | 665 | 1.21× | Fused | Win |
| Google Maps Response Small (prettified) | 2,503 | 2,301 | 1,335 | 1.09× | Fused | Win |
| Instruments Small (minified) | 1,630 | 1,204 | 946 | 1.35× | Fused | Win |
| Instruments Small (prettified) | 2,073 | 1,885 | 1,431 | 1.10× | Fused | Win |
| Marine IK Small (minified) | 266 | 250 | 208 | 1.07× | Fused | Win |
| Marine IK Small (prettified) | 865 | 930 | 797 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 366 | 357 | 305 | 1.03× | Fused | Win |
| Mesh Small (prettified) | 562 | 614 | 536 | 0.92× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,958 | 1,677 | 1,192 | 1.17× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,012 | 1,897 | 812 | 1.06× | Fused | Win |
| Twitter Small (minified) | 1,952 | 1,488 | 1,647 | 1.31× | Fused | Win |
| Twitter Small (prettified) | 2,030 | 1,864 | 2,197 | 1.09× | Fused | Loss |
| Update Center Small (minified) | 1,887 | 1,621 | 1,413 | 1.16× | Fused | Win |
| Update Center Small (prettified) | 1,822 | 1,788 | 1,559 | 1.02× | Fused | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 4,266 | n/a | 1,719 | n/a | n/a | Win |
| Apache Builds (minified) | 2,443 | 2,215 | 1,703 | 1.10× | Fused | Win |
| Apache Builds (prettified) | 2,779 | 2,376 | 2,230 | 1.17× | Fused | Win |
| Canada (minified) | 1,070 | 1,047 | 885 | 1.02× | Fused | Win |
| Canada (prettified) | 2,241 | 2,257 | 2,010 | 0.99× | Tie | Win |
| CitmCatalog (minified) | 2,591 | 2,052 | 1,616 | 1.26× | Fused | Win |
| CitmCatalog (prettified) | 4,108 | 4,201 | 3,361 | 0.98× | Two-stage | Win |
| Discord (minified) | 3,090 | 2,605 | 1,805 | 1.19× | Fused | Win |
| Discord (prettified) | 3,576 | 3,365 | 2,608 | 1.06× | Fused | Win |
| Github Events (minified) | 2,671 | 2,135 | 1,899 | 1.25× | Fused | Win |
| Github Events (prettified) | 2,845 | 2,672 | 2,282 | 1.06× | Fused | Win |
| Google Maps Response (minified) | 2,347 | 2,092 | 1,359 | 1.12× | Fused | Win |
| Google Maps Response (prettified) | 3,744 | 3,479 | 2,740 | 1.08× | Fused | Win |
| Instruments (minified) | 3,218 | 2,952 | 1,894 | 1.09× | Fused | Win |
| Instruments (prettified) | 4,330 | 4,333 | 2,889 | 1.00× | Tie | Win |
| Marine IK (minified) | 987 | 870 | 777 | 1.14× | Fused | Win |
| Marine IK (prettified) | 2,894 | 3,202 | 2,656 | 0.90× | Two-stage | Win |
| Mesh (minified) | 1,513 | 1,465 | 1,305 | 1.03× | Fused | Win |
| Mesh (prettified) | 2,124 | 2,415 | 2,037 | 0.88× | Two-stage | Win |
| Semantic Scholar (minified) | 2,380 | 1,993 (n/c) | 1,721 | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 2,540 | 2,057 | 1,984 (n/c) | 1.23× | Fused | Win |
| Twitter (minified) | 2,398 | 2,324 | 2,054 | 1.03× | Fused | Win |
| Twitter (prettified) | 2,962 | 2,933 | 2,595 | 1.01× | Fused | Win |
| Update Center (minified) | 1,692 | 1,362 | 1,288 | 1.24× | Fused | Win |
| Update Center (prettified) | 1,951 | 1,720 | 1,626 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 3,611 | 3,132 | 2,267 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 3,676 | 3,487 | 2,826 | 1.05× | Fused | Win |
| Canada Small (minified) | 1,097 | 1,117 | 813 | 0.98× | Two-stage | Win |
| Canada Small (prettified) | 2,301 | 2,364 | 1,820 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,435 | 1,938 | 1,461 | 1.26× | Fused | Win |
| CitmCatalog Small (prettified) | 3,162 | 3,149 | 2,603 | 1.00× | Fused | Win |
| Discord Small (minified) | 2,772 | 2,440 | 1,768 | 1.14× | Fused | Win |
| Discord Small (prettified) | 3,155 | 3,052 | 2,303 | 1.03× | Fused | Win |
| Github Events Small (minified) | 3,415 | 2,907 | 2,146 | 1.17× | Fused | Win |
| Github Events Small (prettified) | 3,411 | 3,416 | 2,576 | 1.00× | Tie | Win |
| Google Maps Response Small (minified) | 2,504 | 2,226 | 1,523 | 1.12× | Fused | Win |
| Google Maps Response Small (prettified) | 3,783 | 3,432 | 2,894 | 1.10× | Fused | Win |
| Instruments Small (minified) | 3,079 | 2,634 | 1,655 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 3,828 | 3,814 | 2,689 | 1.00× | Fused | Win |
| Marine IK Small (minified) | 1,246 | 1,061 | 645 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 3,091 | 3,684 | 2,375 | 0.84× | Two-stage | Win |
| Mesh Small (minified) | 1,386 | 1,348 | 1,068 | 1.03× | Fused | Win |
| Mesh Small (prettified) | 1,975 | 2,321 | 1,862 | 0.85× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,864 | 3,293 | 2,726 | 1.17× | Fused | Win |
| Semantic Scholar Small (prettified) | 4,208 | 3,914 | 3,266 | 1.08× | Fused | Win |
| Twitter Small (minified) | 2,983 | 2,609 | 2,187 | 1.14× | Fused | Win |
| Twitter Small (prettified) | 3,369 | 3,279 | 2,785 | 1.03× | Fused | Win |
| Update Center Small (minified) | 5,938 | 3,838 | 2,981 | 1.55× | Fused | Win |
| Update Center Small (prettified) | 5,338 | 4,474 | 3,474 | 1.19× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,753 | n/a | 1,503 | n/a | n/a | Win |
| Apache Builds (minified) | 2,533 | 2,251 | 1,826 | 1.13× | Fused | Win |
| Apache Builds (prettified) | 2,841 | 2,240 | 2,409 | 1.27× | Fused | Win |
| Canada (minified) | 1,216 | 1,103 | 931 | 1.10× | Fused | Win |
| Canada (prettified) | 2,263 | 2,278 | 2,032 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 2,963 | 2,394 | 1,768 | 1.24× | Fused | Win |
| CitmCatalog (prettified) | 4,847 | 4,992 | 3,761 | 0.97× | Two-stage | Win |
| Discord (minified) | 3,366 | 2,796 | 1,882 | 1.20× | Fused | Win |
| Discord (prettified) | 3,844 | 3,502 | 2,711 | 1.10× | Fused | Win |
| Github Events (minified) | 2,960 | 1,980 | 1,918 | 1.49× | Fused | Win |
| Github Events (prettified) | 3,135 | 2,310 | 2,288 | 1.36× | Fused | Win |
| Google Maps Response (minified) | 2,460 | 2,023 | 1,353 | 1.22× | Fused | Win |
| Google Maps Response (prettified) | 3,654 | 3,467 | 2,706 | 1.05× | Fused | Win |
| Instruments (minified) | 3,071 | 2,838 | 1,535 | 1.08× | Fused | Win |
| Instruments (prettified) | 3,999 | 4,056 | 2,456 | 0.99× | Two-stage | Win |
| Marine IK (minified) | 957 | 835 | 756 | 1.15× | Fused | Win |
| Marine IK (prettified) | 2,938 | 3,023 | 2,633 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,518 | 1,311 | 1,257 | 1.16× | Fused | Win |
| Mesh (prettified) | 2,146 | 1,923 | 1,978 | 1.12× | Fused | Win |
| Semantic Scholar (minified) | 2,356 | 1,973 | 1,792 | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 2,455 | 1,961 | 2,100 | 1.25× | Fused | Win |
| Twitter (minified) | 2,527 | 2,054 | 1,734 | 1.23× | Fused | Win |
| Twitter (prettified) | 2,822 | 2,484 | 2,195 | 1.14× | Fused | Win |
| Update Center (minified) | 1,695 (n/c) | 1,296 | 1,308 | 1.31× | Fused | Win |
| Update Center (prettified) | 1,956 | 1,426 | 1,718 | 1.37× | Fused | Win |
| Apache Builds Small (minified) | 3,098 | 2,842 | 2,285 | 1.09× | Fused | Win |
| Apache Builds Small (prettified) | 3,526 | 3,004 | 2,907 | 1.17× | Fused | Win |
| Canada Small (minified) | 1,191 | 1,132 | 855 | 1.05× | Fused | Win |
| Canada Small (prettified) | 2,431 | 2,408 | 1,904 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 2,618 | 2,072 | 1,536 | 1.26× | Fused | Win |
| CitmCatalog Small (prettified) | 3,361 | 3,184 | 2,627 | 1.06× | Fused | Win |
| Discord Small (minified) | 2,884 | 2,240 | 1,640 | 1.29× | Fused | Win |
| Discord Small (prettified) | 3,023 | 2,730 | 2,168 | 1.11× | Fused | Win |
| Github Events Small (minified) | 3,156 | 2,560 | 2,201 | 1.23× | Fused | Win |
| Github Events Small (prettified) | 3,325 | 2,670 | 2,847 | 1.25× | Fused | Win |
| Google Maps Response Small (minified) | 2,590 | 2,125 | 1,428 | 1.22× | Fused | Win |
| Google Maps Response Small (prettified) | 3,927 | 3,494 | 2,791 | 1.12× | Fused | Win |
| Instruments Small (minified) | 3,065 | 2,618 | 1,393 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 3,979 | 3,897 | 2,301 | 1.02× | Fused | Win |
| Marine IK Small (minified) | 1,203 | 1,041 | 647 | 1.16× | Fused | Win |
| Marine IK Small (prettified) | 3,169 | 3,390 | 2,381 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 1,482 | 1,285 | 1,032 | 1.15× | Fused | Win |
| Mesh Small (prettified) | 1,959 | 2,280 | 1,815 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,617 | 2,863 | 2,657 | 1.26× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,740 | 2,992 | 3,205 | 1.25× | Fused | Win |
| Twitter Small (minified) | 2,994 | 2,381 | 1,757 | 1.26× | Fused | Win |
| Twitter Small (prettified) | 3,334 | 2,815 | 2,331 | 1.18× | Fused | Win |
| Update Center Small (minified) | 5,245 | 3,291 | 3,054 | 1.59× | Fused | Win |
| Update Center Small (prettified) | 4,985 | 3,038 | 3,338 | 1.64× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,894 | n/a | 572 | n/a | n/a | Win |
| Apache Builds (minified) | 942 | 800 | 629 | 1.18× | Fused | Win |
| Apache Builds (prettified) | 1,140 | 917 | 800 | 1.24× | Fused | Win |
| Canada (minified) | 359 | 450 | 270 | 0.80× | Two-stage | Win |
| Canada (prettified) | 959 | 999 | 641 (n/c) | 0.96× | Two-stage | Win |
| CitmCatalog (minified) | 1,146 | 854 | 425 | 1.34× | Fused | Win |
| CitmCatalog (prettified) | 1,761 | 1,731 | 896 | 1.02× | Tie | Win |
| Discord (minified) | 1,183 | 902 | 599 | 1.31× | Fused | Win |
| Discord (prettified) | 1,300 | 1,224 | 875 | 1.06× | Fused | Win |
| Github Events (minified) | 1,033 | 870 | 549 | 1.19× | Fused | Win |
| Github Events (prettified) | 1,129 | 982 | 662 | 1.15× | Fused | Win |
| Google Maps Response (minified) | 1,089 | 854 | 380 | 1.28× | Fused | Win |
| Google Maps Response (prettified) | 906 | 1,491 | 786 | 0.61× | Two-stage | Win |
| Instruments (minified) | 1,722 | 1,109 | 624 | 1.55× | Fused | Win |
| Instruments (prettified) | 2,029 | 1,752 | 993 | 1.16× | Fused | Win |
| Marine IK (minified) | 450 | 397 | 246 | 1.13× | Fused | Win |
| Marine IK (prettified) | 1,129 (n/c) | 1,428 | 900 | 0.79× | Two-stage | Win |
| Mesh (minified) | 774 | 584 (n/c) | 563 | 1.32× | Fused | Win |
| Mesh (prettified) | 906 | 1,080 | 996 | 0.84× | Two-stage | Win |
| Semantic Scholar (minified) | 771 | 701 | 561 (n/c) | 1.10× | Fused | Win |
| Semantic Scholar (prettified) | 847 | 752 | 692 | 1.13× | Fused | Win |
| Twitter (minified) | 1,375 | 1,059 | 819 | 1.30× | Fused | Win |
| Twitter (prettified) | 1,433 | 1,309 | 1,116 | 1.09× | Fused | Win |
| Update Center (minified) | 569 | 489 | 400 | 1.16× | Fused | Win |
| Update Center (prettified) | 673 | 595 | 522 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 1,159 | 1,005 | 759 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 1,288 | 1,222 | 957 | 1.05× | Fused | Win |
| Canada Small (minified) | 417 | 427 | 234 | 0.98× | Two-stage | Win |
| Canada Small (prettified) | 923 | 979 | 541 | 0.94× | Two-stage | Win |
| CitmCatalog Small (minified) | 786 | 640 | 397 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 1,112 | 1,079 | 718 | 1.03× | Fused | Win |
| Discord Small (minified) | 1,116 | 871 | 608 | 1.28× | Fused | Win |
| Discord Small (prettified) | 1,227 | 1,129 | 793 | 1.09× | Fused | Win |
| Github Events Small (minified) | 1,106 | 899 | 524 | 1.23× | Fused | Win |
| Github Events Small (prettified) | 1,151 | 1,074 | 660 | 1.07× | Fused | Win |
| Google Maps Response Small (minified) | 1,071 | 831 | 399 | 1.29× | Fused | Win |
| Google Maps Response Small (prettified) | 1,705 | 1,482 | 786 | 1.15× | Fused | Win |
| Instruments Small (minified) | 1,590 | 1,034 | 600 | 1.54× | Fused | Win |
| Instruments Small (prettified) | 1,835 | 1,613 | 960 | 1.14× | Fused | Win |
| Marine IK Small (minified) | 387 | 347 | 213 | 1.12× | Fused | Win |
| Marine IK Small (prettified) | 1,012 | 1,228 | 789 | 0.82× | Two-stage | Win |
| Mesh Small (minified) | 527 | 472 | 383 | 1.12× | Fused | Win |
| Mesh Small (prettified) | 411 | 815 | 683 | 0.50× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,193 | 961 | 774 | 1.24× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,224 | 1,127 | 964 | 1.09× | Fused | Win |
| Twitter Small (minified) | 1,429 | 1,111 | 971 | 1.29× | Fused | Win |
| Twitter Small (prettified) | 1,419 | 1,339 | 1,235 | 1.06× | Fused | Win |
| Update Center Small (minified) | 1,226 | 1,071 | 504 | 1.14× | Fused | Win |
| Update Center Small (prettified) | 1,252 | 1,146 | 969 | 1.09× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,357 | n/a | 1,361 | n/a | n/a | Win |
| Apache Builds (minified) | 2,250 | 1,724 | 1,599 | 1.30× | Fused | Win |
| Apache Builds (prettified) | 2,442 | 1,915 | 2,038 | 1.28× | Fused | Win |
| Canada (minified) | 943 | 892 | 768 | 1.06× | Fused | Win |
| Canada (prettified) | 1,920 | 1,869 | 1,704 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 1,948 | 1,574 | 1,263 | 1.24× | Fused | Win |
| CitmCatalog (prettified) | 3,118 | 2,999 | 2,585 | 1.04× | Fused | Win |
| Discord (minified) | 2,514 | 2,068 | 1,516 | 1.22× | Fused | Win |
| Discord (prettified) | 2,947 | 2,697 | 2,133 | 1.09× | Fused | Win |
| Github Events (minified) | 1,885 | 1,685 | 1,402 | 1.12× | Fused | Win |
| Github Events (prettified) | 2,499 | 2,186 | 1,667 | 1.14× | Fused | Win |
| Google Maps Response (minified) | 2,174 | 1,598 | 1,128 | 1.36× | Fused | Win |
| Google Maps Response (prettified) | 2,876 | 2,622 | 2,222 | 1.10× | Fused | Win |
| Instruments (minified) | 2,324 | 2,163 | 1,594 | 1.07× | Fused | Win |
| Instruments (prettified) | 3,270 | 3,133 | 2,534 | 1.04× | Fused | Win |
| Marine IK (minified) | 700 | 620 | 610 | 1.13× | Fused | Win |
| Marine IK (prettified) | 2,009 | 2,234 | 2,189 | 0.90× | Two-stage | Win |
| Mesh (minified) | 1,277 | 1,125 | 1,078 | 1.14× | Fused | Win |
| Mesh (prettified) | 1,703 | 1,733 | 1,666 | 0.98× | Two-stage | Win |
| Semantic Scholar (minified) | 1,957 | 1,719 | 1,516 | 1.14× | Fused | Win |
| Semantic Scholar (prettified) | 2,142 | 1,880 | 1,818 | 1.14× | Fused | Win |
| Twitter (minified) | 2,242 | 2,061 | 1,816 | 1.09× | Fused | Win |
| Twitter (prettified) | 2,736 | 2,508 | 2,323 | 1.09× | Fused | Win |
| Update Center (minified) | 1,398 | 1,120 | 1,029 | 1.25× | Fused | Win |
| Update Center (prettified) | 1,578 | 1,319 | 1,312 | 1.20× | Fused | Win |
| Apache Builds Small (minified) | 2,179 | 1,720 | 1,425 | 1.27× | Fused | Win |
| Apache Builds Small (prettified) | 2,262 | 2,091 | 1,779 | 1.08× | Fused | Win |
| Canada Small (minified) | 915 | 869 | 678 | 1.05× | Fused | Win |
| Canada Small (prettified) | 1,911 | 1,883 | 1,533 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 1,309 | 1,150 | 922 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 1,921 | 1,894 | 1,610 | 1.01× | Fused | Win |
| Discord Small (minified) | 1,605 | 1,463 | 1,178 | 1.10× | Fused | Win |
| Discord Small (prettified) | 1,957 | 1,915 | 1,586 | 1.02× | Fused | Win |
| Github Events Small (minified) | 1,510 | 1,349 | 1,001 | 1.12× | Fused | Win |
| Github Events Small (prettified) | 1,727 | 1,621 | 1,290 | 1.07× | Fused | Win |
| Google Maps Response Small (minified) | 2,098 | 1,512 | 1,065 | 1.39× | Fused | Win |
| Google Maps Response Small (prettified) | 2,893 | 2,587 | 2,059 | 1.12× | Fused | Win |
| Instruments Small (minified) | 1,642 | 1,560 | 1,235 | 1.05× | Fused | Win |
| Instruments Small (prettified) | 2,475 | 2,396 | 1,991 | 1.03× | Fused | Win |
| Marine IK Small (minified) | 787 | 725 | 463 | 1.08× | Fused | Win |
| Marine IK Small (prettified) | 2,010 | 2,552 | 1,698 | 0.79× | Two-stage | Win |
| Mesh Small (minified) | 813 | 777 | 692 | 1.05× | Fused | Win |
| Mesh Small (prettified) | 1,241 | 1,326 | 1,144 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,040 | 1,867 | 1,557 | 1.09× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,226 | 2,186 | 1,874 | 1.02× | Fused | Win |
| Twitter Small (minified) | 1,328 | 1,360 | 1,166 | 0.98× | Two-stage | Win |
| Twitter Small (prettified) | 1,770 | 1,786 | 1,480 | 0.99× | Two-stage | Win |
| Update Center Small (minified) | 3,049 | 2,225 | 1,602 | 1.37× | Fused | Win |
| Update Center Small (prettified) | 3,094 | 2,553 | 1,856 | 1.21× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,167 | n/a | 1,443 | n/a | n/a | Win |
| Apache Builds (minified) | 2,133 | 1,656 | 1,419 | 1.29× | Fused | Win |
| Apache Builds (prettified) | 2,197 | 1,820 | 1,814 | 1.21× | Fused | Win |
| Canada (minified) | 993 | 904 | 825 | 1.10× | Fused | Win |
| Canada (prettified) | 1,979 | 1,926 | 1,801 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 2,274 | 1,897 | 1,408 | 1.20× | Fused | Win |
| CitmCatalog (prettified) | 3,416 | 3,388 | 2,801 | 1.01× | Fused | Win |
| Discord (minified) | 2,590 | 2,096 | 1,385 | 1.24× | Fused | Win |
| Discord (prettified) | 2,965 | 2,741 | 1,978 | 1.08× | Fused | Win |
| Github Events (minified) | 1,975 | 1,740 | 1,435 | 1.13× | Fused | Win |
| Github Events (prettified) | 2,334 | 1,784 | 1,691 | 1.31× | Fused | Win |
| Google Maps Response (minified) | 2,026 | 1,569 | 1,015 | 1.29× | Fused | Win |
| Google Maps Response (prettified) | 2,835 | 2,594 | 2,059 | 1.09× | Fused | Win |
| Instruments (minified) | 2,392 | 2,198 | 1,412 | 1.09× | Fused | Win |
| Instruments (prettified) | 3,266 | 3,200 | 2,256 | 1.02× | Fused | Win |
| Marine IK (minified) | 718 | 610 | 560 | 1.18× | Fused | Win |
| Marine IK (prettified) | 2,107 | 2,223 | 2,001 | 0.95× | Two-stage | Win |
| Mesh (minified) | 1,274 | 1,042 | 1,103 | 1.22× | Fused | Win |
| Mesh (prettified) | 1,627 | 1,628 | 1,723 | 1.00× | Tie | Loss |
| Semantic Scholar (minified) | 1,805 | 1,639 | 1,461 | 1.10× | Fused | Win |
| Semantic Scholar (prettified) | 2,016 | 1,737 | 1,751 | 1.16× | Fused | Win |
| Twitter (minified) | 2,124 | 1,839 | 1,509 | 1.15× | Fused | Win |
| Twitter (prettified) | 2,488 | 2,117 | 1,961 | 1.18× | Fused | Win |
| Update Center (minified) | 1,317 | 1,069 | 1,010 | 1.23× | Fused | Win |
| Update Center (prettified) | 1,497 | 1,205 | 1,287 | 1.24× | Fused | Win |
| Apache Builds Small (minified) | 1,997 | 1,626 | 1,294 | 1.23× | Fused | Win |
| Apache Builds Small (prettified) | 2,030 | 1,848 | 1,644 | 1.10× | Fused | Win |
| Canada Small (minified) | 936 | 824 | 715 | 1.14× | Fused | Win |
| Canada Small (prettified) | 1,858 | 1,837 | 1,605 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 1,453 | 1,205 | 933 | 1.21× | Fused | Win |
| CitmCatalog Small (prettified) | 1,963 | 1,867 | 1,623 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,637 | 1,448 | 1,077 | 1.13× | Fused | Win |
| Discord Small (prettified) | 1,808 | 1,732 | 1,466 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,403 | 1,200 | 1,080 | 1.17× | Fused | Win |
| Github Events Small (prettified) | 1,625 | 1,357 | 1,281 | 1.20× | Fused | Win |
| Google Maps Response Small (minified) | 1,878 | 1,451 | 978 | 1.29× | Fused | Win |
| Google Maps Response Small (prettified) | 2,832 | 2,538 | 1,931 | 1.12× | Fused | Win |
| Instruments Small (minified) | 1,839 | 1,670 | 1,137 | 1.10× | Fused | Win |
| Instruments Small (prettified) | 2,506 | 2,507 | 1,880 | 1.00× | Tie | Win |
| Marine IK Small (minified) | 746 | 690 | 441 | 1.08× | Fused | Win |
| Marine IK Small (prettified) | 2,067 | 2,313 | 1,630 | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 792 | 705 | 658 | 1.12× | Fused | Win |
| Mesh Small (prettified) | 1,097 | 1,170 | 1,160 | 0.94× | Two-stage | Tie |
| Semantic Scholar Small (minified) | 1,802 | 1,661 | 1,364 | 1.08× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,028 | 1,901 | 1,705 | 1.07× | Fused | Win |
| Twitter Small (minified) | 1,406 | 1,290 | 1,083 | 1.09× | Fused | Win |
| Twitter Small (prettified) | 1,719 | 1,559 | 1,391 | 1.10× | Fused | Win |
| Update Center Small (minified) | 2,807 | 2,066 | 1,543 | 1.36× | Fused | Win |
| Update Center Small (prettified) | 2,834 | 2,054 | 1,807 | 1.38× | Fused | Win |

#### Freshly allocated objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,641 | 1,298 | 1.26× | Win |
| Apache Builds (prettified) | 1,727 | 1,750 | 0.99× | **Loss** |
| Canada (minified) | 918 | 733 | 1.25× | Win |
| Canada (prettified) | 1,928 | 1,644 | 1.17× | Win |
| CitmCatalog (minified) | 2,012 | 1,597 | 1.26× | Win |
| CitmCatalog (prettified) | 4,079 | 3,376 | 1.21× | Win |
| Discord (minified) | 2,180 | 1,645 | 1.33× | Win |
| Discord (prettified) | 2,897 | 2,367 | 1.22× | Win |
| Github Events (minified) | 1,551 | 1,782 | 0.87× | **Loss** |
| Github Events (prettified) | 1,843 | 2,255 | 0.82× | **Loss** |
| Google Maps Response (minified) | 1,899 | 1,496 | 1.27× | Win |
| Google Maps Response (prettified) | 3,273 | 2,890 | 1.13× | Win |
| Instruments (minified) | 2,539 | 1,618 | 1.57× | Win |
| Instruments (prettified) | 3,645 | 2,585 | 1.41× | Win |
| Marine IK (minified) | 767 | 728 | 1.05× | Win |
| Marine IK (prettified) | 2,698 | 2,569 | 1.05× | Win |
| Mesh (minified) | 1,222 | 1,120 | 1.09× | Win |
| Mesh (prettified) | 2,107 | 1,836 | 1.15× | Win |
| Semantic Scholar (minified) | 1,271 | 1,265 | 1.00× | Tie |
| Semantic Scholar (prettified) | 1,316 (n/c) | 1,414 | 0.93× | **Loss** |
| Twitter (minified) | 1,691 | 1,693 | 1.00× | Tie |
| Twitter (prettified) | 2,060 | 2,198 | 0.94× | **Loss** |
| Update Center (minified) | 929 | 1,020 | 0.91× | **Loss** |
| Update Center (prettified) | 1,081 | 1,265 | 0.85× | **Loss** |
| Apache Builds Small (minified) | 2,515 | 1,970 | 1.28× | Win |
| Apache Builds Small (prettified) | 2,707 | 2,459 | 1.10× | Win |
| Canada Small (minified) | 959 | 763 | 1.26× | Win |
| Canada Small (prettified) | 2,101 | 1,719 | 1.22× | Win |
| CitmCatalog Small (minified) | 1,736 | 1,348 | 1.29× | Win |
| CitmCatalog Small (prettified) | 2,775 | 2,308 | 1.20× | Win |
| Discord Small (minified) | 1,796 | 1,582 | 1.14× | Win |
| Discord Small (prettified) | 2,209 | 2,119 | 1.04× | Win |
| Github Events Small (minified) | 1,873 | 1,896 | 0.99× | **Loss** |
| Github Events Small (prettified) | 2,056 | 2,285 | 0.90× | **Loss** |
| Google Maps Response Small (minified) | 1,951 | 1,362 | 1.43× | Win |
| Google Maps Response Small (prettified) | 3,277 | 2,652 | 1.24× | Win |
| Instruments Small (minified) | 2,465 | 1,583 | 1.56× | Win |
| Instruments Small (prettified) | 3,703 | 2,527 | 1.47× | Win |
| Marine IK Small (minified) | 890 | 706 | 1.26× | Win |
| Marine IK Small (prettified) | 2,948 | 2,442 | 1.21× | Win |
| Mesh Small (minified) | 1,183 | 790 | 1.50× | Win |
| Mesh Small (prettified) | 2,030 | 1,387 | 1.46× | Win |
| Semantic Scholar Small (minified) | 2,586 | 2,514 | 1.03× | Win |
| Semantic Scholar Small (prettified) | 2,868 | 2,904 | 0.99× | **Loss** |
| Twitter Small (minified) | 2,138 | 2,006 | 1.07× | Win |
| Twitter Small (prettified) | 2,556 | 2,604 | 0.98× | **Loss** |
| Update Center Small (minified) | 2,637 | 2,535 | 1.04× | Win |
| Update Center Small (prettified) | 2,624 | 2,879 | 0.91× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,139 | 964 | 1.18× | Win |
| Apache Builds (prettified) | 1,254 | 1,234 | 1.02× | Win |
| Canada (minified) | 746 | 651 | 1.15× | Win |
| Canada (prettified) | 1,618 | 1,440 | 1.12× | Win |
| CitmCatalog (minified) | 1,502 | 1,265 | 1.19× | Win |
| CitmCatalog (prettified) | 2,746 | 2,486 | 1.10× | Win |
| Discord (minified) | 1,593 | 1,254 | 1.27× | Win |
| Discord (prettified) | 2,142 | 1,777 | 1.20× | Win |
| Github Events (minified) | 1,329 | 1,215 | 1.09× | Win |
| Github Events (prettified) | 1,396 | 1,694 | 0.82× | **Loss** |
| Google Maps Response (minified) | 1,420 | 1,116 | 1.27× | Win |
| Google Maps Response (prettified) | 2,412 | 2,199 | 1.10× | Win |
| Instruments (minified) | 1,955 | 1,422 | 1.38× | Win |
| Instruments (prettified) | 2,874 | 2,281 | 1.26× | Win |
| Marine IK (minified) | 544 | 574 | 0.95× | **Loss** |
| Marine IK (prettified) | 2,023 | 2,028 | 1.00× | Tie |
| Mesh (minified) | 977 | 923 | 1.06× | Win |
| Mesh (prettified) | 1,526 | 1,443 | 1.06× | Win |
| Semantic Scholar (minified) | 1,142 | 1,117 | 1.02× | Win |
| Semantic Scholar (prettified) | 1,275 | 1,349 | 0.95× | **Loss** |
| Twitter (minified) | 1,416 | 1,272 | 1.11× | Win |
| Twitter (prettified) | 1,678 | 1,657 | 1.01× | Win |
| Update Center (minified) | 755 | 746 | 1.01× | Win |
| Update Center (prettified) | 884 | 945 | 0.93× | **Loss** |
| Apache Builds Small (minified) | 1,451 | 1,128 | 1.29× | Win |
| Apache Builds Small (prettified) | 1,690 | 1,482 | 1.14× | Win |
| Canada Small (minified) | 692 | 642 | 1.08× | Win |
| Canada Small (prettified) | 1,547 | 1,440 | 1.07× | Win |
| CitmCatalog Small (minified) | 1,032 | 842 | 1.23× | Win |
| CitmCatalog Small (prettified) | 1,634 | 1,496 | 1.09× | Win |
| Discord Small (minified) | 1,158 | 1,046 | 1.11× | Win |
| Discord Small (prettified) | 1,429 | 1,374 | 1.04× | Win |
| Github Events Small (minified) | 996 | 1,042 | 0.96× | **Loss** |
| Github Events Small (prettified) | 1,142 | 1,262 | 0.90× | **Loss** |
| Google Maps Response Small (minified) | 1,324 | 1,045 | 1.27× | Win |
| Google Maps Response Small (prettified) | 2,355 | 2,054 | 1.15× | Win |
| Instruments Small (minified) | 1,564 | 1,192 | 1.31× | Win |
| Instruments Small (prettified) | 2,368 | 1,945 | 1.22× | Win |
| Marine IK Small (minified) | 583 | 499 | 1.17× | Win |
| Marine IK Small (prettified) | 2,033 | 1,817 | 1.12× | Win |
| Mesh Small (minified) | 639 | 502 | 1.27× | Win |
| Mesh Small (prettified) | 1,063 | 867 | 1.23× | Win |
| Semantic Scholar Small (minified) | 1,479 | 1,488 | 0.99× | Tie |
| Semantic Scholar Small (prettified) | 1,701 | 1,798 | 0.95× | **Loss** |
| Twitter Small (minified) | 1,186 | 1,194 | 0.99× | Tie |
| Twitter Small (prettified) | 1,437 | 1,548 | 0.93× | **Loss** |
| Update Center Small (minified) | 1,693 | 1,646 | 1.03× | Win |
| Update Center Small (prettified) | 1,654 | 1,905 | 0.87× | **Loss** |

#### Reused objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,251 | 1,722 | 1.31× | Win |
| Apache Builds (prettified) | 2,240 | 2,305 | 0.97× | **Loss** |
| Canada (minified) | 1,103 | 852 | 1.29× | Win |
| Canada (prettified) | 2,278 | 1,909 | 1.19× | Win |
| CitmCatalog (minified) | 2,394 | 1,808 | 1.32× | Win |
| CitmCatalog (prettified) | 4,992 | 4,083 | 1.22× | Win |
| Discord (minified) | 2,796 | 1,916 | 1.46× | Win |
| Discord (prettified) | 3,502 | 2,699 | 1.30× | Win |
| Github Events (minified) | 1,980 | 2,039 | 0.97× | **Loss** |
| Github Events (prettified) | 2,310 | 2,448 | 0.94× | **Loss** |
| Google Maps Response (minified) | 2,023 | 1,535 | 1.32× | Win |
| Google Maps Response (prettified) | 3,467 | 2,933 | 1.18× | Win |
| Instruments (minified) | 2,838 | 1,637 | 1.73× | Win |
| Instruments (prettified) | 4,056 | 2,622 | 1.55× | Win |
| Marine IK (minified) | 835 | 814 | 1.03× | Win |
| Marine IK (prettified) | 3,023 | 2,881 | 1.05× | Win |
| Mesh (minified) | 1,311 | 1,171 | 1.12× | Win |
| Mesh (prettified) | 1,923 | 1,984 | 0.97× | **Loss** |
| Semantic Scholar (minified) | 1,973 | 1,737 | 1.14× | Win |
| Semantic Scholar (prettified) | 1,961 | 1,997 | 0.98× | **Loss** |
| Twitter (minified) | 2,054 | 1,968 | 1.04× | Win |
| Twitter (prettified) | 2,484 | 2,509 | 0.99× | **Loss** |
| Update Center (minified) | 1,296 | 1,499 | 0.86× | **Loss** |
| Update Center (prettified) | 1,426 | 1,945 | 0.73× | **Loss** |
| Apache Builds Small (minified) | 2,842 | 2,134 | 1.33× | Win |
| Apache Builds Small (prettified) | 3,004 | 2,747 | 1.09× | Win |
| Canada Small (minified) | 1,132 | 846 | 1.34× | Win |
| Canada Small (prettified) | 2,408 | 1,893 | 1.27× | Win |
| CitmCatalog Small (minified) | 2,072 | 1,496 | 1.38× | Win |
| CitmCatalog Small (prettified) | 3,184 | 2,542 | 1.25× | Win |
| Discord Small (minified) | 2,240 | 1,820 | 1.23× | Win |
| Discord Small (prettified) | 2,730 | 2,400 | 1.14× | Win |
| Github Events Small (minified) | 2,560 | 2,044 | 1.25× | Win |
| Github Events Small (prettified) | 2,670 | 2,662 | 1.00× | Tie |
| Google Maps Response Small (minified) | 2,125 | 1,523 | 1.40× | Win |
| Google Maps Response Small (prettified) | 3,494 | 2,969 | 1.18× | Win |
| Instruments Small (minified) | 2,618 | 1,625 | 1.61× | Win |
| Instruments Small (prettified) | 3,897 | 2,634 | 1.48× | Win |
| Marine IK Small (minified) | 1,041 | 761 | 1.37× | Win |
| Marine IK Small (prettified) | 3,390 | 2,585 | 1.31× | Win |
| Mesh Small (minified) | 1,285 | 899 | 1.43× | Win |
| Mesh Small (prettified) | 2,280 | 1,576 | 1.45× | Win |
| Semantic Scholar Small (minified) | 2,863 | 2,671 | 1.07× | Win |
| Semantic Scholar Small (prettified) | 2,992 | 3,178 | 0.94× | **Loss** |
| Twitter Small (minified) | 2,381 | 2,179 | 1.09× | Win |
| Twitter Small (prettified) | 2,815 | 2,804 | 1.00× | Tie |
| Update Center Small (minified) | 3,291 | 3,102 | 1.06× | Win |
| Update Center Small (prettified) | 3,038 | 3,467 | 0.88× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,656 | 1,306 | 1.27× | Win |
| Apache Builds (prettified) | 1,820 | 1,663 | 1.09× | Win |
| Canada (minified) | 904 | 776 | 1.16× | Win |
| Canada (prettified) | 1,926 | 1,702 | 1.13× | Win |
| CitmCatalog (minified) | 1,897 | 1,587 | 1.20× | Win |
| CitmCatalog (prettified) | 3,388 | 3,087 | 1.10× | Win |
| Discord (minified) | 2,096 | 1,460 | 1.44× | Win |
| Discord (prettified) | 2,741 | 2,064 | 1.33× | Win |
| Github Events (minified) | 1,740 | 1,500 | 1.16× | Win |
| Github Events (prettified) | 1,784 | 1,777 | 1.00× | Win |
| Google Maps Response (minified) | 1,569 | 1,160 | 1.35× | Win |
| Google Maps Response (prettified) | 2,594 | 2,293 | 1.13× | Win |
| Instruments (minified) | 2,198 | 1,466 | 1.50× | Win |
| Instruments (prettified) | 3,200 | 2,318 | 1.38× | Win |
| Marine IK (minified) | 610 | 658 | 0.93× | **Loss** |
| Marine IK (prettified) | 2,223 | 2,287 | 0.97× | **Loss** |
| Mesh (minified) | 1,042 | 993 | 1.05× | Win |
| Mesh (prettified) | 1,628 | 1,540 | 1.06× | Win |
| Semantic Scholar (minified) | 1,639 | 1,438 | 1.14× | Win |
| Semantic Scholar (prettified) | 1,737 | 1,736 | 1.00× | Tie |
| Twitter (minified) | 1,839 | 1,484 | 1.24× | Win |
| Twitter (prettified) | 2,117 | 1,941 | 1.09× | Win |
| Update Center (minified) | 1,069 | 1,119 | 0.96× | **Loss** |
| Update Center (prettified) | 1,205 | 1,428 | 0.84× | **Loss** |
| Apache Builds Small (minified) | 1,626 | 1,265 | 1.29× | Win |
| Apache Builds Small (prettified) | 1,848 | 1,579 | 1.17× | Win |
| Canada Small (minified) | 824 | 725 | 1.14× | Win |
| Canada Small (prettified) | 1,837 | 1,623 | 1.13× | Win |
| CitmCatalog Small (minified) | 1,205 | 926 | 1.30× | Win |
| CitmCatalog Small (prettified) | 1,867 | 1,644 | 1.14× | Win |
| Discord Small (minified) | 1,448 | 1,215 | 1.19× | Win |
| Discord Small (prettified) | 1,732 | 1,672 | 1.04× | Win |
| Github Events Small (minified) | 1,200 | 1,150 | 1.04× | Win |
| Github Events Small (prettified) | 1,357 | 1,465 | 0.93× | **Loss** |
| Google Maps Response Small (minified) | 1,451 | 1,160 | 1.25× | Win |
| Google Maps Response Small (prettified) | 2,538 | 2,253 | 1.13× | Win |
| Instruments Small (minified) | 1,670 | 1,254 | 1.33× | Win |
| Instruments Small (prettified) | 2,507 | 2,071 | 1.21× | Win |
| Marine IK Small (minified) | 690 | 564 | 1.22× | Win |
| Marine IK Small (prettified) | 2,313 | 2,017 | 1.15× | Win |
| Mesh Small (minified) | 705 | 590 | 1.19× | Win |
| Mesh Small (prettified) | 1,170 | 1,005 | 1.16× | Win |
| Semantic Scholar Small (minified) | 1,661 | 1,685 | 0.99× | **Loss** |
| Semantic Scholar Small (prettified) | 1,901 | 2,018 | 0.94× | **Loss** |
| Twitter Small (minified) | 1,290 | 1,334 | 0.97× | **Loss** |
| Twitter Small (prettified) | 1,559 | 1,658 | 0.94× | **Loss** |
| Update Center Small (minified) | 2,066 | 1,964 | 1.05× | Win |
| Update Center Small (prettified) | 2,054 | 2,188 | 0.94× | **Loss** |

#### Freshly allocated objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 28 | 1 | 19 | 47 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 30 | 1 | 17 | 48 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 23 | 0 | 25 | 48 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 33 | 3 | 12 | 48 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 40 | 0 | 8 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 34 | 0 | 14 | 48 of 48 |
| **Aggregate** | **188** | **5** | **95** | **287 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 47 / 0 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 41 / 0 / 7 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 43 / 0 / 5 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 48 / 0 / 0 | 47 / 0 / 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 48 / 0 / 0 | 43 / 1 / 4 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 48 / 0 / 0 | 43 / 0 / 5 |
| **Aggregate** | **288 / 0 / 0** | **264 / 1 / 23** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.05× / 1.17× | 1.03× / 1.23× | 0.92× / 1.30× | 1.11× / 1.34× | 1.13× / 1.29× | 0.92× / 1.30× |
| Apache Builds (prettified) | 0.91× / 1.08× | 1.04× / 1.14× | 0.99× / 1.12× | 1.17× / 1.19× | 1.12× / 1.05× | 0.94× / 1.14× |
| Canada (minified) | 3.60× / 5.90× | 3.91× / 6.15× | 3.46× / 5.35× | 2.30× / 3.57× | 2.61× / 2.99× | 2.24× / 2.81× |
| Canada (prettified) | 2.82× / 4.43× | 3.13× / 4.33× | 2.98× / 4.36× | 2.10× / 2.46× | 2.17× / 2.39× | 2.17× / 2.57× |
| CitmCatalog (minified) | 1.25× / 1.56× | 1.14× / 1.54× | 1.27× / 1.65× | 1.09× / 1.45× | 1.12× / 1.32× | 1.24× / 1.50× |
| CitmCatalog (prettified) | 1.73× / 2.34× | 1.75× / 2.24× | 1.71× / 2.24× | 1.57× / 1.98× | 1.73× / 2.01× | 1.76× / 2.01× |
| Discord (minified) | 1.02× / 1.19× | 1.02× / 1.19× | 1.09× / 1.27× | 1.04× / 1.26× | 1.10× / 1.31× | 1.03× / 1.22× |
| Discord (prettified) | 1.02× / 1.14× | 1.03× / 1.08× | 1.07× / 1.13× | 1.07× / 1.22× | 1.04× / 1.15× | 1.03× / 1.13× |
| Github Events (minified) | 1.04× / 1.68× | 1.17× / 1.66× | 1.14× / 1.60× | 1.10× / 1.78× | 1.18× / 1.42× | 1.02× / 1.37× |
| Github Events (prettified) | 1.05× / 1.55× | 1.13× / 1.49× | 0.94× / 1.34× | 1.09× / 1.55× | 1.12× / 1.27× | 0.98× / 1.21× |
| Google Maps Response (minified) | 0.94× / 1.78× | 0.79× / 1.23× | 0.75× / 1.34× | 1.11× / 1.98× | 0.90× / 1.22× | 0.76× / 1.26× |
| Google Maps Response (prettified) | 0.82× / 1.96× | 0.79× / 1.11× | 0.73× / 1.24× | 0.89× / 1.75× | 0.79× / 1.10× | 0.71× / 1.14× |
| Instruments (minified) | 1.11× / 1.54× | 1.04× / 1.24× | 0.99× / 1.21× | 1.19× / 1.54× | 1.17× / 1.20× | 1.06× / 1.26× |
| Instruments (prettified) | 0.95× / 1.47× | 0.95× / 1.16× | 0.96× / 1.13× | 1.10× / 1.38× | 1.11× / 1.07× | 0.98× / 1.14× |
| Marine IK (minified) | 5.44× / 8.05× | 5.78× / 8.78× | 5.83× / 8.09× | 4.34× / 5.70× | 5.59× / 5.99× | 5.22× / 5.47× |
| Marine IK (prettified) | 2.29× / 3.25× | 2.46× / 3.42× | 2.57× / 3.40× | 2.25× / 2.78× | 2.31× / 2.53× | 2.21× / 2.64× |
| Mesh (minified) | 1.21× / 1.65× | 1.19× / 1.50× | 1.24× / 1.49× | 1.23× / 1.52× | 1.33× / 1.54× | 1.42× / 1.48× |
| Mesh (prettified) | 0.96× / 1.34× | 1.02× / 1.27× | 1.12× / 1.35× | 0.94× / 1.21× | 1.07× / 1.25× | 1.14× / 1.20× |
| Semantic Scholar (minified) | 1.08× / 1.31× (n/c) | 1.08× / 1.24× | 1.08× / 1.21× | 1.06× / 1.17× | 1.04× / 1.17× | 0.96× / 1.22× |
| Semantic Scholar (prettified) | 0.97× / 1.27× | 0.97× / 1.18× | 0.98× / 1.13× | 1.02× / 1.10× | 1.02× / 1.07× | 0.98× / 1.14× |
| Twitter (minified) | 1.06× / 1.67× | 1.14× / 1.52× | 1.18× / 1.56× | 1.16× / 1.61× | 1.09× / 1.33× | 1.12× / 1.39× |
| Twitter (prettified) | 1.20× / 1.67× | 1.19× / 1.44× | 1.19× / 1.55× | 1.17× / 1.46× | 1.13× / 1.29× | 1.12× / 1.29× |
| Update Center (minified) | 0.87× / 1.20× | 0.78× / 1.32× | 0.81× / 1.15× | 0.86× / 1.24× | 0.77× / 1.18× | 0.75× / 1.23× |
| Update Center (prettified) | 0.90× / 1.13× | 0.90× / 1.10× | 0.82× / 1.11× | 0.89× / 1.20× | 0.87× / 1.00× | 0.81× / 1.11× |
| Apache Builds Small (minified) | 1.02× / 1.66× | 0.84× / 1.37× | 0.80× / 1.43× | 1.05× / 1.71× | 1.23× / 1.58× | 1.08× / 1.45× |
| Apache Builds Small (prettified) | 0.94× / 1.48× | 0.84× / 1.21× | 0.82× / 1.21× | 0.95× / 1.54× | 1.01× / 1.18× | 1.03× / 1.30× |
| Canada Small (minified) | 1.79× / 2.82× | 2.48× / 3.52× | 2.34× / 3.54× | 1.78× / 2.94× | 1.82× / 2.25× | 1.96× / 2.38× |
| Canada Small (prettified) | 1.76× / 2.78× | 2.28× / 3.22× | 2.08× / 3.04× | 1.70× / 2.40× | 1.56× / 1.84× | 1.58× / 1.88× |
| CitmCatalog Small (minified) | 1.05× / 1.54× | 1.00× / 1.38× | 1.01× / 1.25× | 1.06× / 1.42× | 1.13× / 1.32× | 1.14× / 1.40× |
| CitmCatalog Small (prettified) | 1.14× / 1.56× | 1.13× / 1.36× | 1.06× / 1.31× | 1.23× / 1.57× | 1.18× / 1.32× | 1.19× / 1.40× |
| Discord Small (minified) | 1.04× / 1.41× | 1.09× / 1.24× | 1.07× / 1.23× | 1.06× / 1.35× | 1.12× / 1.22× | 1.12× / 1.28× |
| Discord Small (prettified) | 0.98× / 1.30× | 0.94× / 1.06× | 0.95× / 1.06× | 1.00× / 1.29× | 1.07× / 1.13× | 1.12× / 1.19× |
| Github Events Small (minified) | 0.97× / 1.41× | 0.94× / 1.35× | 0.90× / 1.29× | 0.95× / 1.38× | 1.14× / 1.33× | 1.08× / 1.48× |
| Github Events Small (prettified) | 0.97× / 1.36× | 0.94× / 1.25× | 0.89× / 1.21× | 0.97× / 1.26× | 1.05× / 1.15× | 1.19× / 1.28× |
| Google Maps Response Small (minified) | 0.92× / 1.86× | 0.81× / 1.21× | 0.84× / 1.23× | 0.49× / 1.70× | 0.99× / 1.17× | 0.93× / 1.26× |
| Google Maps Response Small (prettified) | 0.80× / 1.72× | 0.77× / 1.14× | 0.76× / 1.15× | 0.88× / 1.65× | 0.84× / 1.12× | 0.79× / 1.15× |
| Instruments Small (minified) | 1.16× / 1.76× | 1.20× / 1.59× | 1.11× / 1.47× | 1.27× / 1.61× | 1.30× / 1.36× | 1.32× / 1.52× |
| Instruments Small (prettified) | 1.09× / 1.52× | 1.14× / 1.37× | 1.09× / 1.36× | 1.13× / 1.36× | 1.18× / 1.19× | 1.11× / 1.27× |
| Marine IK Small (minified) | 1.95× / 2.42× | 2.23× / 3.03× | 2.27× / 2.84× | 1.88× / 2.33× | 2.02× / 2.17× | 1.90× / 2.13× |
| Marine IK Small (prettified) | 1.51× / 2.02× | 1.96× / 2.51× | 1.74× / 2.32× | 1.74× / 2.01× | 1.57× / 1.77× | 1.71× / 1.81× |
| Mesh Small (minified) | 1.05× / 1.77× | 1.01× / 1.35× | 0.98× / 1.33× | 1.05× / 1.98× | 1.05× / 1.29× | 1.13× / 1.24× |
| Mesh Small (prettified) | 0.90× / 1.75× | 1.01× / 1.33× | 0.99× / 1.24× | 0.82× / 1.78× | 0.95× / 1.23× | 0.99× / 1.09× |
| Semantic Scholar Small (minified) | 0.94× / 1.58× | 0.94× / 1.20× | 0.92× / 1.19× | 1.06× / 1.34× | 1.08× / 1.19× | 1.03× / 1.25× |
| Semantic Scholar Small (prettified) | 0.90× / 1.41× | 0.82× / 1.09× | 0.89× / 1.16× | 1.01× / 2.34× | 0.94× / 1.07× | 0.99× / 1.19× |
| Twitter Small (minified) | 0.96× / 1.27× | 1.00× / 1.12× | 0.99× / 1.14× | 0.97× / 1.13× | 1.14× / 1.17× | 1.18× / 1.39× |
| Twitter Small (prettified) | 0.99× / 1.25× | 1.01× / 1.12× | 0.98× / 1.14× | 0.95× / 1.11× | 1.04× / 1.03× | 1.09× / 1.15× |
| Update Center Small (minified) | 1.01× / 1.23× | 0.92× / 1.14× | 0.88× / 1.16× | 1.03× / 1.16× | 1.04× / 1.17× | 1.04× / 1.36× |
| Update Center Small (prettified) | 1.06× / 1.18× | 0.96× / 1.05× | 0.90× / 1.15× | 1.00× / 1.04× | 1.09× / 1.15× | 1.03× / 1.24× |

#### Reused objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 29 | 3 | 16 | 46 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 27 | 0 | 21 | 47 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 26 | 1 | 21 | 48 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 34 | 1 | 13 | 45 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 39 | 2 | 7 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 32 | 2 | 14 | 48 of 48 |
| **Aggregate** | **187** | **9** | **92** | **282 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 45 / 0 / 3 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 41 / 0 / 7 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 40 / 1 / 7 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 47 / 0 / 1 | 46 / 0 / 2 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 46 / 1 / 1 | 43 / 0 / 5 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 47 / 0 / 1 | 40 / 1 / 7 |
| **Aggregate** | **284 / 1 / 3** | **255 / 2 / 31** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.02× / 1.19× | 1.01× / 1.22× | 0.90× / 1.35× | 1.16× / 1.47× | 1.15× / 1.22× | 0.90× / 1.26× |
| Apache Builds (prettified) | 0.97× / 1.02× | 1.08× / 1.11× | 0.97× / 1.07× | 1.13× / 1.21× | 1.16× / 1.04× | 0.93× / 1.06× |
| Canada (minified) | 3.64× / 6.01× | 3.94× / 6.07× | 3.50× / 5.15× | 2.32× / 3.62× | 2.61× / 2.95× | 2.24× / 2.82× |
| Canada (prettified) | 2.74× / 4.41× | 3.10× / 4.42× | 2.82× / 4.07× | 2.11× / 2.47× | 2.18× / 2.39× | 2.17× / 2.60× |
| CitmCatalog (minified) | 1.25× / 1.56× | 1.15× / 1.55× | 1.23× / 1.65× | 1.10× / 1.47× | 1.12× / 1.30× | 1.24× / 1.49× |
| CitmCatalog (prettified) | 1.74× / 2.48× | 1.77× / 2.30× | 1.74× / 2.29× | 1.63× / 1.99× | 1.72× / 2.00× | 1.78× / 2.03× |
| Discord (minified) | 1.07× / 1.22× | 1.03× / 1.21× | 1.07× / 1.20× | 1.05× / 1.20× | 1.11× / 1.32× | 1.04× / 1.22× |
| Discord (prettified) | 1.05× / 1.13× | 1.03× / 1.07× | 1.04× / 1.09× | 1.09× / 1.17× | 1.07× / 1.15× | 1.04× / 1.14× |
| Github Events (minified) | 1.11× / 1.67× | 1.20× / 1.66× | 1.13× / 1.60× | 1.09× / 1.52× | 1.14× / 1.37× | 1.03× / 1.36× |
| Github Events (prettified) | 1.09× / 1.48× | 1.13× / 1.43× | 0.96× / 1.33× | 1.10× / 1.36× | 1.11× / 1.25× | 0.99× / 1.18× |
| Google Maps Response (minified) | 0.94× / 1.85× | 0.82× / 1.22× | 0.78× / 1.33× | 1.09× / 2.08× | 0.91× / 1.23× | 0.76× / 1.26× |
| Google Maps Response (prettified) | 0.88× / 1.76× | 0.77× / 1.13× | 0.76× / 1.18× | 0.85× / 1.86× | 0.78× / 1.11× | 0.72× / 1.13× |
| Instruments (minified) | 1.09× / 1.47× | 1.10× / 1.30× | 1.02× / 1.27× | 1.24× / 1.54× | 1.19× / 1.21× | 1.05× / 1.25× |
| Instruments (prettified) | 1.01× / 1.34× | 0.99× / 1.07× | 1.01× / 1.17× | 1.10× / 1.32× | 1.10× / 1.07× | 0.99× / 1.14× |
| Marine IK (minified) | 5.51× / 7.88× | 5.60× / 8.89× | 5.79× / 8.50× | 4.35× / 5.78× | 5.61× / 6.00× | 5.21× / 5.51× |
| Marine IK (prettified) | 2.40× / 3.39× (n/c) | 2.47× / 3.44× | 2.42× / 3.47× | 2.23× / 2.72× | 2.32× / 2.53× | 2.22× / 2.63× |
| Mesh (minified) | 1.23× / 1.65× | 1.21× / 1.45× | 1.30× / 1.46× | 1.23× / 1.39× | 1.32× / 1.43× | 1.41× / 1.36× |
| Mesh (prettified) | 0.91× / 1.33× | 1.04× / 1.19× | 1.11× / 1.26× | 0.94× / 1.10× | 1.06× / 1.15× | 1.13× / 1.11× |
| Semantic Scholar (minified) | 1.01× / 1.29× | 1.10× / 1.26× | 1.09× / 1.19× | 1.07× / 1.21× | 1.05× / 1.15× | 0.96× / 1.20× |
| Semantic Scholar (prettified) | 1.00× / 1.26× (n/c) | 0.94× / 1.24× (n/c) | 1.00× / 1.08× | 1.05× / 1.13× (n/c) | 1.03× / 1.04× | 0.97× / 1.12× |
| Twitter (minified) | 1.10× / 1.68× | 1.13× / 1.53× | 1.22× / 1.60× | 1.15× / 1.56× | 1.10× / 1.34× | 1.13× / 1.40× |
| Twitter (prettified) | 1.16× / 1.67× | 1.14× / 1.44× | 1.22× / 1.57× | 1.18× / 1.44× | 1.13× / 1.29× | 1.12× / 1.28× |
| Update Center (minified) | 0.86× / 1.16× | 0.82× / 1.21× | 0.82× / 1.17× | 0.83× / 1.28× | 0.79× / 1.13× | 0.70× / 1.23× |
| Update Center (prettified) | 0.88× / 1.12× | 0.88× / 1.05× | 0.80× / 1.15× | 0.89× / 1.19× (n/c) | 0.84× / 0.99× | 0.75× / 1.13× |
| Apache Builds Small (minified) | 1.03× / 1.23× | 0.84× / 1.35× | 0.77× / 1.34× | 1.01× / 1.33× | 1.24× / 1.41× | 1.03× / 1.30× |
| Apache Builds Small (prettified) | 0.92× / 1.10× | 0.82× / 1.09× | 0.85× / 1.11× | 0.91× / 1.17× | 1.01× / 1.04× | 1.05× / 1.05× |
| Canada Small (minified) | 2.21× / 3.34× | 2.54× / 3.69× | 2.38× / 3.64× | 1.99× / 3.41× | 2.00× / 2.57× | 2.04× / 2.63× |
| Canada Small (prettified) | 1.88× / 2.97× | 2.40× / 3.40× | 2.06× / 3.07× | 0.61× / 1.45× | 1.65× / 1.97× | 1.62× / 1.97× |
| CitmCatalog Small (minified) | 1.03× / 1.36× | 1.02× / 1.29× | 1.00× / 1.21× | 1.02× / 1.30× (n/c) | 1.19× / 1.35× | 1.15× / 1.37× |
| CitmCatalog Small (prettified) | 1.14× / 1.47× | 1.13× / 1.35× | 1.07× / 1.26× | 1.22× / 1.44× | 1.18× / 1.28× | 1.22× / 1.43× |
| Discord Small (minified) | 1.02× / 1.22× | 1.07× / 1.18× | 1.03× / 1.14× | 1.04× / 1.15× | 1.16× / 1.18× | 1.14× / 1.25× |
| Discord Small (prettified) | 0.97× / 1.16× | 0.96× / 1.06× | 0.98× / 1.00× | 1.02× / 1.08× | 1.03× / 1.02× | 1.13× / 1.13× |
| Github Events Small (minified) | 0.94× / 1.40× | 0.94× / 1.32× | 0.89× / 1.28× | 0.99× / 1.27× | 1.14× / 1.33× | 1.10× / 1.51× |
| Github Events Small (prettified) | 1.00× / 1.23× | 0.97× / 1.14× | 0.90× / 1.16× | 0.96× / 1.22× | 1.07× / 1.15× | 1.14× / 1.22× |
| Google Maps Response Small (minified) | 0.91× / 1.88× | 0.84× / 1.19× | 0.84× / 1.20× | 1.06× / 1.83× | 1.03× / 1.20× | 0.90× / 1.24× |
| Google Maps Response Small (prettified) | 0.79× / 1.67× | 0.77× / 1.10× | 0.77× / 1.12× | 0.92× / 1.58× | 0.86× / 1.07× | 0.78× / 1.13× |
| Instruments Small (minified) | 1.26× / 1.73× | 1.25× / 1.39× | 1.17× / 1.48× | 1.34× / 1.51× | 1.28× / 1.32× | 1.31× / 1.46× |
| Instruments Small (prettified) | 1.11× / 1.48× | 1.13× / 1.32× | 1.09× / 1.30× | 1.13× / 2.27× | 1.15× / 1.14× | 1.14× / 1.28× |
| Marine IK Small (minified) | 2.07× / 2.70× | 2.44× / 3.15× | 2.42× / 2.89× | 2.08× / 2.44× | 2.14× / 2.29× | 2.05× / 2.31× |
| Marine IK Small (prettified) | 1.62× / 2.20× | 2.05× / 2.68× | 1.78× / 2.46× | 1.75× / 2.11× | 1.60× / 1.80× | 1.74× / 1.83× |
| Mesh Small (minified) | 1.09× / 1.25× | 0.96× / 1.15× | 1.08× / 1.24× | 1.04× / 1.12× | 1.10× / 1.18× | 1.22× / 1.13× |
| Mesh Small (prettified) | 0.84× / 1.24× | 0.97× / 1.21× | 0.99× / 1.23× | 1.61× / 0.92× | 0.95× / 1.10× | 1.00× / 0.94× |
| Semantic Scholar Small (minified) | 0.94× / 1.54× | 0.92× / 1.17× | 0.92× / 1.17× | 1.11× / 1.32× | 1.08× / 1.17× | 1.03× / 1.20× |
| Semantic Scholar Small (prettified) | 0.88× / 1.37× | 0.82× / 1.08× | 0.89× / 1.12× | 0.98× / 1.19× | 0.95× / 1.00× | 1.00× / 1.15× |
| Twitter Small (minified) | 0.95× / 1.35× | 0.98× / 1.11× | 1.01× / 1.10× | 0.97× / 1.19× | 1.12× / 1.12× | 1.12× / 1.25× |
| Twitter Small (prettified) | 0.96× / 1.27× | 0.96× / 1.13× | 0.96× / 1.14× | 0.94× / 1.09× | 1.10× / 1.05× | 0.97× / 1.04× |
| Update Center Small (minified) | 1.06× / 1.33× | 0.92× / 1.14× | 0.87× / 1.14× | 0.98× / 1.24× | 1.01× / 1.17× | 0.97× / 1.35× |
| Update Center Small (prettified) | 1.04× / 1.19× | 0.96× / 1.03× | 0.96× / 1.05× | 0.98× / 1.08× | 1.10× / 1.16× | 1.14× / 1.25× |

#### Validation

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 4,268 | 2,462 | 1.73× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 6,074 | 2,486 | 2.44× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 5,522 | 2,349 | 2.35× | Win |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 3,397 | 1,445 | 2.35× | Win |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 4,778 | 2,020 | 2.37× | Win |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 4,682 | 1,710 | 2.74× | Win |

## 3. The single-pass path: `json_cursor` over raw text

The fused path is implemented as `json_cursor<parseOpts, read_buffer_ptr>`, which walks the raw bytes of the document exactly once.

**Compile-time key fusion.** We remember thinking: "Why would we check this as two separate operations?" Given that you know both the key and the punctuation around it at compile time, and only need to compare them at runtime, we decided that it would make sense to fuse the comparison into a single operation. This is for minified input, with `knownOrder` set:

```cpp
template<uint64_t index, typename literal_type> consteval auto makeMemberLiteralNew(const literal_type& keyLiteral) noexcept {
	if constexpr (index > 0) {
		return string_literal{ "," } + string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	} else {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	}
}
```

**Learned key order.** This one was born randomly one day, with the thought: "Whoa, what if we could skip hashing JSON keys, and just test them after assuming that they are in the declared order, only falling back to a hash map if it fails." With `knownOrder` set, that is what the parser does. When the declared member doesn't match, it tries the member that it last found in that position, and only then hashes the key (`hash_map<value_type>::findIndex`) and remembers the result for next time. That memory, `antiHashStatesNew`, is a static array of relaxed atomics for each type, shared between threads.

`knownOrder` is not the way to go if you are parsing partial or varying-order keys. Without it, every key goes straight to the hash map. This sweep has no full-parse test with its keys out of order, so we have not measured what a miss costs.

**Depth-predicted indentation.** We saw Glaze [6] doing something similar, and decided to see how far we could take it in our own code. The parser measures, when starting the document, what the whitespace character is, as well as the width of each indentation level. Then later on, as it parses through the various levels of the document, it uses these values to predict how much whitespace it is likely going to skip. It verifies that this is the case and skips it, or falls back to a simple scalar skip if not. Up to 14 bytes of indentation, plus the newline in front of it, are verified with a single 16-byte load.

## 4. Stage 1: structural indexing, Jsonifier style

When the workload *does* justify a structural index, Jsonifier's stage 1 (`simd_string_reader`) uses the same bitmask algebra as simdjson [1]. The companion paper *Batched Drain, Fused Scan* [3] covers it in full, so this section only covers what the rest of this paper needs.

simdjson goes block by block: it writes out the positions from the previous 64-byte block while it classifies the current one. Jsonifier classifies several blocks first, and then writes out all of their positions together. Jsonifier has done it this way since its first commit, in January 2023.

To pick the number of blocks per step, and the number of positions written per burst (the tape step), we ran cartesian sweeps over the values 1, 2, 4 and 8. On AVX-512 the winner was 8 blocks under Clang, 4 under GCC and 2 under MSVC. Every other target uses 4 blocks, with a tape step of 2, except for NEON under GCC, where it is 4. AVX-512 has no tape step, since it writes the positions with a vector compress instead. These values were tuned on our own benchmark suite, so other workloads may prefer different ones.

On x86, a block with no quotes in it skips the carry-less multiply that works out which bytes are inside of strings, except in AVX-512 builds made on Intel processors. NEON always computes it.

## 5. Stage 2: the tape-driven iterator

Jsonifier started out as more or less a perfect clone of simdjson. Then we learned about Glaze [6], and branched out into adding the compile-time perfect hash maps. Then we discovered that the two-stage pipeline ran faster only for prettified JSON, which by now is down to the number-heavy documents of §2.4.

Both paths share the same parsing code, and only the iterator changes: `json_cursor` walks the raw bytes in the fused path (`read_buffer_ptr`), and the tape entries in the two-stage path (`write_structural_index_ptr`).

When skipping an unwanted object or array with the two-stage method, it is already known where every object boundary is, so it is skipped using these structurals. With the fused method, it is skipped 64 bytes at a time, counting the start and end of every object and array outside of strings, until the end is hit. With both, once an object has every member that you asked for, the parser jumps to its closing brace.

Prettifying always uses the tape, while minifying goes through the document in a single pass, without one.

## 6. Distributed UTF-8 validation

simdjson validates the entire input as UTF-8 during stage 1, 64 bytes at a time, with a fast exit for blocks that are plain ASCII. One day we had the thought: "Wait, do you need to validate all of the bytes as UTF-8, or is that already handled implicitly by the surrounding JSON grammar?" We asked Gemini, who suggested that it would make sense to do it the way that we now do it.

The bytes only need to be validated as valid UTF-8 inside of the strings because, by definition, every other value that gets parsed gets validated as valid UTF-8, whether you are validating that it is a valid number, null, bool, or structural. The catch is that invalid UTF-8 bytes could get through if you skip a value, while simdjson's stage 1 checks those too. Run our `validateJson` function over the document, if you need to validate even skipped values.

The validator uses the same range-based algorithm as simdjson, except on AVX-512, where simdjson now uses a different one. There is no option to turn it off, because we are not interested in maintaining extra code paths that could possibly support security vulnerabilities. The companion paper *Batched Drain, Fused Scan* [3] covers the validator in full in its §6.

## 7. Where the two libraries stand

| | simdjson | Jsonifier |
|---|---|---|
| When stage 1 runs | On every document | When prettifying, or parsing with `partialRead` set |
| Full-document parse | Stage 1, then On Demand traversal | One fused pass over the raw bytes |
| UTF-8 validation | Every byte of the input, in stage 1 | The bytes of each string, when it is read |
| Instruction set | Core and DOM API picked at run time; On Demand mostly fixed at compile time | Picked at build time |

We pick the instruction set at build time because it allows for easier force-inlining of the various functions, given that it allows for easier "header-only" builds without translation unit boundaries. The cost is that a binary for mixed hardware has to be configured for the lowest instruction set that it must support.

Mind you, in our ClickHouse fork, using our [`clickhouse` branch](https://github.com/nihilai-collective/Jsonifier/tree/clickhouse), we managed to work out runtime CPU selection while retaining full force-inlining, if you are willing to accept building the library up to three times. Each instruction set gets its own namespace in that branch, so that the builds can live in one binary. Nothing in this paper was measured on that branch.

## 8. Conclusion

The two-stage design, by Langdale and Lemire [1], is a great algorithm that has a solid place in JSON parsing. You should use it if you find that it performs better than the fused method, where you have measured it to be appropriate, in the case where you care about performance.

If you only remember one thing from this paper, we would like for it to be this: you should never accept the current "status quo" for a given "ceiling" in performance engineering.

---

*Jsonifier is MIT-licensed and available at github.com/nihilai-collective/Jsonifier [4]. Benchmark methodology and full sweep data: github.com/nihilai-collective/Json-Performance [5].*

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson. https://github.com/simdjson/simdjson (commit 347314131).
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
6. Glaze. https://github.com/stephenberry/glaze
