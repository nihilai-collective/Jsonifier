# Quick Start

## The Setup

First, you want to include our top-level `<jsonifier>` include, then you want to instantiate a single instance of `jsonifier_core<>`, and reuse this across parses/serializations, in order to avoid superfluous allocations.

```cpp
#include <jsonifier>

jsonifier::jsonifier_core<> parser;
```

## Define Your Types

Let's model a small event catalog with nested structs, optionals, containers, and one field whose JSON name doesn't match its C++ name:

```cpp
struct event {
    int64_t id{};
    std::string name{};
    std::optional<std::string> logo{};
    std::vector<int64_t> topicIds{};
};

struct catalog {
    std::unordered_map<std::string, event> events{};
    std::string schema_version{};
};
```

## Register the Types

For each struct you want to serialize or parse, specialize `jsonifier::core`, then run each of its members through our `createValue<>()` function, where you pass each of the members as pointer-to-struct-member non-type-template-parameters.

```cpp
template<> struct jsonifier::core<event> {
    using value_type = event;
    static constexpr auto parseValue = createValue<
        &value_type::id,
        &value_type::name,
        &value_type::logo,
        &value_type::topicIds>();
};

template<> struct jsonifier::core<catalog> {
    using value_type = catalog;
    static constexpr auto parseValue = createValue<
        &value_type::events,
        makeJsonEntity<&value_type::schema_version, "schema-version">()>();
};
```

Also, if you require a member to be named something that is not what the member is called, use our `makeJsonEntity<>()` function, where you first pass the pointer-to-struct-member non-type-template-parameter, and then a string-literal representing the desired name.

## Parse

```cpp
std::string json = R"({
    "events": {
        "42": {"id": 42, "name": "Concert", "logo": null, "topicIds": [1, 2, 3]}
    },
    "schema-version": "1.0"
})";

catalog data;
parser.parseJson(data, json);
```

That's it. `parseJson` takes the destination object first, then the source JSON. The nested structs, the map, the optional handling `null`, the renamed key: all handled automatically because the schema was registered.

If parsing fails, `parser.getError()` returns the error, with source location tracking. See [Error Handling](errors.md) for the details.

## Serialize

```cpp
std::string output;
parser.serializeJson(data, output);
```

The order flips relative to `parseJson`: source object first, destination buffer second. `output` now holds the JSON representation of `data`.

By default, output is minified. To pretty-print:

```cpp
parser.serializeJson<jsonifier::serialize_options{ .prettify = true }>(data, output);
```

## Full Example

Everything together:

```cpp
#include <jsonifier>
#include <iostream>

struct event {
    int64_t id{};
    std::string name{};
    std::optional<std::string> logo{};
    std::vector<int64_t> topicIds{};
};

struct catalog {
    std::unordered_map<std::string, event> events{};
    std::string schema_version{};
};

template<> struct jsonifier::core<event> {
    using value_type = event;
    static constexpr auto parseValue = createValue<
        &value_type::id,
        &value_type::name,
        &value_type::logo,
        &value_type::topicIds>();
};

template<> struct jsonifier::core<catalog> {
    using value_type = catalog;
    static constexpr auto parseValue = createValue<
        &value_type::events,
        makeJsonEntity<&value_type::schema_version, "schema-version">()>();
};

int32_t main() {
    jsonifier::jsonifier_core<> parser;

    std::string json = R"({"events":{"42":{"id":42,"name":"Concert","logo":null,"topicIds":[1,2,3]}},"schema-version":"1.0"})";
    catalog data;
    if (!parser.parseJson(data, json)) {
        std::cout << "Parse error: " << parser.getError() << std::endl;
        return 1;
    }

    std::string output;
    parser.serializeJson(data, output);
    std::cout << output << std::endl;

    return 0;
}
```

Compile with a C++23 compiler and Jsonifier linked (`Jsonifier::Jsonifier` if you're using CMake) and it runs.

## What's Next

You now have the basics. From here, pick what you need:

- **[Reflection](reflection.md)**: the full guide to registering types, including inheritance, custom serialization, and more advanced `makeJsonEntity` patterns
- **[Serializing & Parsing](usage_serializing_parsing.md)**: every parse and serialize option, including the ones this page skipped
- **[Known Order Parsing](known_order.md)**: when you can guarantee JSON keys arrive in declaration order, the parser can skip lookup entirely for a significant speedup
- **[Partial Reading](partial_reading.md)**: for parsing JSON where the key order isn't guaranteed
- **[Error Handling](errors.md)**: for production error reporting with source locations

If you're benchmarking or shipping to production, [Optimizing For Minified JSON](optimizing_for_minified_json.md) and [CPU Architecture Selection](cpu_architecture_selection.md) are also worth a look.
