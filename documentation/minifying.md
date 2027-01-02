# Minifying

What minifying a JSON document does is it removes all inter-structural whitespace, that is - it trims out all of the whitespace that is not inside a string.
It can be useful for packing the JSON data more efficiently before moving it around.

## How To Use it in Jsonifier

```cpp
jsonifier::jsonifier_core<> parser;

std::string pretty = R"({
    "name": "Concert",
    "id": 42
})";

std::string minified;
parser.minifyJson(pretty, minified);
```

## Return Value

This function returns a boolean - set to `true` if the process completed successfully, `false` otherwise.

## Error Handling

Minifying can report errors through the same `parser.getError()` method as parsing:

```cpp
if (!parser.minifyJson(input, output)) {
    std::cout << "Minify error: " << parser.getError() << std::endl;
}
```

There are some possible `minify_statuses` that can be reported using this mechanism, they are:
- `no_input`
- `invalid_string_length`

## What's Next

- **[Prettifying](prettifying.md)**: the inverse operation, adding indentation and newlines for human readability
- **[Serializing & Parsing](usage_serializing_parsing.md)**: for producing JSON directly from typed C++ objects
- **[Error Handling](errors.md)**: full breakdown of error reporting including minifier errors
