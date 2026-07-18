// SPDX-FileCopyrightText: 2026 Andy Curtis <contactandyc@gmail.com>
// SPDX-License-Identifier: Apache-2.0
//
// Maintainer: Andy Curtis <contactandyc@gmail.com>

// tests/test_ajson_bson.c
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "a-json-bson-library/ajson_bson.h"
#include "a-memory-library/aml_pool.h"
#include "a-memory-library/aml_buffer.h"

#include "the-macro-library/macro_test.h"

/* --- Round-Trip Helper Macro --- */
#define ASSERT_ROUNDTRIP(input, expected) do { \
    aml_pool_t *pool = aml_pool_init(1 << 12); \
    aml_buffer_t *bson_bh = aml_buffer_init(1024); \
    aml_buffer_t *json_bh = aml_buffer_init(1024); \
    \
    /* ajson_stream_to_bson is destructive to the input buffer, so we duplicate it */ \
    char *json_copy = (char *)aml_pool_udup(pool, input, strlen(input) + 1); \
    \
    /* 1. Stream JSON -> BSON */ \
    int rc1 = ajson_stream_to_bson(json_copy, json_copy + strlen(json_copy), bson_bh); \
    MACRO_ASSERT_EQ_INT(rc1, 0); \
    \
    /* 2. Stream BSON -> JSON */ \
    int rc2 = abson_stream_to_json(aml_buffer_data(bson_bh), aml_buffer_length(bson_bh), json_bh); \
    MACRO_ASSERT_EQ_INT(rc2, 0); \
    \
    /* 3. Verify exactly matching output */ \
    aml_buffer_appendc(json_bh, '\0'); \
    MACRO_ASSERT_STREQ((const char *)aml_buffer_data(json_bh), expected); \
    \
    aml_buffer_destroy(json_bh); \
    aml_buffer_destroy(bson_bh); \
    aml_pool_destroy(pool); \
} while(0)

/* ---------- 1) Primitives ---------- */

MACRO_TEST(bridge_primitives) {
    /* Test int32, double, string, bool, and null.
       Note: The BSON emitter outputs compact JSON (no spaces). */
    ASSERT_ROUNDTRIP("{\"s\":\"str\",\"i\":42,\"d\":3.14,\"b\":true,\"z\":null}",
                     "{\"s\":\"str\",\"i\":42,\"d\":3.14,\"b\":true,\"z\":null}");
}

MACRO_TEST(bridge_negative_numbers) {
    ASSERT_ROUNDTRIP("{\"n1\":-42,\"n2\":-3.14}",
                     "{\"n1\":-42,\"n2\":-3.14}");
}

MACRO_TEST(bridge_int64) {
    /* Values larger than INT32_MAX dynamically resolve to BSON Int64 */
    ASSERT_ROUNDTRIP("{\"large\":9999999999}",
                     "{\"large\":9999999999}");
}

/* ---------- 2) Nested Structures ---------- */

MACRO_TEST(bridge_arrays) {
    ASSERT_ROUNDTRIP("{\"arr\":[1,2,3],\"mixed\":[\"a\",true,null]}",
                     "{\"arr\":[1,2,3],\"mixed\":[\"a\",true,null]}");
}

MACRO_TEST(bridge_nested_objects) {
    ASSERT_ROUNDTRIP("{\"obj\":{\"nested\":{\"deep\":1}}}",
                     "{\"obj\":{\"nested\":{\"deep\":1}}}");
}

MACRO_TEST(bridge_empty_structures) {
    ASSERT_ROUNDTRIP("{\"a\":[],\"b\":{}}",
                     "{\"a\":[],\"b\":{}}");
}

/* ---------- 3) Whitespace Trimming ---------- */

MACRO_TEST(bridge_whitespace_removal) {
    /* Valid JSON with aggressive whitespace.
       The roundtrip should inherently compact it since BSON does not store spacing. */
    ASSERT_ROUNDTRIP("{ \n\t \"a\" :  1 \n}  ",
                     "{\"a\":1}");
}

/* ---------- 4) MongoDB Extended JSON v2 Squashing ---------- */

MACRO_TEST(bridge_extjson_objectid) {
    /* The pipeline will:
       1. Read `{"$oid": "..."}`
       2. Temporarily write a BSON document.
       3. Intercept it on object end and SQUASH it into a native ABSON_OBJECTID payload (12 bytes).
       4. Parse the 12 BSON bytes and seamlessly EXPAND it back into `{"$oid": "..."}`. */
    ASSERT_ROUNDTRIP("{\"_id\":{\"$oid\":\"507f1f77bcf86cd799439011\"}}",
                     "{\"_id\":{\"$oid\":\"507f1f77bcf86cd799439011\"}}");
}

MACRO_TEST(bridge_extjson_array_squash) {
    /* Proves that squashing works inside arrays too without disrupting the comma tracker */
    ASSERT_ROUNDTRIP("{\"docs\":[{\"$oid\":\"507f1f77bcf86cd799439011\"},{\"$oid\":\"507f1f77bcf86cd799439022\"}]}",
                     "{\"docs\":[{\"$oid\":\"507f1f77bcf86cd799439011\"},{\"$oid\":\"507f1f77bcf86cd799439022\"}]}");
}

MACRO_TEST(bridge_extjson_squash_abort) {
    /* If the $oid hex string is invalid/short, the squasher should abort and leave it
       as a standard document, which then roundtrips perfectly! */
    ASSERT_ROUNDTRIP("{\"_id\":{\"$oid\":\"invalid_hex\"}}",
                     "{\"_id\":{\"$oid\":\"invalid_hex\"}}");
}

/* ---------- 5) Failure Cases ---------- */

MACRO_TEST(bridge_truncated_json) {
    aml_pool_t *pool = aml_pool_init(1 << 12);
    aml_buffer_t *bson_bh = aml_buffer_init(1024);

    char json[] = "{\"a\": 1"; // Unclosed object

    int rc = ajson_stream_to_bson(json, json + strlen(json), bson_bh);
    MACRO_ASSERT_EQ_INT(rc, -1); // Should safely abort the stream

    aml_buffer_destroy(bson_bh);
    aml_pool_destroy(pool);
}

/* ---------- Register ---------- */

int main(void) {
    macro_test_case tests[64];
    size_t test_count = 0;

    MACRO_ADD(tests, bridge_primitives);
    MACRO_ADD(tests, bridge_negative_numbers);
    MACRO_ADD(tests, bridge_int64);

    MACRO_ADD(tests, bridge_arrays);
    MACRO_ADD(tests, bridge_nested_objects);
    MACRO_ADD(tests, bridge_empty_structures);

    MACRO_ADD(tests, bridge_whitespace_removal);

    MACRO_ADD(tests, bridge_extjson_objectid);
    MACRO_ADD(tests, bridge_extjson_array_squash);
    MACRO_ADD(tests, bridge_extjson_squash_abort);

    MACRO_ADD(tests, bridge_truncated_json);

    macro_run_all("ajson_bson", tests, test_count);
    return 0;
}
