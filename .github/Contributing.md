# Contributing to Jsonifier

Thanks for choosing to contribute to Jsonifier.

## Reporting Bugs

Open an issue and include:

- A minimal repro of the problem.
- Compiler and version, operating system, and target CPU architecture.
- Intended/expected behavior versus actual behavior.
- For performance regressions, please include which benchmark you ran, as well as the numbers before and after.

## Proposing Changes

In order to contribute to Jsonifier:

1. Please ensure that your changes do not introduce any failures across any of our unit tests, on any of our intended platforms.
2. Please ensure that the code matches our surrounding code style.
3. Please ensure that you have either introduced no general performance regressions, or have isolated platform-specific regressions via preprocessor filtering, as seen in other parts of our codebase.

| OS      | Compilers |
|---------|-----------|
| Ubuntu  | Clang, GCC |
| macOS   | Clang, GCC |
| Windows | MSVC |

## Code Style

- Run `run-clang-format.ps1` before committing; formatting follows the repository `.clang-format`.
- Do not add explanatory comments to code. Write self-documenting code instead. Comments that attribute algorithms, techniques, or implementations to their original authors or sources are explicitly permitted. If current-us cannot write self-documenting code, then future-us does not deserve to understand it.
- Please only include what the file actually uses.

### Declarations

- Namespace scoped constants are always marked `inline constexpr`.
- Class-scope constants are always marked `static constexpr`.
- Function-local constants are almost always marked `static constexpr`.
- Every member function that does not modify its object is always marked `const`.
- Every function that cannot throw is always marked `noexcept`. Functions that may grow a caller's buffer or container (and so may throw `std::bad_alloc`) are the exception to this rule.
- Every function that only ever runs at compile time is always marked `consteval`.
- Every function that is not `consteval` is always marked `inline` or `JSONIFIER_INLINE`. A recursive function gets marked as plain `inline`, since GCC rejects force-inlining a recursive function.
- Every `enum` is derived from the smallest unsigned integer type that holds all of its values. An enum that needs a negative value is derived from the smallest signed type instead.

### Member Ordering

Please order the members of every struct and class as follows:

1. Please list type aliases (`using ... =`), in the order that the standard library uses for the same names. Project-specific aliases sit directly after the standard alias they extend (for example `r_reference` after `reference`).
2. List constructors and assignment operators in the following order: default constructor, parameterized constructors, move assignment, move constructor, copy assignment, copy constructor.
3. List all other functions, in descending order of the character count of each function's longest line.
4. Destructor.
5. Data members, ordered first to minimize padding (descending alignment), then in descending order of the character count of each member's line.

Please order namespace-scope functions following the same longest-line rule, except that dependencies come first and overloads of the same name keep their relative order.

## Licensing

By contributing, you agree that your contributions are licensed under the project's MIT license (see [License.md](../License.md)).
