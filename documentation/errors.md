# Error Handling

Every Jsonifier operation reports failures through a unified error mechanism: the operation returns `false`, and the details are available from `parser.getError()`. This page covers everything the error type exposes and every status code you might encounter.

## The Basic Pattern

Every parser method that can fail returns `bool`. When one returns `false`, inspect the error:

```cpp
if (!parser.parseJson(data, json)) {
    std::cout << parser.getError() << std::endl;
}
```

`parser.getError()` returns a reference to the parser's most recent `error`, and `parser.hasError()` tells you whether one is recorded. The parser keeps one error, not a list, so inspect it before calling the parser again.

The error is cleared at the start of each parse, minify, prettify, and validate call, so `hasError()` is `false` after a successful one.

## What an `error` Contains

An `error` carries enough information to diagnose exactly what went wrong and where. Streaming an `error` to `std::ostream` produces something like:

```
Error of Class: parsing, of Type: missing_comma, at global index: 47, on line: 3, at local index: 12
Here's some of the string's values: '"' 'i' 'd' '"' ':' ' ' '4' '2' ...
In file: /path/to/jsonifier-incl/parsing/parse_impl.hpp, at line/column: 218:24
```

Breaking that down:

- **`Error of Class:`**: which operation produced the error (`parsing`, `minifying`, `prettifying`)
- **`of Type:`**: the specific status enum value (`missing_comma`, `invalid_string_characters`, etc.) as a human-readable string
- **`global index`**: the byte offset in your input where the error was detected
- **`line`**: the line number within your input (1-indexed, counted by newlines)
- **`local index`**: the column within that line
- **`Here's some of the string's values:`**: up to 16 bytes of context starting at the error position (tabs normalized to spaces), byte-by-byte with escape sequences printed (`\n`, `\t`, `\x00`, etc.) so you can see exactly what was there, including invisible or non-printable characters
- **`In file: ..., at line/column: ...`**: the source location **inside Jsonifier's own code** where the error was reported. This is Jsonifier's internal file/line/function, not your code, useful for reporting bugs or understanding which parser path detected the issue.

## Accessing Fields Programmatically

If you want to route errors into your own logging or telemetry system rather than printing them, the `error` type exposes a templated conversion operator and public fields:

```cpp
if (!parser.parseJson(data, json)) {
    const auto& err = parser.getError();
    uint64_t raw_code = err;
    parse_statuses parse_code = err;

    if (parse_code == parse_statuses::missing_comma) {
        // handle this specific case
    }
}
```

- **`template<typename T> operator T()`**: `static_cast`s the raw status code to whatever you convert to: `uint64_t` for the integer, `parse_statuses` (or another status enum) for switching
- **`hasError()`**: whether an error is recorded
- **`operator==`**: compares two errors by class, type, and their three input pointers
- **Public fields**: `status_class`, `errorType`, `fileName`, `fileLine`, `fileColumn`, and the `rootIter` / `errorPos` / `endIter` pointers into the input the error was raised against (only valid while that input is alive). The byte offset of the error is `errorPos - rootIter`

For the full formatted string, call `err.reportError()`. It builds the same text that streaming to `std::ostream` produces and returns it as a `jsonifier::string`, so call it while the input is still alive.

## The Status Classes

Every error has a status class (`status_classes`). Three are in use:

| Class | Operation | Status Enum |
|-------|-----------|-------------|
| `parsing` | `parseJson`, `validateJson` | `parse_statuses` |
| `minifying` | `minifyJson` | `minify_statuses` |
| `prettifying` | `prettifyJson` | `prettify_statuses` |

Each class has its own status enum; all of them live in `namespace jsonifier::internal`. The status names below are what you'll see in the `of Type:` field. A `validating` class and a `validate_statuses` enum also exist, but nothing reports them today.

### Parse Statuses

Produced by `parseJson` and `validateJson`. The [generic parser](generic_parsing.md) returns the same enum from its accessors:

| Status | Meaning |
|--------|---------|
| `success` | No error |
| `missing_key_start` | Expected a `"` opening an object key, got something else |
| `missing_object_start` | Expected `{`, got something else |
| `missing_object_end` | Expected `}`, got something else |
| `missing_array_start` | Expected `[`, got something else |
| `missing_array_end` | Expected `]`, got something else |
| `invalid_string_characters` | String contained bytes that aren't valid in a JSON string (bad escape, invalid Unicode, illegal control character, etc.) |
| `missing_colon` | Expected `:` between an object key and value, got something else |
| `missing_comma` | Expected `,` between elements, got something else |
| `invalid_number_value` | Number token doesn't parse as a valid JSON number |
| `invalid_null_value` | Expected `null`, got a different token |
| `invalid_bool_value` | Expected `true` or `false`, got a different token |
| `no_input` | Input buffer was empty |
| `unfinished_input` | Input ended before the JSON value was complete |
| `unexpected_string_end` | String or container ended prematurely |
| `unexpected_end_of_input` | Ran off the end of the buffer while inside a value |
| `exceeded_max_depth` | JSON nesting exceeded the `maxDepth` parse option (default 1024) |
| `unexpected_token` | Token at this position doesn't fit any type the parser expected |
| `incorrect_type` | Generic parser: the value is not the requested type |
| `no_such_field` | Generic parser: the object has no such key |
| `index_out_of_bounds` | Generic parser: array index past the end |
| `invalid_json_pointer` | Generic parser: malformed JSON Pointer |
| `capacity` | Generic parser: the input is larger than the parser can index |

### Minify Statuses

Produced by `minifyJson`:

| Status | Meaning |
|--------|---------|
| `success` | No error |
| `no_input` | Input was empty |
| `invalid_string_length` | A string was never closed |

### Prettify Statuses

Produced by `prettifyJson`:

| Status | Meaning |
|--------|---------|
| `success` | No error |
| `no_input` | Input was empty |
| `imbalanced_braces` | More closing brackets than opening ones |
| `incorrect_structural_index` | Structural scanner produced an unexpected token |
| `unclosed_object` | Input ended with an object still open |
| `unclosed_array` | Input ended with an array still open |

### Serialization

`serializeJson` has no status enum and never records an error: it consumes a valid C++ object and produces valid JSON, returning `bool`.

## Error Handling in Production

A reasonable pattern for production code:

```cpp
if (!parser.parseJson(data, json)) {
    const auto& err = parser.getError();
    parse_statuses status = err;

    switch (status) {
        case parse_statuses::no_input:
            return handle_empty_input();
        case parse_statuses::exceeded_max_depth:
            return handle_adversarial_input();
        default:
            log_parse_error(err.reportError());
            return handle_malformed_input();
    }
}
```

The status is enough for high-level branching. The full `reportError()` string is what you want in logs.

## What's Next

- **[Serializing & Parsing](usage_serializing_parsing.md)**: the operations that produce these errors
- **[Validating](validating.md)**: when to use `validateJson` for pre-flight checking
- **[Minifying](minifying.md)** and **[Prettifying](prettifying.md)**: the string-transform operations and their error modes

---