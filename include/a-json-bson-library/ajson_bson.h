// SPDX-FileCopyrightText: 2026 Andy Curtis <contactandyc@gmail.com>
// SPDX-License-Identifier: Apache-2.0
//
// Maintainer: Andy Curtis <contactandyc@gmail.com>

#ifndef _ajson_bson_H
#define _ajson_bson_H

#include "a-memory-library/aml_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Stream JSON to BSON using SAX (O(1) memory, ultra-fast).
 * Handles MongoDB Extended JSON (squashing $oid, $date, $binary to native types).
 * NOTE: The input `json` buffer is mutated (destructive JSON parsing).
 *
 * @param json      Start of JSON string
 * @param json_ep   End of JSON string
 * @param out_bson  Buffer to write binary BSON into
 * @return 0 on success, non-zero on failure.
 */
int ajson_stream_to_bson(char *json, char *json_ep, aml_buffer_t *out_bson);

/**
 * Stream BSON to JSON using SAX (O(1) memory).
 * Expands native BSON types (ObjectId, DateTime) into MongoDB Extended JSON strings.
 *
 * @param bson      Binary BSON payload
 * @param length    Length of BSON payload
 * @param out_json  Buffer to write formatted JSON string into
 * @return 0 on success, non-zero on failure.
 */
int abson_stream_to_json(const void *bson, size_t length, aml_buffer_t *out_json);

#ifdef __cplusplus
}
#endif

#endif
