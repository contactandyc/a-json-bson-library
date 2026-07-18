// SPDX-FileCopyrightText: 2026 Andy Curtis <contactandyc@gmail.com>
// SPDX-License-Identifier: Apache-2.0
//
// Maintainer: Andy Curtis <contactandyc@gmail.com>

#include "a-json-bson-library/ajson_bson.h"
#include "a-json-sax-library/ajson_sax.h"
#include "a-bson-sax-library/abson_sax.h"
#include "a-json-sax-library/ajson_string_utils.h"

#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#define BRIDGE_MAX_DEPTH 512

/* =========================================================================
 * Internal Helpers: Hexadecimal & Base64
 * ========================================================================= */

static inline char nibble_to_hex(uint8_t n) { return n < 10 ? '0' + n : 'a' + (n - 10); }
static inline uint8_t hex_to_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return 0;
}
static void oid_to_hex(const uint8_t *oid, char *out) {
  for (int i = 0; i < 12; i++) { *out++ = nibble_to_hex(oid[i] >> 4); *out++ = nibble_to_hex(oid[i] & 0x0F); }
  *out = '\0';
}
static void hex_to_oid(const char *hex, uint8_t *oid) {
  for (int i = 0; i < 12; i++) { oid[i] = (hex_to_nibble(hex[0]) << 4) | hex_to_nibble(hex[1]); hex += 2; }
}

/* =========================================================================
 * JSON SAX -> BSON Emitter
 * ========================================================================= */

typedef struct {
  aml_buffer_t *bh;
  size_t type_offset[BRIDGE_MAX_DEPTH];
  size_t doc_start[BRIDGE_MAX_DEPTH];
  bool is_array[BRIDGE_MAX_DEPTH];
  int array_index[BRIDGE_MAX_DEPTH];
  int depth;
  const char *pending_key;
} json_to_bson_ctx_t;

static void write_prefix(json_to_bson_ctx_t *ctx, uint8_t bson_type) {
  if (ctx->depth == 0) return;
  ctx->type_offset[ctx->depth] = aml_buffer_length(ctx->bh);
  aml_buffer_appendc(ctx->bh, bson_type);

  if (ctx->is_array[ctx->depth - 1]) {
    char idx_str[16];
    snprintf(idx_str, sizeof(idx_str), "%d", ctx->array_index[ctx->depth - 1]++);
    aml_buffer_appends(ctx->bh, idx_str);
    aml_buffer_appendc(ctx->bh, '\0');
  } else if (ctx->pending_key) {
    aml_buffer_appends(ctx->bh, ctx->pending_key);
    aml_buffer_appendc(ctx->bh, '\0');
    ctx->pending_key = NULL;
  }
}

static bool try_squash_extjson(json_to_bson_ctx_t *ctx, size_t type_off, size_t doc_start) {
  uint8_t *base = (uint8_t *)aml_buffer_data(ctx->bh);
  uint8_t *doc = base + doc_start;
  int32_t doc_size;
  memcpy(&doc_size, doc, 4);
  if (doc_size < 12) return false;

  uint8_t first_type = doc[4];
  char *first_key = (char *)(doc + 5);
  size_t key_len = strlen(first_key);
  uint8_t *value = (uint8_t *)(first_key + key_len + 1);

  /* {"$oid": "..."} */
  if (first_type == 0x02 && strcmp(first_key, "$oid") == 0) {
    int32_t str_len; memcpy(&str_len, value, 4);
    if (str_len != 25) return false;

    uint8_t oid[12];
    hex_to_oid((char *)(value + 4), oid);

    size_t parent_key_len = doc_start - (type_off + 1);
    char parent_key[256];
    memcpy(parent_key, base + type_off + 1, parent_key_len);

    /* Safely "truncate" by shrinking the buffer back to type_off */
    size_t current_len = aml_buffer_length(ctx->bh);
    if (current_len > type_off) {
      aml_buffer_shrink_by(ctx->bh, current_len - type_off);
    }

    aml_buffer_appendc(ctx->bh, 0x07); // ABSON_OBJECTID
    aml_buffer_append(ctx->bh, parent_key, parent_key_len);
    aml_buffer_append(ctx->bh, oid, 12);
    return true;
  }
  return false;
}

static int j2b_on_key(void *ctx_raw, ajson_sax_t *sax, const char *key, size_t len) {
  (void)sax; (void)len;
  ((json_to_bson_ctx_t *)ctx_raw)->pending_key = key;
  return 0;
}
static int j2b_on_string(void *ctx_raw, ajson_sax_t *sax, const char *val, size_t len) {
  (void)sax;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  write_prefix(ctx, 0x02);
  int32_t blen = (int32_t)(len + 1);
  aml_buffer_append(ctx->bh, &blen, 4);
  aml_buffer_append(ctx->bh, val, len + 1);
  return 0;
}
static int j2b_on_number(void *ctx_raw, ajson_sax_t *sax, const char *val, size_t len) {
  (void)sax; (void)len;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  if (strchr(val, '.') || strchr(val, 'e') || strchr(val, 'E')) {
    double d; sscanf(val, "%lf", &d);
    write_prefix(ctx, 0x01);
    aml_buffer_append(ctx->bh, &d, 8);
  } else {
    int64_t i; sscanf(val, "%" PRId64, &i);
    if (i >= INT32_MIN && i <= INT32_MAX) {
      write_prefix(ctx, 0x10); int32_t i32 = (int32_t)i;
      aml_buffer_append(ctx->bh, &i32, 4);
    } else {
      write_prefix(ctx, 0x12);
      aml_buffer_append(ctx->bh, &i, 8);
    }
  }
  return 0;
}
static int j2b_on_bool(void *ctx_raw, ajson_sax_t *sax, bool val) {
  (void)sax;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  write_prefix(ctx, 0x08);
  aml_buffer_appendc(ctx->bh, val ? 1 : 0);
  return 0;
}
static int j2b_on_null(void *ctx_raw, ajson_sax_t *sax) {
  (void)sax;
  write_prefix((json_to_bson_ctx_t *)ctx_raw, 0x0A);
  return 0;
}
static int j2b_on_start_object(void *ctx_raw, ajson_sax_t *sax) {
  (void)sax;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  write_prefix(ctx, 0x03);
  if (ctx->depth >= BRIDGE_MAX_DEPTH) return -1;
  ctx->doc_start[ctx->depth] = aml_buffer_length(ctx->bh);
  ctx->is_array[ctx->depth] = false;
  ctx->depth++;
  int32_t dummy = 0;
  aml_buffer_append(ctx->bh, &dummy, 4);
  return 0;
}
static int j2b_on_start_array(void *ctx_raw, ajson_sax_t *sax) {
  (void)sax;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  write_prefix(ctx, 0x04);
  if (ctx->depth >= BRIDGE_MAX_DEPTH) return -1;
  ctx->doc_start[ctx->depth] = aml_buffer_length(ctx->bh);
  ctx->is_array[ctx->depth] = true;
  ctx->array_index[ctx->depth] = 0;
  ctx->depth++;
  int32_t dummy = 0;
  aml_buffer_append(ctx->bh, &dummy, 4);
  return 0;
}
static int j2b_on_end_object(void *ctx_raw, ajson_sax_t *sax) {
  (void)sax;
  json_to_bson_ctx_t *ctx = (json_to_bson_ctx_t *)ctx_raw;
  aml_buffer_appendc(ctx->bh, '\0');
  ctx->depth--;
  size_t doc_start = ctx->doc_start[ctx->depth];
  int32_t total_size = (int32_t)(aml_buffer_length(ctx->bh) - doc_start);
  memcpy((uint8_t *)aml_buffer_data(ctx->bh) + doc_start, &total_size, 4);

  if (ctx->depth > 0 && !ctx->is_array[ctx->depth]) {
    try_squash_extjson(ctx, ctx->type_offset[ctx->depth], doc_start);
  }
  return 0;
}
static int j2b_on_end_array(void *ctx_raw, ajson_sax_t *sax) {
  return j2b_on_end_object(ctx_raw, sax);
}

int ajson_stream_to_bson(char *json, char *json_ep, aml_buffer_t *out_bson) {
  json_to_bson_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.bh = out_bson;

  ajson_sax_cb_t cbs = {
    .on_key = j2b_on_key, .on_string = j2b_on_string, .on_number = j2b_on_number,
    .on_bool = j2b_on_bool, .on_null = j2b_on_null, .on_start_object = j2b_on_start_object,
    .on_end_object = j2b_on_end_object, .on_start_array = j2b_on_start_array,
    .on_end_array = j2b_on_end_array
  };
  return ajson_sax_parse_destructive(json, json_ep, &cbs, NULL, &ctx, NULL);
}

/* =========================================================================
 * BSON SAX -> JSON Emitter
 * ========================================================================= */

typedef struct {
  aml_buffer_t *bh;
  bool needs_comma[BRIDGE_MAX_DEPTH];
  int depth;
} bson_to_json_ctx_t;

static void write_json_comma(bson_to_json_ctx_t *ctx) {
  if (ctx->depth > 0 && ctx->needs_comma[ctx->depth - 1]) {
    aml_buffer_appendc(ctx->bh, ',');
  }
  if (ctx->depth > 0) ctx->needs_comma[ctx->depth - 1] = true;
}

static int b2j_on_key(void *ctx_raw, const char *key, size_t len) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  aml_buffer_appendc(ctx->bh, '"');
  aml_buffer_append(ctx->bh, key, len);
  aml_buffer_appends(ctx->bh, "\":");
  ctx->needs_comma[ctx->depth - 1] = false;
  return 0;
}
static int b2j_on_string(void *ctx_raw, const char *val, size_t len) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  if (!ctx->needs_comma[ctx->depth - 1] || ctx->depth == 0) write_json_comma(ctx);
  aml_buffer_appendc(ctx->bh, '"');
  aml_buffer_append(ctx->bh, val, len);
  aml_buffer_appendc(ctx->bh, '"');
  return 0;
}
static int b2j_on_int32(void *ctx_raw, int32_t val) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  char buf[32]; snprintf(buf, sizeof(buf), "%d", val);
  aml_buffer_appends(ctx->bh, buf);
  return 0;
}
static int b2j_on_int64(void *ctx_raw, int64_t val) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  char buf[32]; snprintf(buf, sizeof(buf), "%" PRId64, val);
  aml_buffer_appends(ctx->bh, buf);
  return 0;
}
static int b2j_on_double(void *ctx_raw, double val) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  char buf[32]; snprintf(buf, sizeof(buf), "%g", val);
  aml_buffer_appends(ctx->bh, buf);
  return 0;
}
static int b2j_on_bool(void *ctx_raw, bool val) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  aml_buffer_appends(ctx->bh, val ? "true" : "false");
  return 0;
}
static int b2j_on_null(void *ctx_raw) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  aml_buffer_appends(ctx->bh, "null");
  return 0;
}
static int b2j_on_start_document(void *ctx_raw) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  aml_buffer_appendc(ctx->bh, '{');
  if (ctx->depth < BRIDGE_MAX_DEPTH) ctx->needs_comma[ctx->depth++] = false;
  return 0;
}
static int b2j_on_end_document(void *ctx_raw) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  aml_buffer_appendc(ctx->bh, '}');
  ctx->depth--;
  if (ctx->depth > 0) ctx->needs_comma[ctx->depth - 1] = true;
  return 0;
}
static int b2j_on_start_array(void *ctx_raw) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  aml_buffer_appendc(ctx->bh, '[');
  if (ctx->depth < BRIDGE_MAX_DEPTH) ctx->needs_comma[ctx->depth++] = false;
  return 0;
}
static int b2j_on_end_array(void *ctx_raw) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  aml_buffer_appendc(ctx->bh, ']');
  ctx->depth--;
  if (ctx->depth > 0) ctx->needs_comma[ctx->depth - 1] = true;
  return 0;
}
static int b2j_on_objectid(void *ctx_raw, const uint8_t *oid) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  char hex[25]; oid_to_hex(oid, hex);
  aml_buffer_appends(ctx->bh, "{\"$oid\":\"");
  aml_buffer_appends(ctx->bh, hex);
  aml_buffer_appends(ctx->bh, "\"}");
  return 0;
}
static int b2j_on_datetime(void *ctx_raw, int64_t ms) {
  bson_to_json_ctx_t *ctx = (bson_to_json_ctx_t *)ctx_raw;
  write_json_comma(ctx);
  char buf[64]; snprintf(buf, sizeof(buf), "{\"$date\":{\"$numberLong\":\"%" PRId64 "\"}}", ms);
  aml_buffer_appends(ctx->bh, buf);
  return 0;
}

int abson_stream_to_json(const void *bson, size_t length, aml_buffer_t *out_json) {
  bson_to_json_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.bh = out_json;

  abson_sax_cb_t cbs = {
    .on_key = b2j_on_key, .on_string = b2j_on_string, .on_int32 = b2j_on_int32,
    .on_int64 = b2j_on_int64, .on_double = b2j_on_double, .on_bool = b2j_on_bool,
    .on_null = b2j_on_null, .on_start_document = b2j_on_start_document,
    .on_end_document = b2j_on_end_document, .on_start_array = b2j_on_start_array,
    .on_end_array = b2j_on_end_array, .on_objectid = b2j_on_objectid,
    .on_datetime = b2j_on_datetime
  };
  return abson_sax_parse(bson, length, &cbs, &ctx);
}
