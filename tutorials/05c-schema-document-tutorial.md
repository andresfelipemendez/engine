# 05c · Parse an arena-backed `.mem` document

> [!info] What you'll accomplish
> 📚 **Parse** several struct definitions in order without a fixed field array.
>
> 🔍 **Resolve** field types to built-ins or earlier definitions, then recognize pointers and fixed arrays.
>
> 🛠️ **Emit** a C header and compile a caller that uses all three field forms.

Finish [Step 05 through §3.8](05-c-codegen-tutorial.md#3.8%20Back%20outside%3A%20finish%20parse_schema) and [Step 03's arena](03-arena-tutorial.md). Open `memorymigration/memorymigration.slnx` from the repo root. Use **Debug | x64**, `memory` for C sources, and the existing C++20 `memory_test` project for Google Test. No new project or lexer is needed.

**Preflight:** run the existing `ParseStruct` and `ParseSchema` tests. If MSVC reports `C4715` for `lexer_next`, inspect the `default` in `memorymigration/memory/lexer.c`: it must **return** `token(lex, TOK_ERROR, start)`, not just call `token`. The document parser needs a defined error token when it reaches malformed input.

**Where this fits.** In [your parser](../memorymigration/memory/generate_memory.c), `parse_schema` calls `parse_struct` once and then checks for EOF. A second `struct` token therefore fails the EOF check. A fixture with `Stats` followed by `Player` lets you prove that the parser keeps both definitions and that a later field refers to the first. The lexer already emits `TOK_STAR`, `TOK_LBRACKET`, `TOK_RBRACKET`, and `TOK_DECIMAL`. Those tokens describe source text, not how fields migrate. This lesson builds the generator's declaration stage; it does not extend the DLL ABI.

## 1. Replace the field array with an arena list

Start with one struct so the only change is where its fields live. Each successfully parsed field becomes a node. Keep `first_field` and a count on the struct; `next` links the nodes in declaration order. The caller provides a backing buffer for the arena. The buffer must outlive the lists, and the input text must outlive any use of its name tokens. The arena stores nodes, not copies of the input.

In `memorymigration/memory/generate_memory.h`, include `arena.h` beside `lexer.h`. Replace `FieldDecl` and `StructDecl`, and update the two parser declarations inside the existing C linkage guards. Remove `SCHEMA_MAX_FIELDS` once you replace the loop. Leave the `SchemaType` enum, `Parser`, and `parse_field` interface unchanged for this checkpoint.

```c file:memorymigration/memory/generate_memory.h
// ... (keep SchemaType above)
typedef struct FieldDecl {
    SchemaType type;
    Token name;
    struct FieldDecl *next;
} FieldDecl;

typedef struct StructDecl {
    Token name;
    size_t field_count;
    FieldDecl *first_field;
    struct StructDecl *next;
} StructDecl;

// ... (keep Parser and the other function declarations)
bool parse_struct(Parser *p, Arena *arena, StructDecl *out);
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out);
```

In `memorymigration/memory/generate_memory.c`, add the arena parameter to both definitions. For the first run, have `parse_schema` pass the arena through to its one `parse_struct` call, and replace the old fixed-array loop in `parse_struct` with `return false;`. This is a stub, not an attempt to read missing storage. Before building, fix the existing callers:

- In `test.cpp`, give each direct `parse_struct` or `parse_schema` test and the `ParsesStructText` helper an arena parameter or an arena initialized over local storage. If a helper returns a tree for the test to inspect, keep **the storage in the test**, not inside the helper. Change first-field assertions from `decl.fields[0].name` to `decl.first_field->name` after asserting both parse success and that `decl.first_field` is non-null. For the second field, check `decl.first_field->next` first. The direct `parse_field` tests stay as written.
- In `emit_struct`, replace the indexed field loop with `for (const FieldDecl *field = decl->first_field; field != NULL; field = field->next) { ... }` and use `field->name` and `field->type`. If you already wrote `emit_layout_tables`, make the same traversal change there. If you already wired `generate_memory_file`, initialize an arena over a separate backing buffer there and pass it into `parse_schema`; keep both buffers alive until all emitters finish.
- In `test.cpp`, replace `ParseGeneratedFields` and the two tests that use `SCHEMA_MAX_FIELDS` with the test below. Keeping `text` in the test lets you inspect the first and last names while their bytes are still alive. Its 4096 bytes of arena storage are a fixture's byte budget, not a grammar limit.

```c file:memorymigration/memory_test/test.cpp
// ... (keep the existing ParseStruct.ParseEveryField test)
TEST(ParseStruct, GrowsPastThePreviousFieldLimit)
{
    // The 33 short declarations and the two braces fit in this fixture's text buffer.
    char text[512];
    int used = snprintf(text, sizeof(text), "struct Big {");
    for (int i = 0; i < 33; ++i) {
        used += snprintf(text + used, sizeof(text) - used, " i32 f%d", i);
    }
    used += snprintf(text + used, sizeof(text) - used, " }");

    unsigned char bytes[4096];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    Parser p = {};
    parser_init(&p, text, (size_t)used);
    StructDecl decl = {};
    ASSERT_TRUE(parse_struct(&p, &arena, &decl));
    ASSERT_EQ(33u, decl.field_count);
    const FieldDecl *field = decl.first_field;
    ASSERT_NE(nullptr, field);
    EXPECT_TRUE(spelling_is(text, field->name, "f0"));
    for (size_t i = 1; i < decl.field_count; ++i) {
        field = field->next;
        ASSERT_NE(nullptr, field);
    }
    EXPECT_TRUE(spelling_is(text, field->name, "f32"));
    EXPECT_EQ(nullptr, field->next);
}
```

> [!failure] Red
> Build and run the existing one-field `ParseStruct` test with the stub. Expect failure on the parse assertion, not a missing `fields` member at compile time. A missing member means an indexed caller still needs the changes above.

> [!success] Green
> Keep the header checks and replace the stub tail of `parse_struct` with the field loop below. Run the one-field test, then the 33-field case and the earlier rejection cases.

```c file:memorymigration/memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    // ... (keep the takes for struct, the name, and the opening brace)
    out->field_count = 0;
    out->first_field = NULL;
    out->next = NULL;
    FieldDecl **append_at = &out->first_field;
    while (p->current.kind != TOK_RBRACE) {
        FieldDecl field = {0};
        if (!parse_field(p, &field)) {
            return false;
        }
        /* Allocate only after this field matches, then link it without moving earlier nodes. */
        FieldDecl *node = arena_alloc(arena, sizeof(*node), _Alignof(FieldDecl));
        if (node == NULL) {
            return false;
        }
        *node = field;
        *append_at = node;
        append_at = &node->next;
        ++out->field_count;
    }
    if (out->field_count == 0) {
        return false;
    }
    return take(p, TOK_RBRACE, NULL);
}
```

The first append writes `first_field`; the second writes the first node's `next`. The temporary `field` is not a list node: only the arena copy is linked. The example uses C99 syntax apart from `_Alignof`, which is C11. In the `memory` project, set **C/C++ → Language → C Language Standard** to **ISO C11**, as in [Step 05 §5](05-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API). If a C99 build can't use `_Alignof`, use an alignment primitive from that toolchain (for example, `__alignof__(FieldDecl)` on GCC). The test passes the backing array to `arena_init`; the allocator handles the alignment of each node. A direct `parse_struct` call writes into its caller's arena as it works. If it fails, discard the partial struct and reset the arena before trying again. The document entry point will handle that rollback for you in §2.

## 2. Return an ordered document and roll back on failure

Replace the `parse_schema` output type in `generate_memory.h` with the new `Schema` below (put its typedef after `StructDecl`). Keep `parse_struct` as the one-definition helper. Mark the new `parse_schema` as a stub returning `false` for the first run. Update previous file-level tests to use `Schema` and reach the first definition via `doc.first_struct`. A caller that still needs one struct, such as the scalar-only generator from 05b, should check `doc.struct_count == 1` and use `doc.first_struct`; don't silently ignore the remaining definitions.

```c file:memorymigration/memory/generate_memory.h
// ... (after StructDecl)
typedef struct {
    StructDecl *first_struct;
    size_t struct_count;
} Schema;

// ... (keep Parser and the other declarations)
bool parse_schema(const char *source, size_t length, Arena *arena, Schema *out);
```

Append to `memorymigration/memory_test/test.cpp` after the `ParseStruct` tests. The two different names let you detect a list accidentally built in reverse order. The `96` bytes used in the second test are an existing arena reservation, not part of the schema. The remaining `128` bytes hold one definition but not two on the x64 fixture, even after the nodes grow in §§3–4.

```c file:memorymigration/memory_test/test.cpp
// ... (keep the existing ParseStruct tests)
TEST(SchemaDocument, KeepsTwoDefinitionsInOrder)
{
    const char text[] = "struct Stats { i32 hp } struct Player { i32 ammo }";
    unsigned char bytes[1024];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    Schema doc = {};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, &arena, &doc));
    ASSERT_EQ(2u, doc.struct_count);
    const StructDecl *first = doc.first_struct;
    ASSERT_NE(nullptr, first);
    ASSERT_NE(nullptr, first->next);
    EXPECT_TRUE(spelling_is(text, first->name, "Stats"));
    EXPECT_TRUE(spelling_is(text, first->next->name, "Player"));
    EXPECT_EQ(1u, first->field_count);
    EXPECT_EQ(1u, first->next->field_count);
    EXPECT_EQ(nullptr, first->next->next);
}

TEST(SchemaDocument, RollsBackOnArenaExhaustion)
{
    const char text[] = "struct Stats { i32 hp } struct Player { i32 ammo }";
    alignas(8) unsigned char bytes[224];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    ASSERT_NE(nullptr, arena_alloc(&arena, 96, 1));
    const size_t before = arena.used;
    Schema doc = {.first_struct = nullptr, .struct_count = 99};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, &arena, &doc));
    EXPECT_EQ(before, arena.used);
    EXPECT_EQ(nullptr, doc.first_struct);
    EXPECT_EQ(99u, doc.struct_count);
}
```

> [!failure] Red
> Run `SchemaDocument.KeepsTwoDefinitionsInOrder` in Test Explorer. The stub returns `false`. Keep the exhaustion case for the next run; failure alone isn't enough to prove rollback.

> [!success] Green
> Replace the stub in `generate_memory.c` with the loop below. Run `SchemaDocument.*` and the earlier parser suites.

```c file:memorymigration/memory/generate_memory.c
bool parse_schema(const char *source, size_t length, Arena *arena, Schema *out)
{
    const size_t mark = arena->used;
    Schema doc = {0};
    StructDecl **append_at = &doc.first_struct;
    Parser p;
    parser_init(&p, source, length);
    if (p.current.kind == TOK_EOF) {
        return false;
    }
    while (p.current.kind != TOK_EOF) {
        StructDecl *node = arena_alloc(arena, sizeof(*node), _Alignof(StructDecl));
        if (node == NULL || !parse_struct(&p, arena, node)) {
            arena->used = mark;
            return false;
        }
        *append_at = node;
        append_at = &node->next;
        ++doc.struct_count;
    }
    /* Publish only a complete document. No caller can see a rolled-back node. */
    *out = doc;
    return true;
}
```

To see why rollback matters, temporarily remove only `arena->used = mark` and rerun `RollsBackOnArenaExhaustion`: the call still returns `false`, but the cursor assertion should fail. Restore it. If you change the node types later, choose an arena size that still permits some allocations before failure. For a syntax-failure variation, use a 1024-byte backing array but change `i32 ammo` in the second struct to `i23 ammo`; expect the same unchanged cursor and output.

## 3. Resolve names against completed definitions

Change the successful fixture's second definition to `struct Player { Stats stats }`. `Stats` isn't a new built-in keyword; it's the spelling of the earlier definition. `FieldDecl` should hold a `SCHEMA_STRUCT` tag and a pointer to that exact node. At this stage, definitions can refer **only to earlier completed definitions**, including through pointers later on. This intentionally rejects forward references and self-references.

In `generate_memory.h`, add `SCHEMA_STRUCT` to `SchemaType`, add `const struct StructDecl *record_type;` to `FieldDecl` after `name`, and add `const Schema *visible;` to `Parser` after `current`. In `parser_init`, set `p->visible = NULL` so direct helper tests still work. In `parse_schema`, set `p.visible = &doc` just after `parser_init`. Keep the append **after** `parse_struct` succeeds so that the current definition is never visible to its own fields.

Copy `KeepsTwoDefinitionsInOrder` to a new `SchemaDocument.ResolvesAnEarlierType` test. Change the fixture as above; after the existing assertions, assert `first->next->first_field` is non-null, then expect its `type` to be `SCHEMA_STRUCT` and its `record_type` to equal `first`.

> [!failure] Red
> `ResolvesAnEarlierType` stops at `ASSERT_TRUE`: `parse_field` knows only the two built-ins.

> [!success] Green
> In `generate_memory.c`, insert `find_struct` immediately before `parse_field`, and replace that function's type-selection block with the lookup below. Keep the two `take` calls for now.

```c file:memorymigration/memory/generate_memory.c
static const StructDecl *find_struct(const Parser *p, Token name)
{
    if (p->visible == NULL) {
        return NULL;
    }
    for (const StructDecl *s = p->visible->first_struct; s != NULL; s = s->next) {
        /* Compare source bytes, not token offsets: the two spellings live at different offsets. */
        if (s->name.length == name.length &&
            memcmp(p->lex.source + s->name.start, p->lex.source + name.start, name.length) == 0) {
            return s;
        }
    }
    return NULL;
}

bool parse_field(Parser *p, FieldDecl *out)
{
    if (p->current.kind != TOK_IDENTIFIER) {
        return false;
    }
    out->record_type = NULL;
    if (spelling_is(p->lex.source, p->current, "i32")) {
        out->type = SCHEMA_I32;
    } else if (spelling_is(p->lex.source, p->current, "u32")) {
        out->type = SCHEMA_U32;
    } else {
        const StructDecl *record = find_struct(p, p->current);
        if (record == NULL) {
            return false;
        }
        out->type = SCHEMA_STRUCT;
        out->record_type = record;
    }
    // ... (keep the takes for the type and field name)
}
```

Add `SchemaDocument.RejectsAForwardType`: swap the two definitions from `ResolvesAnEarlierType` and expect `false`. This should already pass. Then try `struct Stats { i32 hp } struct Stats { i32 ammo }` in `SchemaDocument.RejectsADuplicateDefinition`, also expecting `false`.

> [!failure] Red
> `RejectsADuplicateDefinition` gets `true`: both definitions parse, but publishing the second would make `Stats` ambiguous.

> [!success] Green
> In `parse_struct`, after the header checks and before the field loop, return `false` if `find_struct(p, out->name)` is non-null. Reject struct names spelled `i32` or `u32` in the same place so they cannot collide with the built-ins. Rerun `SchemaDocument.*`.

The built-ins are still a small fixed mapping to C types; user-defined names come from the ordered list, not a growing enum. If you add more built-ins, share the spelling lookup between `parse_field` and the struct-name check.

## 4. Recognize a pointer or a fixed array

The base type answers “what kind of value?” The **field form** answers “one value, one pointer, or a fixed array of values?” This subset deliberately avoids full C declarator syntax. Accept these forms and reject combinations like `Stats *targets[3]`:

```text
field = type_name name | type_name "*" name | type_name name "[" DECIMAL "]"
```

Add `FieldForm` with `FIELD_VALUE`, `FIELD_POINTER`, and `FIELD_ARRAY` to `generate_memory.h` before `FieldDecl`. Add `FieldForm form;` and `size_t element_count;` to `FieldDecl` before `next`; keep the count `0` unless the form is an array. For each case below, start in `test.cpp` by using the same setup as `ResolvesAnEarlierType`, but inspect the first field of the second definition only after parse success. Keep these as separate tests:

| Test in `SchemaDocument` | `Player` body | Expect |
| --- | --- | --- |
| `ParsesAPointer` | `Stats *target` | `type == SCHEMA_STRUCT`, `record_type == first`, `form == FIELD_POINTER` |
| `ParsesAFixedArray` | `i32 scores[3]` | `type == SCHEMA_I32`, `form == FIELD_ARRAY`, `element_count == 3` |
| `RejectsZeroLengthArray` | `i32 scores[0]` | `false` |
| `RejectsPointerArray` | `Stats *targets[3]` | `false` |
| `RejectsMissingArrayBracket` | `i32 scores[3` | `false` (the fixture still has the closing `}` of `Player`) |
| `RejectsOverflowingArrayCount` | `i32 scores[99999999999999999999999999999999]` | `false` on x64 |

> [!failure] Red (pointer)
> `ParsesAPointer` fails: the field-name `take` sees `*`, not an identifier.

> [!success] Green (pointer)
> In `parse_field`, immediately after the type `take`, set `out->form = take(p, TOK_STAR, NULL) ? FIELD_POINTER : FIELD_VALUE;` and `out->element_count = 0;`. Keep the name `take` after that. A missing `*` leaves `current` alone. Run the pointer test and earlier suites.

> [!failure] Red (array)
> Now run `ParsesAFixedArray`. The name parses, but `[` remains; the next call to `parse_field` tries to read it as a type.

> [!success] Green (array)
> After taking the name, look for `[`. If present, require a non-pointer field, a positive decimal count, and `]`. Leave a following field's type untouched when there is no bracket.

Add the helper before `parse_field` in `generate_memory.c` and keep `<stdint.h>` in its includes for `SIZE_MAX`. The decimal token already bounds the input: the helper never reads beyond that span. Before appending a digit, `count * 10 + digit` must fit in `size_t`: subtract the digit from the maximum first, then divide the remaining budget by ten. For a maximum of 255, prefix `25` followed by `5` fits; prefix `25` followed by `6` does not.

```c file:memorymigration/memory/generate_memory.c
static bool positive_count(const char *source, Token digits, size_t *out)
{
    size_t count = 0;
    for (size_t i = 0; i < digits.length; ++i) {
        /* The lexer already proved every byte in this span is a decimal digit. */
        const size_t digit = (size_t)(source[digits.start + i] - '0');
        const size_t largest_prefix = (SIZE_MAX - digit) / 10;
        if (count > largest_prefix) {
            return false;
        }
        count = count * 10 + digit;
    }
    if (count == 0) {
        return false;
    }
    *out = count;
    return true;
}

// ... (parse_field: keep the base-type lookup, type take, and optional star)
// Replace the final return take(p, TOK_IDENTIFIER, &out->name) with:
```

```c file:memorymigration/memory/generate_memory.c
    if (!take(p, TOK_IDENTIFIER, &out->name)) {
        return false;
    }
    if (!take(p, TOK_LBRACKET, NULL)) {
        return true;
    }
    if (out->form == FIELD_POINTER) {
        return false;
    }
    Token digits;
    if (!take(p, TOK_DECIMAL, &digits) ||
        !positive_count(p->lex.source, digits, &out->element_count) ||
        !take(p, TOK_RBRACKET, NULL)) {
        return false;
    }
    out->form = FIELD_ARRAY;
    return true;
```

Run all `SchemaDocument` tests. As a variation, try `Stats samples[2]`: predict whether its `record_type` or its form changes relative to `Stats stats`. Expect the same resolved node, form `FIELD_ARRAY`, count `2`. If the count test is green but the next field disappears, check which token is current immediately after consuming `]`.

## 5. Emit a C header and compile a caller

This checkpoint produces **type declarations only**, not the migration tables. The dependency order you enforced in §3 is already the order the C compiler needs: a `Stats` definition before a by-value `Stats` member in `Player`. See [C99 §6.7.2.1 and §6.7.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) for member types and pointer/array declarators. Use distinct, non-reserved C names in this fixture; checking every C identifier collision or whether an array fits the target's maximum object size is outside this lesson.

In `generate_memory.c`, keep `emit_struct`'s opening `fputs` and closing `fprintf`. Replace its field loop below. For a built-in, index `schema_types`; for a struct, print its resolved declaration name instead. Add `emit_schema_types` **after** `emit_struct`, and declare it inside the C linkage guards in `generate_memory.h`. With a parsed `Schema`, it writes all typedefs in order to a caller-owned file. Keep the layout emitter on the scalar path: if you already implemented `generate_memory_file`, have it reject anything other than exactly one definition containing only built-in `FIELD_VALUE` fields, before opening any outputs. A single struct with `i32 scores[3]` is not scalar-only. The fixture keeps names short enough for the `int` precision in `%.*s`, just like Step 05.

```c file:memorymigration/memory/generate_memory.c
    // ... (inside emit_struct, between the opening and closing lines)
    for (const FieldDecl *field = decl->first_field; field != NULL; field = field->next) {
        fputs("    ", out);
        if (field->type == SCHEMA_STRUCT) {
            const Token type_name = field->record_type->name;
            fprintf(out, "%.*s", (int)type_name.length, source + type_name.start);
        } else {
            fputs(schema_types[field->type].c_type, out);
        }
        fprintf(out, " %s%.*s", field->form == FIELD_POINTER ? "*" : "",
                (int)field->name.length, source + field->name.start);
        if (field->form == FIELD_ARRAY) {
            fprintf(out, "[%zu]", field->element_count);
        }
        fputs(";\n", out);
    }
    // ... (keep the closing fprintf)
```

```c file:memorymigration/memory/generate_memory.c
// ... (after emit_struct)
void emit_schema_types(FILE *out, const char *source, const Schema *doc)
{
    fputs("#ifndef SCHEMA_TYPES_CHECK_H\n#define SCHEMA_TYPES_CHECK_H\n#include <stdint.h>\n\n", out);
    for (const StructDecl *decl = doc->first_struct; decl != NULL; decl = decl->next) {
        emit_struct(out, source, decl);
    }
    fputs("#endif\n", out);
}
```

Append this acceptance test to `test.cpp`. It uses the same fixture across parsing, emission, and compilation. For this test's working directory, run the executable from the prompt below rather than Test Explorer.

```c file:memorymigration/memory_test/test.cpp
// ... (after the SchemaDocument parser tests)
TEST(SchemaDocument, WritesTypeHeader)
{
    const char text[] = "struct Stats { i32 hp } "
                        "struct Player { Stats stats i32 scores[3] Stats *target }";
    unsigned char bytes[4096];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    Schema doc = {};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, &arena, &doc));
    FILE *out = fopen("build/schema_types_check.h", "wb");
    ASSERT_NE(nullptr, out) << "Run from memory_test after creating build";
    emit_schema_types(out, text, &doc);
    EXPECT_EQ(0, ferror(out));
    EXPECT_EQ(0, fclose(out));
}
```

Create `memorymigration/memory_test/fixtures/schema_types_smoke.c`; don't add it to the Visual Studio project. Compile it after the test generates the header. Give the pointer a target only for the lifetime of this program: it is a check of the C type, not a persistent reference.

```c file:memorymigration/memory_test/fixtures/schema_types_smoke.c
#include "schema_types_check.h"
#include <stdio.h>

int main(void)
{
    Stats target = {.hp = 17};
    Player player = {.stats = {.hp = 37}, .scores = {10, 20, 30}, .target = &target};
    printf("%d %d %d\n", (int)player.stats.hp, (int)player.scores[2], (int)player.target->hp);
    return 0;
}
```

Build **Debug | x64**. From `memorymigration\memory_test` in the x64 Native Tools Command Prompt, run the following. Stop if a command fails so you don't compile or run stale output. Skip `mkdir` if the folder already exists.

```cmd
mkdir build
..\x64\Debug\memory_test.exe --gtest_filter=SchemaDocument.WritesTypeHeader
cl /nologo /TC /std:c11 /Ibuild fixtures\schema_types_smoke.c /Fobuild\ /Fe:build\schema_types_smoke.exe
build\schema_types_smoke.exe
```

Expect one passing test and then `37 30 17`. If the compiler can't find the header, check that the test wrote `memory_test\build\schema_types_check.h` and you're still in `memory_test`. If it cannot name `Stats`, inspect the order of the typedefs in that header. If `scores[2]` isn't a valid access, inspect the generated member declaration: it should read `int32_t scores[3];`.

**Move on when** the document tests pass and the C caller compiles. This proves that an arena-backed document can drive C declaration emission. It does **not** make every parsed struct a region or every field migratable. Keep the scalar fixtures for [Step 06](06-dll-migration-tutorial.md). Before enabling these types in `memory_layout.inc`, choose the root region explicitly and describe nested fields and array counts/strides. Follow [Step 07](07-array-migration-tutorial.md) for the first array copy rule.

## Next checkpoint: Convert a pointer to an offset during migration

Treat a persistent pointer as a **reference to fix up**, not as a scalar `CopyOp`. First validate that the source pointer names a supported target in the source block. Then convert it to a **byte offset from the source block base**. After placing the target object in the destination, map that source offset to the target's **destination block offset**. The offset of the pointer *field* tells you where to read or write the reference; it is not the offset of the object it points to.

For the first test, let `Player.target` point to a `Stats` at source byte `64` (`0x40`), and place that same logical `Stats` at destination byte `80` (`0x50`). Put a different `Stats` sentinel at destination byte `64`, so reusing the source offset would pick the wrong object. Expect the fixup to record `64 → 80`, and verify that the destination's `target` resolves to the `Stats` at byte `80`, not the sentinel. A change of block base alone needs rebasing; a change of target placement also needs this remap.

If the destination stores an offset reference, write `80` in its declared offset format. If the destination field is still declared `Stats *`, use the mapped offset to construct a destination pointer and write that pointer; don't write integer bytes into a pointer field. Handle null separately. For the first fixture, accept only known object starts, and reject unsupported external, interior, or unmapped targets before publishing the candidate. Don't subtract an arbitrary pointer from the block base to try to validate it. This fixup is a future migration test, not part of the generated-header smoke test above.
