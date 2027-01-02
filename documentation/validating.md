# Validating

What validating a JSON document does is it verifies whether or not the JSON data complies with what is "defined" as a "valid JSON document", by RFC8259.

## How To Use it in Jsonifier

```cpp
jsonifier::jsonifier_core<> parser;

std::string json = R"({
    "name": "Concert",
    "id": 42
})";

parser.validateJson(json);
```

## Return Value

This function returns a boolean - set to `true` if the process completed successfully, `false` otherwise.

## Error Handling

Validating reports errors through the same `parser.getError()` method as parsing:

```cpp
if (!parser.validateJson(input)) {
    std::cout << "Validate error: " << parser.getError() << std::endl;
}
```

There are some possible `parse_statuses` that can be reported using this mechanism, they are:
- `missing_key_start`
- `missing_object_end`
- `missing_array_end`
- `invalid_string_characters`
- `missing_colon`
- `missing_comma`
- `invalid_number_value`
- `invalid_null_value`
- `invalid_bool_value`
- `no_input`
- `unfinished_input`
- `unexpected_end_of_input`
- `exceeded_max_depth`
- `unexpected_token`

## What's Next

- **[UTF-8 Validation](utf8_validation.md)**: details on the UTF-8 validator that `validateJson` uses under the hood
- **[Error Handling](errors.md)**: full breakdown of the status codes and the `error` type
- **[Serializing & Parsing](usage_serializing_parsing.md)**: when you need typed values, not just a valid/invalid answer

---