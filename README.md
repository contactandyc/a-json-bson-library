# Overview of A JSON BSON Library

The A JSON BSON Library is an ultra-fast, zero-allocation bridge for translating data directly between JSON and binary BSON. Rather than building memory-heavy Abstract Syntax Trees (ASTs) as intermediaries, this library fuses `a-json-sax-library` and `a-bson-sax-library` to stream raw bytes from one format to another. 

By operating entirely on SAX events, it achieves $O(1)$ memory usage. Furthermore, it natively supports **MongoDB Extended JSON**, seamlessly squashing expanded string representations (like `{"$oid": "..."}`) into compact native BSON binary types, and expanding them back out when streaming from BSON to JSON.

## Dependencies

* [A memory library](https://github.com/contactandyc/a-memory-library) for buffer and pool management
* [A JSON SAX library](https://github.com/contactandyc/a-json-sax-library) for event-driven JSON parsing
* [A BSON SAX library](https://github.com/contactandyc/a-bson-sax-library) for event-driven BSON parsing

## Installation

### Clone the library and change to the directory

```bash
git clone [https://github.com/contactandyc/a-json-bson-library.git](https://github.com/contactandyc/a-json-bson-library.git)
cd a-json-bson-library

```

### Build and install library

```bash
mkdir -p build
cd build
cmake ..
make
make install

```

## An Example

```c
#include <stdio.h>
#include <string.h>
#include "a-json-bson-library/ajson_bson.h"
#include "a-memory-library/aml_pool.h"
#include "a-memory-library/aml_buffer.h"

int main() {
    // 1. Setup Memory Pool and Buffers
    aml_pool_t *pool = aml_pool_init(1024);
    aml_buffer_t *bson_bh = aml_buffer_init(1024);
    aml_buffer_t *json_bh = aml_buffer_init(1024);

    // 2. Input JSON (Includes MongoDB Extended JSON ObjectId)
    const char *source_json = "{\"_id\":{\"$oid\":\"507f1f77bcf86cd799439011\"},\"active\":true}";
    
    // Note: ajson_stream_to_bson is destructive to the input string, so we copy it
    char *json_copy = aml_pool_strdup(pool, source_json);

    // 3. Stream JSON directly to Binary BSON (O(1) memory)
    int rc1 = ajson_stream_to_bson(json_copy, json_copy + strlen(json_copy), bson_bh);
    if (rc1 != 0) {
        fprintf(stderr, "Failed to stream JSON to BSON\n");
        return 1;
    }
    printf("Successfully packed into %zu bytes of BSON.\n", aml_buffer_length(bson_bh));

    // 4. Stream Binary BSON back out to JSON (O(1) memory)
    int rc2 = abson_stream_to_json(aml_buffer_data(bson_bh), aml_buffer_length(bson_bh), json_bh);
    if (rc2 != 0) {
        fprintf(stderr, "Failed to stream BSON to JSON\n");
        return 1;
    }

    // Null-terminate the output buffer so we can print it
    aml_buffer_appendc(json_bh, '\0');
    printf("Reconstructed JSON: %s\n", (char *)aml_buffer_data(json_bh));

    // 5. Clean up
    aml_buffer_destroy(json_bh);
    aml_buffer_destroy(bson_bh);
    aml_pool_destroy(pool);
    return 0;
}

```

## Core Functions

### `ajson_stream_to_bson`

```c
int ajson_stream_to_bson(char *json, char *json_ep, aml_buffer_t *out_bson);

```

Streams a JSON string directly into a binary BSON buffer.

* **Zero-Allocation**: No AST or DOM is created.
* **Destructive**: Modifies the input `json` buffer in-place during parsing to avoid copying memory. Pass a duplicated string if you need to preserve the original.
* **Buffer Squashing**: Automatically detects MongoDB Extended JSON structures (like `{"$oid": "..."}`) and squashes them into their compact, native BSON binary equivalents (e.g., a 12-byte payload).
* **Returns**: `0` on success, or non-zero on malformed JSON.

### `abson_stream_to_json`

```c
int abson_stream_to_json(const void *bson, size_t length, aml_buffer_t *out_json);

```

Streams a binary BSON payload directly into a formatted JSON string buffer.

* **Zero-Allocation**: No AST or DOM is created.
* **Extended JSON Expansion**: Automatically expands native BSON types (like ObjectIds and DateTimes) back into strictly compliant MongoDB Extended JSON string formats (e.g., `{"$date": {"$numberLong": "..."}}`).
* **Returns**: `0` on success, or non-zero on malformed BSON.

## Extended JSON Support Matrix

During streaming, the library automatically translates the following types back and forth between their string and binary representations:

| Data Type | JSON Representation (Extended) | BSON Native Type |
| --- | --- | --- |
| **ObjectId** | `{"$oid": "507f1f77bcf86cd799439011"}` | `ABSON_OBJECTID` (12 Bytes) |
| **DateTime** | `{"$date": {"$numberLong": "1600000000000"}}` | `ABSON_DATETIME` (64-bit int) |
| **Large Ints** | Dynamic based on value boundary | `ABSON_INT32` / `ABSON_INT64` |
