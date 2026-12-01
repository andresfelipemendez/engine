# 05 · Build a tiny memory-schema generator in C

> [!info] What you'll accomplish
> 🔍 **Parse** a `.mem` schema into struct and field declarations.
>
> 🛠️ **Generate** C declarations and layout metadata the compiler can measure.

Finish [03 · Arena allocation](03-arena-tutorial.md) and [04 · Lexer](04-lexer-tutorial.md). Use the x64 Native Tools Command Prompt for MSVC builds and the same Google Test solution for checkpoints. The build-tool source and templates live in `memorymigration/memory/` beside the existing lexer. The inputs for these tests, wrappers, and generated outputs live under `memorymigration/memory_test/`. Reuse `memorymigration/memorymigration.slnx`; the generator is a command-line build of the same source, not a new Visual Studio project.

**Where this fits in migration.** Step 04 can find `hp` in source text, and Step 01a can move `hp` using hand-written field rows. This build tool connects them: read a tiny `.mem` schema and emit both the declarations and the metadata expressions from it, so a reorder can't leave a separate table out of date. The C compiler measures the layout; the generator doesn't guess offsets, and the runtime host doesn't read `.mem`. Step 06 takes the generated field rows and combines them with each DLL's live placement.

![The same generator processes two schemas. The compiler measures hp at field offset 0 in V1 and 4 in V2, giving each DLL its own table.](diagrams/codegen-pipeline.svg)

Predict which stage first knows that `hp` moved by four **memory** bytes. Compare the two field rows in `GeneratedLayout.FileFixturesDriveTheSamePlanner` at the end of the lesson; the lexer and parser do not compute either offset.

## 1. Create two input fixtures

From the repository root, create `memorymigration/memory_test/schemas/` and save this first fixture:

```text file:memorymigration/memory_test/schemas/player-v1.mem
struct Player {
    i32 hp
}
```

Create the second fixture in the same directory. Put `ammo` first so that `hp` actually moves:

```text file:memorymigration/memory_test/schemas/player-v2.mem
struct Player {
    i32 ammo
    i32 hp
}
```

The whole grammar is:

```text
file   = struct_definition+ EOF
struct_definition = "struct" name "{" field+ "}"
field  = type_name name
```

`+` means one or more. A field is exactly two words, so whitespace separates tokens, but newlines and semicolons aren't needed to end a field. `type_name` is a word the parser looks up in a small table. Start with `i32` and `u32`, which emit `int32_t` and `uint32_t` from `<stdint.h>`. Later, add `i8`, `u8`, `i16`, `u16`, `i64`, and `u64` by extending the table, not the grammar.

Leave defaults and numeric field IDs out of the grammar for now. The engine initializes its defaults. The host matches names within each struct, so for now renaming a field means removing the old field and adding a new one.

## 2. Teach the lexer just three new tokens

Start from the [lexer tutorial](04-lexer-tutorial.md). In `memorymigration/memory/lexer.h`, add `TOK_KW_STRUCT`, `TOK_LBRACE`, and `TOK_RBRACE` to `TokenKind`. In `memorymigration/memory/lexer.c`, add the following check to `name_kind` before its fallback:

```c file:memorymigration/memory/lexer.c
static TokenKind name_kind(const char *text, size_t length)
{
    // ... (keep the existing keyword checks)

    if (length == 6 && memcmp(text, "struct", 6) == 0) {
        return TOK_KW_STRUCT;
    }

    // ... (keep return TOK_IDENTIFIER;)
}
```

In the same file, add the brace cases to the `lexer_next` punctuation switch. Keep its other cases and default branch.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    // ... (keep the existing word and number handling)

    lex->pos++;
    switch (c) {
    // ... (keep the existing punctuation cases)
    case '{': return token(lex, TOK_LBRACE, start);
    case '}': return token(lex, TOK_RBRACE, start);
    default:  return token(lex, TOK_ERROR, start);
    }
}
```

The lexer should return `i32`, `hp`, and `Player` as `TOK_IDENTIFIER`. It already knows digits are allowed after the first letter of an identifier.

When stepping through the parser test in the next section, feed the scanner `struct Player { i32 hp }` to isolate lexer problems. Ignore byte spans at first; successive calls to `lexer_next` should produce:

```text
KW_STRUCT   struct
IDENTIFIER  Player
LBRACE      {
IDENTIFIER  i32
IDENTIFIER  hp
RBRACE      }
EOF
```

Test `struct Player { i23 hp }` too. That is valid **tokenization**; `i23` is just a word. It's the **parser** that reports an unknown type.

## 3. Parse one struct in generate_memory.c

Open `memorymigration/memory/generate_memory.c` beside `lexer.c`. It builds as C into `memory.lib` and includes the same `lexer.h`. Keep `main` out of this file. In §6 the development host will call the generator as a library; there is no generator executable. Add the types and helper functions below. The first `parse_struct` is a compiling stub. Leave it as written until you see the first assertion fail.

The AST can be two nested arrays. Store name tokens as byte spans into the source buffer, and keep that buffer alive until you finish writing the output. A fixed limit is fine for a first tool; diagnose exceeding it rather than writing past the array.

```c file:memorymigration/memory/generate_memory.c
#include "lexer.h"
#include <string.h>

typedef enum { SCHEMA_I32, SCHEMA_U32 } SchemaType;

typedef struct {
    SchemaType type;
    Token name;
} FieldDecl;

typedef struct {
    Token name;
    size_t field_count;
    FieldDecl fields[32];
} StructDecl;

typedef struct {
    Lexer lex;
    Token current;
} Parser;

static int take(Parser *p, TokenKind kind, Token *out)
{
    /* Keep the unexpected token current so the caller can report its span. */
    if (p->current.kind != kind) {
        return 0;
    }
    if (out != NULL) {
        *out = p->current;
    }
    p->current = lexer_next(&p->lex);
    return 1;
}

static int spelling_is(const char *source, Token t, const char *word)
{
    size_t length = strlen(word);
    /* A token is a span, not a separately terminated string. */
    return t.length == length && memcmp(source + t.start, word, length) == 0;
}

static int parse_field(Parser *p, FieldDecl *out)
{
    Token type = p->current;
    if (type.kind != TOK_IDENTIFIER) {
        return 0;
    }

    if (spelling_is(p->lex.source, type, "i32")) {
        out->type = SCHEMA_I32;
    } else if (spelling_is(p->lex.source, type, "u32")) {
        out->type = SCHEMA_U32;
    } else {
        return 0; /* p->current still points at the unknown word. */
    }

    take(p, TOK_IDENTIFIER, NULL);
    return take(p, TOK_IDENTIFIER, &out->name);
}

static int parse_struct(Parser *p, StructDecl *out)
{
    (void)p;
    (void)out;
    return 0;
}
```

In `generate_memory.c`, add `#include <stdio.h>` and `#include <stdlib.h>` beside the other includes. Append the following below `parse_struct` so the string fixture and the later file path use the same parser. The first `lexer_next` primes lookahead; checking EOF prevents accepting merely a valid prefix.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing parse_struct function)

static int parse_schema(const char *source, size_t length, StructDecl *out)
{
    Parser p = {0};
    p.lex = (Lexer){
        .source = source,
        .length = length,
        .pos = 0,
    };
    p.current = lexer_next(&p.lex);
    return parse_struct(&p, out) && p.current.kind == TOK_EOF;
}

int schema_field_count(const char *source, size_t length)
{
    StructDecl decl;
    return parse_schema(source, length, &decl) ? (int)decl.field_count : -1;
}
```

Create `memorymigration/memory/generate_memory.h`, then include it in `generate_memory.c` so the library and test agree on the signature.

```c file:memorymigration/memory/generate_memory.h
#ifndef GENERATE_MEMORY_H
#define GENERATE_MEMORY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int schema_field_count(const char *source, size_t length);

#ifdef __cplusplus
}
#endif

#endif
```

The test can call `schema_field_count` through the same `memory.lib` it already links. If `generate_memory.c` isn't already in the `memory` project, add it there once; don't also add it to `memory_tests`. The helper is compiled unconditionally, so there's no per-file define to set. Append to `memorymigration/memory_test/test.cpp`:

```c file:memorymigration/memory_test/test.cpp
// ... (keep pch.h first)
#include "generate_memory.h"
// ... (your existing LiveLayout and copy tests)

TEST(SchemaParser, ParsesOneField)
{
    const char text[] = "struct Player { i32 hp }";
    EXPECT_EQ(1, schema_field_count(text, sizeof(text) - 1));
}
```

> [!failure] Red
> Build and run `SchemaParser.ParsesOneField`. Expect `-1` instead of `1`.

> [!success] Green
> Replace the entire stub with the one-field implementation below. No loop yet.

```c file:memorymigration/memory/generate_memory.c
static int parse_struct(Parser *p, StructDecl *out)
{
    out->field_count = 0;
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return 0;
    }
    if (!parse_field(p, &out->fields[0])) {
        return 0;
    }
    out->field_count = 1;
    return take(p, TOK_RBRACE, NULL);
}
```

Rerun the case; expect one pass. Now append:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SchemaParser.ParsesOneField test)

TEST(SchemaParser, ParsesTwoFields)
{
    const char text[] = "struct Player { i32 ammo i32 hp }";
    EXPECT_EQ(2, schema_field_count(text, sizeof(text) - 1));
}
```

> [!failure] Red
> The parser expects `}` immediately after `ammo`, so it rejects the second field.

> [!success] Green
> Keep the opening checks through `{`. In `parse_struct`, replace everything from the one-off `parse_field` call through `return take(p, TOK_RBRACE, NULL);` with this block. Do not keep the old one-field code after the loop: the loop stops with `}` already under the cursor.

```c file:memorymigration/memory/generate_memory.c
    // ... (keep the opening checks through `{` above this block)
    while (p->current.kind != TOK_RBRACE) {
        if (p->current.kind == TOK_EOF || out->field_count == 32) {
            return 0;
        }
        if (!parse_field(p, &out->fields[out->field_count])) {
            return 0;
        }
        ++out->field_count;
    }
    if (out->field_count == 0) {
        return 0;
    }
    return take(p, TOK_RBRACE, NULL);
```

Rerun both `SchemaParser` cases and the earlier `Lexer` cases. Also check that an unknown type (`i23 hp`) and a missing closing brace both return `-1`. If valid input is rejected at byte zero, inspect the first token: it should be `TOK_KW_STRUCT`, not `TOK_IDENTIFIER`.

## 4. Emit memory.h one line at a time

Generate v1 first: one struct and one member. Add v2 only after the one-field output compiles. For the v2 fixture, aim for this output (add an include guard in the generated file):

```c file:memorymigration/memory_test/build/v2/memory.h
#include <stdint.h>

typedef struct {
    int32_t ammo;
    int32_t hp;
} Player;

typedef struct {
    Player region_Player;
} EngineMemory;
```

### Checkpoint 1: Make one member line appear

Write the test first. Append this case to `memorymigration/memory_test/test.cpp`. The test owns the temporary stream and reads the bytes itself. The library only writes; there is no `schema_emits_member` helper that searches for the answer.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SchemaParser tests)

TEST(SchemaEmitter, EmitsOneMember)
{
    const char text[] = "struct Player { i32 hp }";
    FILE *out = tmpfile();
    ASSERT_NE(nullptr, out);
    int ok = schema_emit_struct(out, text, sizeof(text) - 1);
    rewind(out);
    char line[128] = {0};
    fgets(line, sizeof(line), out);
    fclose(out);

    EXPECT_EQ(1, ok);
    EXPECT_STREQ("    int32_t hp;\n", line);
}
```

To make the test compile, add `#include <stdio.h>` beside `<stddef.h>` in `memorymigration/memory/generate_memory.h`, and add this declaration inside the existing C-linkage block:

```c file:memorymigration/memory/generate_memory.h
// ... (next to schema_field_count)
int schema_emit_struct(FILE *out, const char *source, size_t length);
```

Add only this stub below `schema_field_count` in `memorymigration/memory/generate_memory.c`:

```c file:memorymigration/memory/generate_memory.c
int schema_emit_struct(FILE *out, const char *source, size_t length)
{
    (void)out;
    (void)source;
    (void)length;
    return 0;
}
```

> [!failure] Red
> Build and run `SchemaEmitter.EmitsOneMember`. Expect `0` instead of `1` and an empty string instead of the member line. No parser or emitter implementation is needed to get this failure.

> [!success] Green
> Replace the stub's `(void)out;` and `return 0;` with `return fputs("    int32_t hp;\n", out) != EOF;` (keep the `source` and `length` casts before the return). Rerun `EmitsOneMember`; it should pass. Don't parse the input or add a loop yet.

### Checkpoint 2: Make a second field necessary

Append this test. It changes both member names and asks for two lines. A writer that always emits `hp`, or one that only reads the first field, cannot pass both assertions.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SchemaEmitter.EmitsOneMember test)

TEST(SchemaEmitter, EmitsBothParsedMembers)
{
    const char text[] = "struct Player { i32 ammo u32 score }";
    FILE *out = tmpfile();
    ASSERT_NE(nullptr, out);
    int ok = schema_emit_struct(out, text, sizeof(text) - 1);
    rewind(out);
    char first[128] = {0};
    char second[128] = {0};
    fgets(first, sizeof(first), out);
    fgets(second, sizeof(second), out);
    fclose(out);

    EXPECT_EQ(1, ok);
    EXPECT_STREQ("    int32_t ammo;\n", first);
    EXPECT_STREQ("    uint32_t score;\n", second);
}
```

> [!failure] Red
> Run `SchemaEmitter.*`. `EmitsOneMember` should still pass; the two line comparisons in `EmitsBothParsedMembers` should fail: the first line is `hp` and the second is empty. If `SchemaParser.ParsesTwoFields` fails too, finish the parser checkpoint first.

> [!success] Green
> Replace the literal writer with this version. Each iteration maps one parsed kind to its C type and prints the member's token span. `%.*s` limits the print to that span without needing a NUL-terminated copy. The file reader in §6 caps schema input at 4096 bytes, so its token lengths fit the `int` precision parameter; keep string fixtures within that limit too.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing schema_field_count function)

/* Share the type mapping with the layout emitter in §5. */
static const struct {
    const char *c_type;
    const char *storage_kind;
} schema_types[] = {
    [SCHEMA_I32] = {.c_type = "int32_t", .storage_kind = "STORAGE_I32"},
    [SCHEMA_U32] = {.c_type = "uint32_t", .storage_kind = "STORAGE_U32"},
};

static void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    for (size_t i = 0; i < decl->field_count; ++i) {
        FieldDecl field = decl->fields[i];
        fprintf(out, "    %s %.*s;\n", schema_types[field.type].c_type,
                (int)field.name.length, source + field.name.start);
    }
}

int schema_emit_struct(FILE *out, const char *source, size_t length)
{
    StructDecl decl;
    if (!parse_schema(source, length, &decl)) {
        return 0;
    }
    emit_struct(out, source, &decl);
    return !ferror(out);
}
```

Rerun `SchemaEmitter.*`; expect both tests to pass. These tests check that member lines exist; they don't prove that the output is a complete C declaration.

### Checkpoint 3: Wrap the member lines in a C struct

Append a test for the opening and closing lines. Use a name other than `Player` so a hardcoded closing line won't pass.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SchemaEmitter tests)

TEST(SchemaEmitter, WrapsMembersInTheNamedStruct)
{
    const char text[] = "struct Enemy { i32 hp }";
    FILE *out = tmpfile();
    ASSERT_NE(nullptr, out);
    int ok = schema_emit_struct(out, text, sizeof(text) - 1);
    rewind(out);
    char opening[128] = {0};
    char member[128] = {0};
    char closing[128] = {0};
    fgets(opening, sizeof(opening), out);
    fgets(member, sizeof(member), out);
    fgets(closing, sizeof(closing), out);
    fclose(out);

    EXPECT_EQ(1, ok);
    EXPECT_STREQ("typedef struct {\n", opening);
    EXPECT_STREQ("    int32_t hp;\n", member);
    EXPECT_STREQ("} Enemy;\n", closing);
}
```

> [!failure] Red
> Run `WrapsMembersInTheNamedStruct`. The first read gets the member instead of `typedef struct {`, and the next two reads are empty. Before changing the writer, also update the first two tests for the new output contract: just after `rewind(out);`, read the opening line into `char opening[128] = {0};` with `fgets(opening, sizeof(opening), out);`. Check `EXPECT_STREQ("typedef struct {\n", opening);` alongside the existing member assertions. Now all three tests should fail until the writer emits the wrapper.

> [!success] Green
> Insert `fputs("typedef struct {\n", out);` **before** the loop in `emit_struct`. Insert the closing line **after** the loop, using the parsed struct name:

```c file:memorymigration/memory/generate_memory.c
    // ... (keep the loop that writes each field above this line)
    fprintf(out, "} %.*s;\n\n", (int)decl->name.length,
            source + decl->name.start);
```

Rerun `SchemaEmitter.*`; all three should pass. §7 checks that the resulting header actually compiles.

Below `emit_struct`, add the wrapper that writes the entire header. Even for one parsed struct, pass `&decl, 1`; later pass the array of parsed structs and its count. The `region_` prefix must match the member name used by the metadata emitter in §5.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing emit_struct and schema_emit_struct functions)

static int emit_memory_header(FILE *out, const char *source,
                              const StructDecl *decls, size_t count)
{
    fputs("#ifndef GENERATED_MEMORY_H\n#define GENERATED_MEMORY_H\n\n"
          "#include <stdint.h>\n\n", out);
    for (size_t i = 0; i < count; ++i) {
        emit_struct(out, source, &decls[i]);
    }

    fputs("typedef struct {\n", out);
    for (size_t i = 0; i < count; ++i) {
        const Token name = decls[i].name;
        const char *text = source + name.start;
        const int length = (int)name.length;
        fprintf(out, "    %.*s region_%.*s;\n", length, text, length, text);
    }
    fputs("} EngineMemory;\n\n#endif\n", out);
    return !ferror(out);
}
```

Keep fields in declaration order. Don't open the outputs until parsing and validation succeed. When writing to a file, check both the emitter's result and `fclose`: a buffered write can fail during close.

## 5. Emit the tables and shared API

Generate expressions such as `offsetof(Player, hp)` rather than calculating padding in the generator. The compiler that builds each DLL then measures the layout it actually uses; [`offsetof` returns the member's byte offset](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.17). This is why you can reorder the fixture and see the metadata follow the declaration.

This field table is the other required output of the DSL. `memory.h` lets engine code use fields normally; `memory_layout.inc` lets the host inspect the layout using data rather than C member names baked into the host. That's **generated reflection metadata**: the compiler checks and measures the declared fields, and the DLL exposes a table you can inspect at runtime. It is not built-in C reflection and describes only the types in your schema.

### Task 1: Emit one field table per struct, then the region table

In `memorymigration/memory/generate_memory.c`, add `emit_layout_tables` below `emit_memory_header`. Pass it the **same validated declarations, in the same order**, as the header emitter. For a field, `%.*s` prints the member name from its token span. `schema_types` supplies both `STORAGE_I32` and `int32_t`, so the type in the layout row agrees with the declaration. The second loop emits a region row that references the field table emitted in the first loop.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing emit_memory_header helper)

static int emit_layout_tables(FILE *out, const char *source,
                              const StructDecl *decls, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const StructDecl *decl = &decls[i];
        const int type_length = (int)decl->name.length;
        const char *type_name = source + decl->name.start;
        fprintf(out, "static const FieldLayout fields_%.*s[] = {\n",
                type_length, type_name);
        for (size_t j = 0; j < decl->field_count; ++j) {
            const FieldDecl *field = &decl->fields[j];
            fprintf(out, "    FIELD(%s, %.*s, %.*s, %s),\n",
                    schema_types[field->type].storage_kind,
                    type_length, type_name,
                    (int)field->name.length, source + field->name.start,
                    schema_types[field->type].c_type);
        }
        fputs("};\n\n", out);
    }

    fputs("static const RegionLayout regions[] = {\n", out);
    for (size_t i = 0; i < count; ++i) {
        const Token name = decls[i].name;
        const int length = (int)name.length;
        const char *text = source + name.start;
        fprintf(out, "    REGION(\"%.*s\", region_%.*s, %.*s, fields_%.*s),\n",
                length, text, length, text, length, text, length, text);
    }
    fputs("};\n\n", out);
    return !ferror(out);
}
```

When you run the file-based generator below, the v2 layout table should contain these rows. The Google Test checkpoint compiles them and asserts the resulting values:

```c file:memorymigration/memory_test/build/v2/memory_layout.inc
// ... (generated includes and macros above these rows)

static const FieldLayout fields_Player[] = {
    FIELD(STORAGE_I32, Player, ammo, int32_t),
    FIELD(STORAGE_I32, Player, hp, int32_t),
};

static const RegionLayout regions[] = {
    REGION("Player", region_Player, Player, fields_Player),
};

// ... (generated version and layout functions below these rows)
```

`FIELD(STORAGE_I32, Player, hp, int32_t)` sets `.name = "hp"`, `.kind = STORAGE_I32`, `.offset = offsetof(Player, hp)`, `.size = sizeof(int32_t)`, and `.alignment = _Alignof(int32_t)` in this MSVC C11 build. `offsetof(Player, hp)` is relative to the start of `Player`; `offsetof(EngineMemory, region_Player)` in `REGION` is relative to the start of the block. **The generator prints expressions; the compiler supplies the actual numbers.**

### Task 2: Assemble a complete `memory_layout.inc`

Create `memorymigration/memory/templates/`. Use the `memory_layout.inc` example in [Tutorial 06, §3](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL) to make the two fragments below. These are generator inputs, not Visual Studio source items.

| Template file | Exact contents to copy |
| --- | --- |
| `templates/memory_layout_prefix.inc` | From `#include "engine_api.h"` through the closing line of `#define REGION`. |
| `templates/memory_layout_suffix.inc` | From `#include "layout_snapshot.inc"` through `#undef COUNT`. |

Keep `memorymigration/memory/engine_api.h` from [Step 01a](01a-copy-plan-tutorial.md) as the authoritative ABI header. The generator copies it unchanged into each fixture output directory. [Step 03](03-arena-tutorial.md) already put `arena.h` next to it. Only the `Arena` **type** crosses this ABI; the snapshot code doesn't link to `arena.c`.

Create `memorymigration/memory/engine_error.h` to include the repository's existing [`error.h`](../error.h), which defines `Error` with inline message bytes. Use this one forwarding header rather than maintaining a second definition or adding the repository root to the include path (the root also contains a `string.h`).

```c file:memorymigration/memory/engine_error.h
#ifndef ENGINE_ERROR_H
#define ENGINE_ERROR_H
#include "../../error.h"
#endif
```

In `memorymigration/memory/engine_api.h`, add `#include <stdbool.h>`, `#include "arena.h"`, `#include "engine_error.h"`, and `#define ENGINE_API_VERSION 2u` after `<stdint.h>`. After `EngineLayout`, before the closing guard, add the declarations below. Regenerate the fixtures and rebuild both sides whenever this ABI changes.

```c file:memorymigration/memory/engine_api.h
// ... (keep EngineLayout and the preceding declarations)

#ifdef _WIN32
#define ENGINE_CALL __cdecl
#else
#define ENGINE_CALL
#endif

typedef size_t (ENGINE_CALL *LayoutSizeFn)(void);
typedef bool (ENGINE_CALL *LayoutFn)(const void *block, uint64_t block_size,
                                    Arena *arena, EngineLayout *out, Error *err);

// ... (keep the closing header guard)
```

`engine_get_layout_size()` returns the bytes required in a fresh, suitably aligned metadata arena; zero means no valid size could be computed. `engine_get_layout(...)` takes a caller-owned `Arena *` and separate `EngineLayout *` and `Error *` outputs; pass non-null pointers for all three. The leading `(block, block_size)` inputs select the live instance; pass `(NULL, 0)` for this fixed aggregate checkpoint. This fixture's live offsets can change, but the number of rows and names cannot, so sizing doesn't need the block. Check `err.message` only on `false`. The arena cursor and layout output are unchanged on failure, and no returned table or string borrows DLL storage.

Create `memorymigration/memory/layout_snapshot.inc` from the helper in [Step 06, §3](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL). The generated suffix includes it after the private tables. The test project's existing `$(ProjectDir)..\memory` include path finds `layout_snapshot.inc`, `arena.h`, and `engine_error.h` when compiling generated output.

End each template with a newline. **Do not copy either sample table** into the templates: `emit_layout_tables` writes those. The ABI header is shared unchanged: editing a `.mem` field must not change the host-side types.

In `generate_memory.c`, add these helpers below `emit_layout_tables`. `copy_template` streams the fixed text unchanged into the output. `write_layout_file` opens the output, writes the prefix, tables, and suffix in that order, and checks the final close. Open the output in binary mode so copying a Windows template does not translate its line endings again.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing emit_layout_tables helper)

static int copy_template(FILE *out, const char *path)
{
    FILE *in = fopen(path, "rb");
    if (!in) {
        perror(path);
        return 0;
    }

    unsigned char buffer[1024];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof(buffer), in)) != 0) {
        if (fwrite(buffer, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) {
        ok = 0;
    }
    if (fclose(in) != 0) {
        ok = 0;
    }
    return ok;
}

static int write_layout_file(const char *path, const char *source,
                             const StructDecl *decls, size_t count)
{
    FILE *out = fopen(path, "wb");
    if (!out) {
        perror(path);
        return 0;
    }

    int ok = copy_template(out, "../memory/templates/memory_layout_prefix.inc") &&
             emit_layout_tables(out, source, decls, count) &&
             copy_template(out, "../memory/templates/memory_layout_suffix.inc");
    if (fclose(out) != 0) {
        ok = 0;
    }
    if (!ok) {
        fprintf(stderr, "could not finish %s\n", path);
    }
    return ok;
}
```

The next checkpoint calls this writer through the generator library. When inspecting its output, expect the macros first, then the two tables, then `engine_get_layout_size` and `engine_get_layout`. If a template cannot open, check that the generator ran from `memorymigration/memory_test/`: its template paths are relative to that working directory.

## 6. Wire the steps together

In `memorymigration/memory/generate_memory.c`, add `write_outputs` below the emitter helpers. It writes all three files from one invocation. Each output path is built from the caller's directory, and each stream is closed even if its emitter fails.

```c file:memorymigration/memory/generate_memory.c
// ... (your existing write_layout_file helper)

static int write_outputs(const char *dir, const char *source,
                         const StructDecl *decls, size_t count)
{
    static const char *const names[] = {
        "memory.h", "engine_api.h", "memory_layout.inc"
    };
    char paths[3][1024];
    for (size_t i = 0; i < 3; ++i) {
        const size_t path_capacity = sizeof(paths[i]);
        int path_length = snprintf(paths[i], path_capacity, "%s/%s", dir, names[i]);
        if (path_length < 0) {
            fputs("could not format output path\n", stderr);
            return 0;
        }
        /* The reported length excludes the terminating zero byte. */
        if ((size_t)path_length >= path_capacity) {
            fputs("output path is too long\n", stderr);
            return 0;
        }
    }

    for (size_t i = 0; i < 2; ++i) {
        FILE *out = fopen(paths[i], "wb");
        if (!out) {
            perror(paths[i]);
            return 0;
        }
        int ok = i == 0 ? emit_memory_header(out, source, decls, count)
                        : copy_template(out, "../memory/engine_api.h");
        if (fclose(out) != 0) {
            ok = 0;
        }
        if (!ok) {
            fprintf(stderr, "could not finish %s\n", paths[i]);
            return 0;
        }
    }
    return write_layout_file(paths[2], source, decls, count);
}
```

Extend the existing public header as shown below. Append the file reader and `generate_memory_file` to `memorymigration/memory/generate_memory.c` after `write_outputs`. The library returns nonzero on success, zero on failure; the host decides what that means for its build and process exit status. The lexer uses a byte count, not a terminating zero. The extra byte makes the size-limit check unambiguous: exactly 4096 bytes fit; 4097 do not. The source stays in scope through emission because each token stores a span into it. [`fread` counts items actually read](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/fread); with item size 1 that count is bytes. Check `ferror` separately so a failed read is not mistaken for a short file.

```c file:memorymigration/memory/generate_memory.h
// ... (inside the existing extern "C" block, below the test helpers)
/* The caller creates output_dir before calling. */
int generate_memory_file(const char *schema_path, const char *output_dir);
```

```c file:memorymigration/memory/generate_memory.c
// ... (your existing write_outputs function)

static int read_schema(const char *path, char *buffer, size_t capacity,
                       size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return 0;
    }
    size_t n = fread(buffer, 1, capacity, file);
    int ok = !ferror(file) && n < capacity;
    if (fclose(file) != 0) {
        ok = 0;
    }
    if (ok) {
        *length = n;
    }
    return ok;
}

int generate_memory_file(const char *schema_path, const char *output_dir)
{
    char source[4097];
    size_t length = 0;
    StructDecl decl;
    if (!read_schema(schema_path, source, sizeof(source), &length)) {
        fputs("could not read schema (limit: 4096 bytes)\n", stderr);
        return 0;
    }
    if (!parse_schema(source, length, &decl)) {
        fputs("invalid .mem schema\n", stderr);
        return 0;
    }
    return write_outputs(output_dir, source, &decl, 1);
}
```

Wire the library into the existing development host, `devenv.c` at the repository root. Add `<string.h>` and the public header to its includes. In the existing `main`, accept `argc` and `argv` and put the `--generate` branch **before** `load_env()`. Keep the rest of `main` unchanged for this checkpoint. That early return lets you exercise the host-to-library call without running the checkout's prototype build and loading code. Later, the normal host build path can call the same function before compiling a candidate DLL; the migration planner never calls it.

```c file:devenv.c
// ... (existing standard headers)
#include <string.h>
#include "memorymigration/memory/generate_memory.h"
// ... (existing platform includes and declarations)

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--generate") == 0) {
        if (argc != 4) {
            fputs("usage: devenv --generate <schema> <output dir>\n", stderr);
            return EXIT_FAILURE;
        }
        return generate_memory_file(argv[2], argv[3]) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    load_env();
    // ... (keep the rest of the existing main)
```

From the repository root in the x64 Native Tools Command Prompt, run the commands below. The first two build commands compile and archive the codegen sources used by `memory.lib` into a small static library for the host checkpoint. The third links that library into the host, not into a new generator executable. Stop on the first failed build or host invocation; skip any `mkdir` for a directory that already exists.

```cmd
cd memorymigration\memory_test
mkdir build
mkdir build\v1
mkdir build\v2
cl /nologo /W4 /TC /std:c11 /c /Fobuild\ ..\memory\lexer.c ..\memory\generate_memory.c
lib /nologo /OUT:build\codegen.lib build\lexer.obj build\generate_memory.obj
cl /nologo /TC /std:c11 /Fobuild\ /Fe:build\devenv.exe ..\..\devenv.c /link build\codegen.lib
build\devenv.exe --generate schemas\player-v1.mem build\v1
build\devenv.exe --generate schemas\player-v2.mem build\v2
```

Each version directory should contain `engine_api.h`, `memory.h`, and `memory_layout.inc`. If the host can't open an input, template, or output, check that its working directory is `memorymigration/memory_test/` and that both output directories exist. Everything under `memory_test/build/` is disposable. This checkpoint handles one struct per schema; add multiple declarations and identifier validation as separate parser tests before accepting general schemas.

## 7. Compile the generated tables and read them back

Create `memorymigration/memory_test/generated_v1.c` and `generated_v2.c` beside `test.cpp`, so the relative includes find `build/`. Use the snippet below for V1. For V2, change the three function aliases from `_v1` to `_v2` and include `build/v2/memory_layout.inc`. Add both as **Existing Items** to `memory_tests` and compile them as C (`/TC /std:c11`) with no precompiled header. Two translation units keep incompatible `Player` definitions out of the same C file.

```c file:memorymigration/memory_test/generated_v1.c
/* Link these as ordinary test functions, not DLL exports. */
#define ENGINE_LAYOUT_EXPORT
#define engine_api_version generated_version_v1
#define engine_get_layout_size generated_layout_size_v1
#define engine_get_layout generated_layout_v1
#include "build/v1/memory_layout.inc"
```

First create `memorymigration/memory_test/layout_capture.h` for the two host-side tests in Steps 05 and 06. It owns no storage itself: `CaptureLayout` allocates the scratch buffer, passes an empty `Arena` to the producer, and transfers ownership to the caller on success. Pass a fresh output arena and a non-null `Error *`. A failed call frees the temporary buffer and leaves the caller's arena untouched.

```c file:memorymigration/memory_test/layout_capture.h
#ifndef LAYOUT_CAPTURE_H
#define LAYOUT_CAPTURE_H
#include "engine_api.h"
#include <stdio.h>
#include <stdlib.h>

static bool CaptureLayout(LayoutSizeFn measure, LayoutFn fill,
                          const void *block, uint64_t block_size,
                          Arena *arena, EngineLayout *out, Error *err)
{
    const size_t bytes = measure();
    if (!bytes) {
        SET_ERROR(err, "%s", "invalid layout arena size");
        return false;
    }
    Arena scratch = {0};
    scratch.base = (unsigned char *)malloc(bytes);
    scratch.capacity = bytes;
    if (!scratch.base) {
        SET_ERROR(err, "%s", "could not allocate layout arena");
        return false;
    }
    if (!fill(block, block_size, &scratch, out, err)) {
        free(scratch.base);
        return false;
    }
    *arena = scratch;
    return true;
}
#endif
```

Add `#include "layout_capture.h"` near the top of `memorymigration/memory_test/test.cpp`, after `pch.h` and the existing `memory.h` include. Append the declarations, helper, and test below. The helper can stop at a fatal assertion; the test still frees both buffers. The test uses integer arrays as backing fixtures for this fixed MSVC x64 case; the offsets are asserted before copying.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SchemaEmitter tests)

extern "C" size_t ENGINE_CALL generated_layout_size_v1(void);
extern "C" size_t ENGINE_CALL generated_layout_size_v2(void);
extern "C" bool ENGINE_CALL generated_layout_v1(const void *, uint64_t,
                                                Arena *, EngineLayout *, Error *);
extern "C" bool ENGINE_CALL generated_layout_v2(const void *, uint64_t,
                                                Arena *, EngineLayout *, Error *);

static void CheckGeneratedLayouts(Arena *source_arena, Arena *destination_arena)
{
    EngineLayout source_layout = {0}, destination_layout = {0};
    Error err = {0};
    ASSERT_TRUE(CaptureLayout(generated_layout_size_v1, generated_layout_v1,
                              NULL, 0, source_arena, &source_layout, &err)) << err.message;
    ASSERT_TRUE(CaptureLayout(generated_layout_size_v2, generated_layout_v2,
                              NULL, 0, destination_arena, &destination_layout, &err)) << err.message;
    ASSERT_EQ(1u, source_layout.region_count);
    ASSERT_EQ(1u, destination_layout.region_count);
    ASSERT_EQ(1u, source_layout.regions[0].field_count);
    ASSERT_EQ(2u, destination_layout.regions[0].field_count);
    EXPECT_STREQ("Player", source_layout.regions[0].name);
    EXPECT_STREQ("Player", destination_layout.regions[0].name);
    EXPECT_STREQ("hp", source_layout.regions[0].fields[0].name);
    EXPECT_STREQ("hp", destination_layout.regions[0].fields[1].name);
    EXPECT_EQ(STORAGE_I32, source_layout.regions[0].fields[0].kind);
    EXPECT_EQ(STORAGE_I32, destination_layout.regions[0].fields[1].kind);
    EXPECT_EQ(sizeof(int32_t), source_layout.regions[0].fields[0].size);
    EXPECT_EQ(sizeof(int32_t), destination_layout.regions[0].fields[1].size);
    EXPECT_EQ(0u, source_layout.regions[0].fields[0].offset);
    EXPECT_EQ(sizeof(int32_t), destination_layout.regions[0].fields[1].offset);

    int32_t source_values[] = {37}, destination_values[] = {12, 0};
    ASSERT_EQ(sizeof(source_values), source_layout.block_size);
    ASSERT_EQ(sizeof(destination_values), destination_layout.block_size);
    const MemoryBlock source = {
        .base = (unsigned char *)&source_values,
        .capacity = sizeof(source_values),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_values,
        .capacity = sizeof(destination_values),
    };
    CopyOp op = {0};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, &op, 1, &count));
    ASSERT_EQ(1u, count);
    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(37, destination_values[1]);
    EXPECT_EQ(12, destination_values[0]);
}

TEST(GeneratedLayout, FileFixturesDriveTheSamePlanner)
{
    Arena source_arena = {0}, destination_arena = {0};
    CheckGeneratedLayouts(&source_arena, &destination_arena);
    free(destination_arena.base);
    free(source_arena.base);
}
```

Build `memory_tests` and run `GeneratedLayout.FileFixturesDriveTheSamePlanner` in Test Explorer. Expect one pass: V2's `hp` is `37` and `ammo` remains `12`.

**Predict, then verify.** Step 04 distinguished an invalid byte from a word the grammar doesn't accept. Does `i23` fail during scanning or parsing? From `memorymigration/memory_test/`, make `schemas/player-invalid.mem` by changing V1's `i32` to `i23`. Run `mkdir build\invalid`, then `build\devenv.exe --generate schemas\player-invalid.mem build\invalid` with that directory empty. Expect `invalid .mem schema`, a nonzero exit status, and no emitted files. `i23` is a valid identifier token, but the parser rejects it as a type. Don't compile stale outputs after a failed invocation.

`hp` keeps its name and storage kind but moves from offset `0` to `4`. This checkpoint uses the generated `EngineMemory` aggregate as its whole block, so `REGION` can measure placement with `offsetof`. When you wire it into the [byte-zero `Memory` index](02-memory-index-tutorial.md), keep the generated **field** tables but take each **region's block offset** from that DLL's index. An offset measured in the aggregate does not describe a region placed after the index.

If both builds report the same `hp` offset, check the wrapper include paths and regenerate both schema outputs. If the compiler reports an unknown `region_Player` or `fields_Player`, check that the region member and table prefixes agree between both emission loops.

Next: [06 · One-shot DLL migration](06-dll-migration-tutorial.md). First copy a fixed layout out of one DLL and verify it after unload. Then pass each DLL its initialized block to get live placement through the same size-and-fill ABI.
