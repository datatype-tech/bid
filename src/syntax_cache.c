#include "syntax_cache.h"

#include <stdlib.h>
#include <string.h>

/* Only syntax is portable between different import graphs. Store source
   offsets and scalar data, never arena addresses, symbols or inferred types.
   The enclosing cache entry checks the compiler identity and exact text. */
typedef struct {
    Source *source;
    Import **imports;
    size_t source_size;
    char *bytes;
    size_t position, capacity;
    bool reading, failed;
} Syntax;

static void transfer(Syntax *s, void *data, size_t size) {
    if (s->failed) return;
    if (size > s->capacity - s->position) {
        if (s->reading || size > 32u * 1024 * 1024 - s->position) {
            s->failed = true;
            return;
        }
        size_t capacity = s->capacity ? s->capacity : 4096;
        while (capacity < s->position + size) capacity *= 2;
        char *buffer = realloc(s->bytes, capacity);
        if (!buffer) {
            s->failed = true;
            return;
        }
        s->bytes = buffer;
        s->capacity = capacity;
    }
    if (s->reading) memcpy(data, s->bytes + s->position, size);
    else memcpy(s->bytes + s->position, data, size);
    s->position += size;
}

static bool present(Syntax *s, const void *node) {
    unsigned char value = node != NULL;
    transfer(s, &value, sizeof(value));
    if (value > 1) s->failed = true;
    return !s->failed && value;
}

static void token(Syntax *s, Token *tok) {
    unsigned offset = 0, length = 0;
    if (!s->reading) {
        offset = (unsigned)(tok->at - s->source->text);
        length = (unsigned)strlen(tok->text);
    }
    transfer(s, &tok->kind, sizeof(tok->kind));
    transfer(s, &offset, sizeof(offset));
    transfer(s, &length, sizeof(length));
    if (s->failed || offset > s->source_size || tok->kind < 0 || tok->kind > TK_MOD_SET ||
        (s->reading && (length > s->capacity - s->position ||
                        memchr(s->bytes + s->position, 0, length)))) {
        s->failed = true;
        return;
    }
    if (s->reading) {
        tok->at = s->source->text + offset;
        tok->text = copy_text(s->source, s->bytes + s->position, length);
        s->position += length;
    } else {
        transfer(s, (char *)tok->text, length);
    }
}

static unsigned parameters(Syntax *s, Param **list) {
    unsigned count = 0;
    while (present(s, *list)) {
        if (s->reading) *list = allocate(s->source, sizeof(**list));
        token(s, &(*list)->name);
        list = &(*list)->next;
        count++;
    }
    return count;
}

static void statements(Syntax *s, Stmt **list, unsigned depth);

static unsigned expressions(Syntax *s, Expr **list, unsigned depth) {
    if (depth > 1536) s->failed = true;
    unsigned count = 0;
    while (present(s, *list)) {
        if (s->reading) *list = allocate(s->source, sizeof(**list));
        Expr *e = *list;
        unsigned fields[] = {e->kind, e->count, e->height, e->annotation_call};
        transfer(s, fields, sizeof(fields));
        if (fields[0] > EX_LAMBDA || fields[2] > 512 || fields[3] > 1) {
            s->failed = true;
            break;
        }
        e->kind = fields[0];
        e->count = fields[1];
        e->height = fields[2];
        e->annotation_call = fields[3];
        token(s, &e->token);
        transfer(s, &e->integer, sizeof(e->integer));
        transfer(s, &e->real, sizeof(e->real));
        expressions(s, &e->left, depth + 1);
        if (s->reading && e->kind == EX_CALL && !e->annotation_call && e->left &&
            e->left->kind == EX_NAME && !s->failed && !strcmp(e->left->token.text, "import")) {
            Import *item = allocate(s->source, sizeof(*item));
            item->call = e;
            *s->imports = item;
            s->imports = &item->next;
        }
        unsigned n = expressions(s, &e->right, depth + 1);
        expressions(s, &e->alternative, depth + 1);
        statements(s, &e->lambda, depth + 1);
        if ((e->kind == EX_CALL || e->kind == EX_ARRAY) && n != e->count) s->failed = true;
        if (e->kind == EX_LAMBDA && !e->lambda) s->failed = true;
        list = &e->next;
        count++;
    }
    return count;
}

static void statements(Syntax *s, Stmt **list, unsigned depth) {
    if (depth > 1536) s->failed = true;
    while (present(s, *list)) {
        if (s->reading) *list = allocate(s->source, sizeof(**list));
        Stmt *stmt = *list;
        unsigned char flags[] = {
            stmt->kind, stmt->visibility, stmt->is_const, stmt->is_static,
            stmt->is_annotation, stmt->is_interface, (unsigned char)stmt->optimization,
            (unsigned char)stmt->attributes
        };
        transfer(s, flags, sizeof(flags));
        if (flags[0] > ST_DEFINE || flags[1] > VIS_EXPORT ||
            (flags[6] && !strchr("0123sz", flags[6])) ||
            (flags[7] & ~(ATTR_INLINE | ATTR_NO_INLINE | ATTR_HOT | ATTR_COLD | ATTR_TAILREC))) {
            s->failed = true;
            break;
        }
        stmt->kind = flags[0];
        stmt->visibility = flags[1];
        stmt->is_const = flags[2];
        stmt->is_static = flags[3];
        stmt->is_annotation = flags[4];
        stmt->is_interface = flags[5];
        stmt->optimization = (char)flags[6];
        stmt->attributes = flags[7];
        token(s, &stmt->token);
        if (stmt->kind == ST_IMPLEMENT) {
            if (s->reading) stmt->path = allocate(s->source, sizeof(*stmt->path));
            token(s, &stmt->path->alias);
            parameters(s, &stmt->path->objects);
        }
        unsigned arity = parameters(s, &stmt->params);
        if (s->reading) stmt->arity = arity;
        parameters(s, &stmt->references);
        expressions(s, &stmt->base, depth + 1);
        /* Preserve lexical import order, including postfix guards. */
        statements(s, &stmt->init, depth + 1);
        bool body_first = stmt->kind == ST_DO || (stmt->kind == ST_IF && stmt->token.kind != TK_IF);
        if (body_first) statements(s, &stmt->body, depth + 1);
        expressions(s, &stmt->expr, depth + 1);
        expressions(s, &stmt->step, depth + 1);
        if (!body_first) statements(s, &stmt->body, depth + 1);
        statements(s, &stmt->other, depth + 1);
        list = &stmt->next;
    }
}

Stmt *parse_cached(Cache *cache, Source *source, InputMode mode, Import **imports) {
    if (!cache) return parse_program(source, mode, imports);
    size_t length = strlen(source->text);
    if (length > 32u * 1024 * 1024) return parse_program(source, mode, imports);
    Syntax reader = {.source = source, .source_size = length, .imports = imports, .reading = true};
    reader.bytes = cache_read_syntax(cache, source, mode, &reader.capacity);
    Stmt *roots = NULL;
    if (reader.bytes) {
        unsigned char wide = 0;
        transfer(&reader, &wide, sizeof(wide));
        if (wide > 1) reader.failed = true;
        statements(&reader, &roots, 0);
        free(reader.bytes);
        if (!reader.failed && roots && reader.position == reader.capacity) {
            source->needs_wide = wide;
            cache_report(cache, "syntax", source, true);
            return roots;
        }
        *imports = NULL;
    }
    cache_report(cache, "syntax", source, false);
    roots = parse_program(source, mode, imports);
    Syntax writer = {.source = source, .source_size = length};
    unsigned char wide = source->needs_wide;
    transfer(&writer, &wide, sizeof(wide));
    statements(&writer, &roots, 0);
    if (!writer.failed) cache_write_syntax(cache, source, mode, writer.bytes, writer.position);
    free(writer.bytes);
    return roots;
}
