#include "source.h"

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct ArenaBlock {
    ArenaBlock *next;
    size_t used;
    size_t capacity;
    max_align_t data[];
};

void *allocate(Source *source, size_t size) {
    size_t unit = sizeof(max_align_t);
    size_t count = size ? (size - 1) / unit + 1 : 1;
    Compilation *compilation = source->compilation;
    ArenaBlock *block = compilation->blocks;
    if (!block || block->capacity - block->used < count) {
        size_t capacity = count < 512 ? 512 : count;
        block = capacity <= (SIZE_MAX - sizeof(*block)) / unit
                    ? calloc(1, sizeof(*block) + capacity * unit) : NULL;
        if (!block) {
            fputs("bid: out of memory\n", stderr);
            exit(EXIT_FAILURE);
        }
        block->next = compilation->blocks;
        block->capacity = capacity;
        compilation->blocks = block;
    }
    void *result = block->data + block->used;
    block->used += count;
    return result;
}

char *copy_text(Source *source, const char *start, size_t size) {
    char *text = allocate(source, size + 1);
    memcpy(text, start, size);
    return text;
}

char *join(Source *source, const char *left, const char *right) {
    size_t length = strlen(left);
    char *text = allocate(source, length + strlen(right) + 1);
    memcpy(text, left, length);
    strcpy(text + length, right);
    return text;
}

const char *read_source(Source *source, bool use_stdin) {
    FILE *stream = use_stdin ? stdin : fopen(source->path, "rb");
    if (!stream) {
        return strerror(errno);
    }
    const char *failure = NULL;
    size_t capacity = 4096, used = 0;
    char *text = malloc(capacity);
    if (!text) goto failed;
    for (;;) {
        size_t n = fread(text + used, 1, capacity - used - 1, stream);
        if (!n) break;
        if (memchr(text + used, 0, n)) {
            failure = "NUL byte in source";
            goto cleanup;
        }
        used += n;
        if (used == capacity - 1) {
            if (capacity > SIZE_MAX / 2) {
                errno = EFBIG;
                goto failed;
            }
            capacity *= 2;
            char *next = realloc(text, capacity);
            if (!next) goto failed;
            text = next;
        }
    }
    if (ferror(stream)) goto failed;
    size_t bom = used >= 3 && !memcmp(text, "\xef\xbb\xbf", 3) ? 3 : 0;
    source->text = copy_text(source, text + bom, used - bom);
    goto cleanup;

failed:
    failure = strerror(errno);
cleanup:
    if (!use_stdin) fclose(stream);
    free(text);
    return failure;
}

void free_arena(Compilation *compilation) {
    while (compilation->blocks) {
        ArenaBlock *next = compilation->blocks->next;
        free(compilation->blocks);
        compilation->blocks = next;
    }
}

/* Validate once per source, independently of the terminal locale. length()
   can then count leading bytes without decoding strings again at runtime. */
void validate_encoding(Source *source) {
    const unsigned char *p = (const unsigned char *)source->text;
    while (*p) {
        const unsigned char *at = p;
        unsigned char first = *p++;
        if (first < 0x80) continue;
        unsigned rest = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        bool valid = first >= 0xc2 && first <= 0xf4 &&
                     !(first == 0xe0 && *p < 0xa0) && !(first == 0xed && *p >= 0xa0) &&
                     !(first == 0xf0 && *p < 0x90) && !(first == 0xf4 && *p >= 0x90);
        for (unsigned i = 0; valid && i < rest; ++i) {
            valid = (*p++ & 0xc0) == 0x80;
        }
        if (!valid) {
            size_t length = (size_t)((const char *)at - source->text);
            Source prefix = *source;
            prefix.text = copy_text(source, source->text, length);
            error_at(&prefix, prefix.text + length, "invalid UTF-8 in source");
        }
    }
}

_Noreturn void error_at(Source *source, const char *at, const char *format, ...) {
    const char *line = source->text;
    size_t number = 1;
    for (const char *p = line; p < at; ++p) {
        if (*p == '\n') {
            line = p + 1;
            number++;
        }
    }
    fprintf(stderr, "%s:%zu:%td: error: ", source->path, number, at - line + 1);
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    /* Keep byte offsets for editors, but align the caret to terminal cells. */
    const char *start = at - line > 96 ? at - 96 : line;
    while (start < at && ((unsigned char)*start & 0xc0) == 0x80) start++;
    const char *end = at + strcspn(at, "\r\n");
    bool clipped = end - at > 96;
    if (clipped) {
        end = at + 96;
        while (end > at && ((unsigned char)*end & 0xc0) == 0x80) end--;
    }
    fputs(start == line ? "\n  | " : "\n  | ...", stderr);
    fwrite(start, 1, (size_t)(end - start), stderr);
    if (clipped) fputs("...", stderr);
    fputs(start == line ? "\n  | " : "\n  |    ", stderr);
    mbstate_t state = {0};
    for (const char *p = start; p < at;) {
        wchar_t ch;
        size_t n = mbrtowc(&ch, p, (size_t)(at - p), &state);
        if (n == (size_t)-1 || n == (size_t)-2 || !n) {
            state = (mbstate_t){0};
            n = 1;
            ch = L'?';
        }
        int width = wcwidth(ch);
        if (ch == L'\t') fputc('\t', stderr);
        else for (int i = 0; i < width; i++) fputc(' ', stderr);
        p += n;
    }
    fputs("^\n", stderr);
    for (Source *file = source; file->importer; file = file->importer) {
        const char *start = file->importer->text;
        size_t importer_line = 1;
        for (const char *p = start; p < file->import_at; p++) {
            if (*p == '\n') {
                start = p + 1;
                importer_line++;
            }
        }
        fprintf(stderr, "%s:%zu:%td: note: imported '%s' here\n",
                file->importer->path, importer_line, file->import_at - start + 1, file->path);
    }
    longjmp(source->compilation->on_error, FRONTEND_ERROR);
}
