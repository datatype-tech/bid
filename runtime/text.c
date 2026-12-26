#include "runtime.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Every Bid str is valid UTF-8. Only byte_at, bytes and hex expose its encoding. */
static bool continuation(char byte) {
    return ((unsigned char)byte & 0xc0) == 0x80;
}

static const char *next_point(const char *text) {
    do text++; while (continuation(*text));
    return text;
}

static int32_t decode_point(const char *text) {
    unsigned char first = (unsigned char)*text++;
    if (first < 0x80) return first;
    int32_t point = first & (first < 0xe0 ? 31 : first < 0xf0 ? 15 : 7);
    while (continuation(*text)) point = (point << 6) | (*text++ & 63);
    return point;
}

static char *encode_point(char *out, int32_t point) {
    if (point < 0x80) {
        *out++ = (char)point;
    } else {
        unsigned shift = point < 0x800 ? 6 : point < 0x10000 ? 12 : 18;
        unsigned tag = shift == 6 ? 0xc0 : shift == 12 ? 0xe0 : 0xf0;
        *out++ = (char)(tag | (point >> shift));
        while (shift) {
            shift -= 6;
            *out++ = (char)(0x80 | ((point >> shift) & 63));
        }
    }
    return out;
}

/* The caller checks the scalar and provides a five-byte stack buffer for
   each argument. Formatting never changes the last library error. */
const char *bid_char_text(int32_t point, char *buffer) {
    if (!point) return "\\0";
    *encode_point(buffer, point) = 0;
    return buffer;
}

static int32_t checked_length(size_t length) {
    if (length <= INT32_MAX) return (int32_t)length;
    bid_fail("string length exceeds num range");
    return -1;
}

int32_t bid_string_length(const char *text) {
    size_t n = 0;
    for (; *text; text = next_point(text)) n++;
    return checked_length(n);
}

int32_t bid_string_bytes(const char *text) {
    bid_clear_error();
    return checked_length(strlen(text));
}

int32_t bid_string_byte_at(const char *text, int64_t index) {
    bid_clear_error();
    if (index < 0 || (uint64_t)index >= strlen(text)) {
        bid_fail("string byte index out of bounds");
        return -1;
    }
    return (unsigned char)text[index];
}

static const char *point_at(const char *text, int64_t index, bool allow_end) {
    while (*text && index > 0) {
        text = next_point(text);
        index--;
    }
    if (index || (!allow_end && !*text)) {
        bid_fail("string index out of bounds");
        return NULL;
    }
    return text;
}

const char *bid_string_slice(const char *text, int64_t start, int64_t end) {
    bid_clear_error();
    if (end < start) {
        bid_fail("slice end precedes start");
        return "";
    }
    const char *first = point_at(text, start, true);
    const char *last = first ? point_at(first, end - start, true) : NULL;
    if (!last) return "";
    return bid_copy(first, (size_t)(last - first));
}

const char *bid_string_at(const char *text, int64_t index) {
    bid_clear_error();
    const char *p = point_at(text, index, false);
    return p ? bid_copy(p, (size_t)(next_point(p) - p)) : "";
}

int32_t bid_string_codepoint(const char *text, int64_t index) {
    bid_clear_error();
    const char *p = point_at(text, index, false);
    return p ? decode_point(p) : -1;
}

const char *bid_string_from_codepoint(int64_t point) {
    bid_clear_error();
    if (point <= 0 || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) {
        bid_fail("expected a nonzero Unicode scalar value");
        return "";
    }
    char bytes[4];
    char *end = encode_point(bytes, (int32_t)point);
    return bid_copy(bytes, (size_t)(end - bytes));
}

static const char hex_digits[] = "0123456789abcdef";

static int hex_value(char byte) {
    if ('0' <= byte && byte <= '9') return byte - '0';
    if ('a' <= byte && byte <= 'f') return byte - 'a' + 10;
    if ('A' <= byte && byte <= 'F') return byte - 'A' + 10;
    return -1;
}

const char *bid_string_hex(const char *text) {
    bid_clear_error();
    size_t size = strlen(text);
    if (size > INT32_MAX / 2) {
        bid_fail("hex output too long");
        return "";
    }
    char *out = bid_alloc(2 * size + 1);
    for (size_t i = 0; i < size; i++) {
        unsigned char byte = (unsigned char)text[i];
        out[i * 2] = hex_digits[byte >> 4];
        out[i * 2 + 1] = hex_digits[byte & 15];
    }
    return out;
}

const char *bid_string_from_hex(const char *hex) {
    bid_clear_error();
    size_t size = strlen(hex);
    if (size % 2 || size / 2 > INT32_MAX) {
        bid_fail("expected an even number of hex digits within string size limits");
        return "";
    }
    char *out = bid_alloc(size / 2 + 1);
    for (size_t i = 0; i < size; i += 2) {
        int hi = hex_value(hex[i]);
        int lo = hex_value(hex[i + 1]);
        if (hi < 0 || lo < 0 || (!hi && !lo)) {
            bid_fail("expected a nonzero hex byte at offset %zu", i);
            return "";
        }
        out[i / 2] = (char)((hi << 4) | lo);
    }
    if (!bid_utf8(out)) {
        bid_fail("hex bytes are not valid UTF-8");
        return "";
    }
    return out;
}

int32_t bid_string_find(const char *text, const char *search) {
    bid_clear_error();
    const char *match = strstr(text, search);
    if (!match) return -1;
    size_t n = 0;
    for (; text < match; text = next_point(text)) n++;
    return checked_length(n);
}

int32_t bid_string_contains(const char *text, const char *search) {
    return strstr(text, search) != NULL;
}

int32_t bid_string_starts_with(const char *text, const char *prefix) {
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

int32_t bid_string_ends_with(const char *text, const char *suffix) {
    size_t n = strlen(text), m = strlen(suffix);
    return m <= n && !memcmp(text + (n - m), suffix, m);
}

const char *bid_string_concat(const char *text, const char *suffix) {
    bid_clear_error();
    size_t n = strlen(text), m = strlen(suffix);
    if (m > INT32_MAX || n > INT32_MAX - m) {
        bid_fail("concatenated string too long");
        return "";
    }
    char *out = bid_alloc(n + m + 1);
    memcpy(out, text, n);
    memcpy(out + n, suffix, m);
    return out;
}

const char *bid_string_replace(const char *text, const char *from, const char *to) {
    bid_clear_error();
    if (!*from) {
        bid_fail("replace requires a nonempty search string");
        return "";
    }
    size_t before = strlen(from), after = strlen(to);
    size_t n = strlen(text), count = 0;
    for (const char *p = text; (p = strstr(p, from)); p += before) count++;
    if (!count) return text;
    size_t retained = n - count * before;
    if (retained > INT32_MAX || after > (INT32_MAX - retained) / count) {
        bid_fail("replacement string too long");
        return "";
    }
    char *out = bid_alloc(retained + count * after + 1);
    char *p = out;
    const char *match;
    while ((match = strstr(text, from))) {
        size_t span = (size_t)(match - text);
        memcpy(p, text, span);
        memcpy(p + span, to, after);
        p += span + after;
        text = match + before;
    }
    strcpy(p, text);
    return out;
}

const char *bid_string_repeat(const char *text, int64_t count) {
    bid_clear_error();
    size_t n = strlen(text);
    if (count < 0 || (count && n > (size_t)(INT32_MAX / count))) {
        bid_fail("invalid string repeat count or result too long");
        return "";
    }
    if (!n || !count) return "";
    char *out = bid_alloc(n * count + 1);
    for (int32_t i = 0; i < count; i++) memcpy(out + i * n, text, n);
    return out;
}

static bool unicode_space(int32_t point) {
    return (point >= 9 && point <= 13) || point == 32 || point == 0x85 ||
           point == 0xa0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200a) ||
           point == 0x2028 || point == 0x2029 || point == 0x202f ||
           point == 0x205f || point == 0x3000;
}

const char *bid_string_trim(const char *text) {
    while (*text && unicode_space(decode_point(text))) text = next_point(text);
    const char *end = text;
    for (const char *p = text; *p; p = next_point(p)) {
        if (!unicode_space(decode_point(p))) end = next_point(p);
    }
    return bid_copy(text, (size_t)(end - text));
}

static const char *ascii_case(const char *text, char base, char target) {
    char *out = bid_copy(text, strlen(text));
    for (char *p = out; *p; p++) {
        if (*p >= base && *p < base + 26) *p = (char)(*p - base + target);
    }
    return out;
}

const char *bid_string_upper(const char *text) {
    return ascii_case(text, 'a', 'A');
}

const char *bid_string_lower(const char *text) {
    return ascii_case(text, 'A', 'a');
}

/* JSON strings may contain escaped zeroes. Keep their decoded lengths explicit,
   and retain original number tokens so a round trip never rounds a number. */
typedef struct {
    const char *data;
    size_t size;
} JsonText;

typedef enum {
    JSON_NULL, JSON_BOOLEAN, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT
} JsonKind;

typedef struct Json Json;
typedef struct JsonItem {
    JsonText key;
    Json *value;
    struct JsonItem *next;
} JsonItem;

struct Json {
    JsonKind kind;
    JsonText text;
    JsonItem *first, *last;
    int32_t count;
    unsigned depth;
    size_t encoded;
};

enum { JSON_MAX_DEPTH = 128 };

static JsonText json_text(const char *text) {
    return (JsonText){text, strlen(text)};
}

static bool key_matches(JsonText key, JsonText search) {
    return key.size == search.size && !memcmp(key.data, search.data, key.size);
}

static size_t quote_size(JsonText text) {
    size_t size = 2;
    for (size_t i = 0; i < text.size; i++) {
        unsigned char c = (unsigned char)text.data[i];
        size += c < 32 ? 6 : c == '\\' || c == '"' ? 2 : 1;
        if (size > INT32_MAX) break;
    }
    return size;
}

static char *write_quote(char *out, JsonText text) {
    *out++ = '"';
    for (size_t i = 0; i < text.size; i++) {
        unsigned char c = (unsigned char)text.data[i];
        if (c < 32) {
            memcpy(out, "\\u00", 4);
            out += 4;
            *out++ = hex_digits[c >> 4];
            *out++ = hex_digits[c & 15];
        } else {
            if (c == '\\' || c == '"') *out++ = '\\';
            *out++ = (char)c;
        }
    }
    *out++ = '"';
    return out;
}

static Json *json_node(JsonKind kind, JsonText text) {
    Json *node = bid_alloc(sizeof(*node));
    node->kind = kind;
    node->text = text;
    if (kind == JSON_ARRAY || kind == JSON_OBJECT) {
        node->encoded = 2;
        node->depth = 1;
    } else {
        node->encoded = kind == JSON_STRING ? quote_size(text) : text.size;
    }
    if (node->encoded > INT32_MAX) {
        bid_fail("JSON output too long");
        return NULL;
    }
    return node;
}

/* Cache depth and byte length once per edge. Immutable trees can share children
   many times, so do not recursively traverse a value just to check its size. */
static bool json_insert(Json *parent, JsonText key, Json *value) {
    uint64_t length = (uint64_t)parent->encoded + value->encoded + (parent->count != 0);
    if (parent->kind == JSON_OBJECT) length += quote_size(key) + 1;
    if (length > INT32_MAX || value->depth >= JSON_MAX_DEPTH) {
        bid_fail("JSON size or depth limit exceeded");
        return false;
    }
    JsonItem *item = bid_alloc(sizeof(*item));
    item->key = key;
    item->value = value;
    if (parent->last) parent->last->next = item;
    else parent->first = item;
    parent->last = item;
    parent->encoded = (size_t)length;
    if (parent->depth <= value->depth) parent->depth = value->depth + 1;
    parent->count++;
    return true;
}

typedef struct {
    const char *start;
    const char *p;
    char *decoded;
} JsonParser;

static _Thread_local int32_t parse_offset = -1;
static _Thread_local bool offset_in_use;

static void reset_offset(void *unused) {
    (void)unused;
    parse_offset = -1;
    offset_in_use = false;
}

static Json *json_error(JsonParser *parser, const char *message) {
    if (!offset_in_use) {
        bid_cleanup(reset_offset, NULL);
        offset_in_use = true;
    }
    parse_offset = (int32_t)(parser->p - parser->start);
    bid_fail("JSON at byte %" PRId32 ": %s", parse_offset, message);
    return NULL;
}

static void skip_blanks(JsonParser *parser) {
    parser->p += strspn(parser->p, " \n\r\t");
}

static int32_t read_hex4(JsonParser *parser) {
    int32_t value = 0;
    for (int i = 0; i < 4; i++) {
        int digit = hex_value(*parser->p);
        if (digit < 0) return -1;
        value = value * 16 + digit;
        parser->p++;
    }
    return value;
}

static bool read_string(JsonParser *parser, JsonText *text) {
    if (*parser->p != '"') return false;
    parser->p++;
    char *begin = parser->decoded;
    while (*parser->p != '"') {
        if ((unsigned char)*parser->p < 32) return false;
        if (*parser->p != '\\') {
            *parser->decoded++ = *parser->p++;
            continue;
        }
        parser->p++;
        if (*parser->p == 'u') {
            parser->p++;
            int32_t point = read_hex4(parser);
            if (point < 0 || (point >= 0xdc00 && point <= 0xdfff)) return false;
            if (point >= 0xd800 && point < 0xdc00) {
                if (strncmp(parser->p, "\\u", 2)) return false;
                parser->p += 2;
                int32_t low = read_hex4(parser);
                if (low < 0xdc00 || low > 0xdfff) return false;
                point = 0x10000 + (point - 0xd800) * 1024 + low - 0xdc00;
            }
            parser->decoded = encode_point(parser->decoded, point);
        } else {
            const char *escapes = "\"\\/bfnrt";
            const char *found = strchr(escapes, *parser->p);
            if (!found || !*found) return false;
            *parser->decoded++ = "\"\\/\b\f\n\r\t"[found - escapes];
            parser->p++;
        }
    }
    *text = (JsonText){begin, (size_t)(parser->decoded - begin)};
    *parser->decoded++ = 0;
    parser->p++;
    return true;
}

static bool read_digits(JsonParser *parser) {
    size_t n = strspn(parser->p, "0123456789");
    parser->p += n;
    return n != 0;
}

static Json *read_number(JsonParser *parser) {
    const char *begin = parser->p;
    if (*parser->p == '-') parser->p++;
    if (*parser->p == '0') parser->p++;
    else if (!read_digits(parser)) return json_error(parser, "expected integer part");
    if (*parser->p == '.') {
        parser->p++;
        if (!read_digits(parser)) return json_error(parser, "expected fractional digits");
    }
    if (*parser->p == 'e' || *parser->p == 'E') {
        parser->p++;
        if (*parser->p == '+' || *parser->p == '-') parser->p++;
        if (!read_digits(parser)) return json_error(parser, "expected exponent digits");
    }
    return json_node(JSON_NUMBER, (JsonText){begin, (size_t)(parser->p - begin)});
}

static Json *read_json(JsonParser *parser, unsigned depth) {
    skip_blanks(parser);
    char c = *parser->p;
    JsonText text = {0};
    if (c == '"') {
        if (!read_string(parser, &text)) return json_error(parser, "invalid string or escape");
        Json *value = json_node(JSON_STRING, text);
        return value ? value : json_error(parser, "string too long");
    }
    if (c == '-' || ('0' <= c && c <= '9')) return read_number(parser);
    if (c != '[' && c != '{') {
        const char *literal = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : NULL;
        if (!literal) return json_error(parser, "expected a JSON value");
        for (const char *p = literal; *p; ++p) {
            if (*p != *parser->p) return json_error(parser, "invalid literal");
            parser->p++;
        }
        return json_node(c == 'n' ? JSON_NULL : JSON_BOOLEAN, json_text(literal));
    }
    if (depth >= JSON_MAX_DEPTH) return json_error(parser, "nesting limit exceeded");
    bool object = c == '{';
    char close = object ? '}' : ']';
    Json *node = json_node(object ? JSON_OBJECT : JSON_ARRAY, text);
    parser->p++;
    skip_blanks(parser);
    if (*parser->p != close) {
        for (;;) {
            if (object) {
                if (!read_string(parser, &text)) return json_error(parser, "expected object key");
                skip_blanks(parser);
                if (*parser->p != ':') return json_error(parser, "expected ':'");
                parser->p++;
            }
            Json *value = read_json(parser, depth + 1);
            if (!value) return NULL;
            if (!json_insert(node, text, value)) return json_error(parser, "JSON size limit exceeded");
            skip_blanks(parser);
            if (*parser->p == close) break;
            if (*parser->p != ',') return json_error(parser, "expected comma or closing delimiter");
            parser->p++;
            skip_blanks(parser);
        }
    }
    parser->p++;
    return node;
}

void *bid_json_parse(const char *text) {
    bid_clear_error();
    size_t n = strlen(text);
    JsonParser parser = {.start = text, .p = text};
    if (n > INT32_MAX) return json_error(&parser, "input too long");
    /* A decoded string including its terminator fits inside its two quotes. */
    parser.decoded = bid_alloc(n + 1);
    Json *value = read_json(&parser, 0);
    if (!value) return NULL;
    skip_blanks(&parser);
    if (*parser.p) return json_error(&parser, "unexpected trailing text");
    parse_offset = -1;
    return value;
}

int32_t bid_json_error_offset(void) {
    return parse_offset;
}

static char *write_json(char *out, const Json *node) {
    if (node->kind == JSON_STRING) return write_quote(out, node->text);
    if (node->kind != JSON_OBJECT && node->kind != JSON_ARRAY) {
        memcpy(out, node->text.data, node->text.size);
        return out + node->text.size;
    }
    bool object = node->kind == JSON_OBJECT;
    *out++ = object ? '{' : '[';
    for (JsonItem *item = node->first; item; item = item->next) {
        if (item != node->first) *out++ = ',';
        if (object) {
            out = write_quote(out, item->key);
            *out++ = ':';
        }
        out = write_json(out, item->value);
    }
    *out++ = object ? '}' : ']';
    return out;
}

static bool valid_json(Json *node) {
    bid_clear_error();
    if (node) return true;
    bid_fail("invalid JSON handle");
    return false;
}

static const char *json_types[] = {"null", "boolean", "number", "string", "array", "object"};

static bool require_kind(Json *node, JsonKind kind) {
    if (!valid_json(node)) return false;
    if (node->kind == kind) return true;
    bid_fail("expected JSON %s, got %s", json_types[kind], json_types[node->kind]);
    return false;
}

const char *bid_json_encode(void *handle) {
    Json *node = handle;
    if (!valid_json(node)) return "";
    char *out = bid_alloc(node->encoded + 1);
    write_json(out, node);
    return out;
}

const char *bid_json_quote(const char *text) {
    bid_clear_error();
    Json *node = json_node(JSON_STRING, json_text(text));
    return node ? bid_json_encode(node) : "";
}

const char *bid_json_kind(void *handle) {
    Json *node = handle;
    return valid_json(node) ? json_types[node->kind] : "";
}

int32_t bid_json_length(void *handle) {
    Json *node = handle;
    if (!valid_json(node)) return -1;
    if (node->kind == JSON_OBJECT || node->kind == JSON_ARRAY) return node->count;
    bid_fail("expected JSON object or array");
    return -1;
}

void *bid_json_get(void *handle, const char *name) {
    Json *node = handle;
    if (!require_kind(node, JSON_OBJECT)) return NULL;
    JsonText search = json_text(name);
    Json *result = NULL;
    for (JsonItem *item = node->first; item; item = item->next) {
        if (key_matches(item->key, search)) result = item->value;
    }
    if (!result) bid_fail("JSON key not found");
    return result;
}

static JsonItem *indexed_item(Json *node, int64_t index) {
    int32_t length = bid_json_length(node);
    if (length < 0) return NULL;
    if (index < 0 || index >= length) {
        bid_fail("JSON index out of bounds");
        return NULL;
    }
    JsonItem *item = node->first;
    for (int32_t i = 0; i < index; i++) item = item->next;
    return item;
}

void *bid_json_at(void *handle, int64_t index) {
    JsonItem *item = indexed_item(handle, index);
    return item ? item->value : NULL;
}

static const char *to_bid_string(JsonText text) {
    if (memchr(text.data, 0, text.size)) {
        bid_fail("Bid strings cannot contain NUL");
        return "";
    }
    return text.data;
}

const char *bid_json_key(void *handle, int64_t index) {
    if (!require_kind(handle, JSON_OBJECT)) return "";
    JsonItem *item = indexed_item(handle, index);
    return item ? to_bid_string(item->key) : "";
}

const char *bid_json_string(void *handle) {
    Json *node = handle;
    return require_kind(node, JSON_STRING) ? to_bid_string(node->text) : "";
}

double bid_json_number(void *handle) {
    Json *node = handle;
    if (!require_kind(node, JSON_NUMBER)) return 0;
    errno = 0;
    double value = strtod(node->text.data, NULL);
    if (!isfinite(value) || (errno == ERANGE && !value)) {
        bid_fail("JSON number outside double range");
        return 0;
    }
    return value;
}

static int64_t json_integer(Json *node, int64_t minimum, int64_t maximum) {
    if (!require_kind(node, JSON_NUMBER)) return 0;
    char *end;
    errno = 0;
    intmax_t value = strtoimax(node->text.data, &end, 10);
    if (errno || value < minimum || value > maximum ||
        end != node->text.data + node->text.size) {
        bid_fail("expected JSON integer in num range");
        return 0;
    }
    return (int64_t)value;
}

int32_t bid_json_integer(void *handle) {
    return (int32_t)json_integer(handle, INT32_MIN, INT32_MAX);
}

int64_t bid_json_integer64(void *handle) {
    return json_integer(handle, INT64_MIN, INT64_MAX);
}

int32_t bid_json_boolean(void *handle) {
    Json *node = handle;
    return require_kind(node, JSON_BOOLEAN) && *node->text.data == 't';
}

void *bid_json_from_string(const char *text) {
    bid_clear_error();
    return json_node(JSON_STRING, json_text(text));
}

void *bid_json_from_number(double value) {
    bid_clear_error();
    if (!isfinite(value)) {
        bid_fail("JSON numbers must be finite");
        return NULL;
    }
    char *text = bid_alloc(32);
    snprintf(text, 32, "%.17g", value);
    return json_node(JSON_NUMBER, json_text(text));
}

void *bid_json_from_integer(int64_t value) {
    bid_clear_error();
    char *text = bid_alloc(24);
    snprintf(text, 24, "%" PRId64, value);
    return json_node(JSON_NUMBER, json_text(text));
}

void *bid_json_from_bool(int32_t value) {
    bid_clear_error();
    return json_node(JSON_BOOLEAN, json_text(value ? "true" : "false"));
}

void *bid_json_null(void) {
    bid_clear_error();
    return json_node(JSON_NULL, json_text("null"));
}

void *bid_json_array(void) {
    bid_clear_error();
    return json_node(JSON_ARRAY, (JsonText){0});
}

void *bid_json_object(void) {
    bid_clear_error();
    return json_node(JSON_OBJECT, (JsonText){0});
}

static Json *with_item(Json *node, JsonText key, Json *value) {
    if (!require_kind(node, key.data ? JSON_OBJECT : JSON_ARRAY) || !valid_json(value)) return NULL;
    Json *result = json_node(node->kind, (JsonText){0});
    for (JsonItem *item = node->first; item; item = item->next) {
        if (key.data && key_matches(item->key, key)) continue;
        if (!json_insert(result, item->key, item->value)) return NULL;
    }
    return json_insert(result, key, value) ? result : NULL;
}

void *bid_json_append(void *array, void *value) {
    return with_item(array, (JsonText){0}, value);
}

void *bid_json_put(void *object, const char *name, void *value) {
    return with_item(object, json_text(name), value);
}
