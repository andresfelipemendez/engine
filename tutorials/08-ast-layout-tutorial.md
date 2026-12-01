# 08 · From lexer tokens to a C struct AST and memory layout (optional)

> [!info] What you'll accomplish
> 🌿 **Represent** struct declarations and linked fields in an AST.
>
> 📏 **Compute** member offsets and compare the result with the compiler.

From the repository root, open `memorymigration/memorymigration.slnx` and select **Debug | x64**. For the parser sketch, use the [Step 04 scanner](04-lexer-tutorial.md) with `struct` and braces from [Step 05 §2](05-c-codegen-tutorial.md#2.%20Teach%20the%20lexer%20just%20three%20new%20tokens), and revisit [Step 03 arena alignment](03-arena-tutorial.md). For the runnable checkpoint, you only need the `Record` fixture in §1 and the Google Test cases in §5; you can skip the parser sketch in §§2–3. Keep test-only files in `memorymigration/memory_test/`.

**Where this fits in migration.** The main path in [Step 05](05-c-codegen-tutorial.md) asks the compiler for `offsetof` and `sizeof`; the host doesn't implement the compiler's layout rules. This optional detour lets you predict those numbers yourself. First parse a small C declaration into an abstract syntax tree (AST), a structured description of its declarations. Then compute its layout under one target's rules and compare with the compiler. If parsing and layout disagree, neither lesson changes what the runtime host reads from a DLL. Work through one struct first; the parser snippets are a sketch, not a complete C parser.

## 1. Pick a tiny grammar and an expected result

Start with tagged struct definitions containing one or more named fields of type `char`, `int`, or `double`. For now, require one field per declaration. No typedefs, pointers, arrays, bit-fields, or packing directives yet. Save this fixture under `memorymigration/memory_test/fixtures/`:

```c file:memorymigration/memory_test/fixtures/record_fixture.h
struct Record {
    char tag;
    int count;
    double value;
    char end;
};
```

Describe that subset as a grammar. A quoted word or punctuation mark below corresponds to one token from the lexer:

```text
file       = struct_def* EOF
struct_def = "struct" IDENTIFIER "{" field+ "}" ";"
field      = builtin_type IDENTIFIER ";"
builtin_type = "char" | "int" | "double"
```

Reuse the lexer from `memory.lib` without changing it or making a copy. The scanner reports `char` and `double` as identifiers, so this optional parser checks their spelling in the type position. `int` already has `TOK_KW_INT`. If your lexer setup is uncertain, run `Lexer.ScansAStructHeaderAndBraces` from Step 05 §2 in Test Explorer. It checks that the lexer reads the same `struct`–name–`{` prefix used by `Record`.

When the parser is eventually wired to a caller that prints the AST, the target output looks like this (the sketch below doesn't print it):

```text
Struct Record
  Field tag: char
  Field count: int
  Field value: double
  Field end: char
```

There are deliberately no byte offsets in that output yet. The source token for `count` has an offset **in the header text**. The field `count` will later get a different offset **in an instance of `struct Record`**.

## 2. Decide what the AST stores

Keep the parser sketch in `memorymigration/memory_test/fixtures/ast_example.c`, next to the fixture. Leave it out of the build until you give it a caller. Reuse the `Token` type and `Arena` from `memory/`. Here, a name token is a compact reference back to the original source bytes. An arena-allocated linked list is a simple first choice: you can add fields without knowing how many are coming, and you can keep them in declaration order.

```c file:memorymigration/memory_test/fixtures/ast_example.c
#include "lexer.h"
#include "arena.h"
#include <stdbool.h>
#include <string.h>

typedef enum {
    TYPE_CHAR, TYPE_INT, TYPE_DOUBLE
} TypeKind;

typedef struct FieldDecl {
    TypeKind type;
    Token name;
    struct FieldDecl *next;
} FieldDecl;

typedef struct StructDecl {
    Token tag;
    FieldDecl *first_field;
    struct StructDecl *next;
} StructDecl;
```

![The parser follows Record’s field nodes in declaration order; none of the links are byte offsets within Record.](diagrams/ast-structure.svg)

Trace `first_field` and `next` to find `count`. What can the parser tell you about it before any layout calculation? Use §5's `MemberLayout.PadsBeforeAnInt` to check the separate prediction about its byte offset.

The links aren't the layout of the described C structs: they are just how your **parser's own objects** are organized. Keep the file buffer alive so you can print a name with `fwrite(source + name.start, 1, name.length, stdout)`.

## 3. Build one node at a time with one lookahead token

A parser often needs to look before consuming. For example, when reading a struct body, `}` means “there are no more fields.” Keep one current token in the parser. `take` advances only when that token is the kind you expected.

```c file:memorymigration/memory_test/fixtures/ast_example.c
// ... (your existing TypeKind, FieldDecl, and StructDecl declarations)

/* These examples use lexer.h and arena.h from the earlier tutorials. */
typedef struct {
    Lexer lex;
    Token current;
    Arena *arena;
} Parser;

static int take(Parser *p, TokenKind kind, Token *out)
{
    if (p->current.kind != kind) {
        return 0;
    }
    if (out != NULL) {
        *out = p->current;
    }
    p->current = lexer_next(&p->lex);
    return 1;
}
```

Initialize `Parser p = {0};`, set `p.lex` to a fresh lexer over your source, set `p.arena = &arena`, and then call `p.current = lexer_next(&p.lex);` **once** before parsing. From then on, `take` is what advances through the input.

Each grammar rule can be a function. Here's the field rule. Notice that it validates the tokens before it allocates the node:

```c file:memorymigration/memory_test/fixtures/ast_example.c
// ... (your existing Parser type and take helper)

static bool is_type_word(const Parser *p, const char *word)
{
    const size_t length = strlen(word);
    return p->current.kind == TOK_IDENTIFIER && p->current.length == length &&
           memcmp(p->lex.source + p->current.start, word, length) == 0;
}

static FieldDecl *parse_field(Parser *p)
{
    TypeKind type;
    if (take(p, TOK_KW_INT, NULL)) {
        type = TYPE_INT;
    } else if (is_type_word(p, "char")) {
        type = TYPE_CHAR;
        take(p, TOK_IDENTIFIER, NULL);
    } else if (is_type_word(p, "double")) {
        type = TYPE_DOUBLE;
        take(p, TOK_IDENTIFIER, NULL);
    } else {
        return NULL;
    }

    Token name;
    if (!take(p, TOK_IDENTIFIER, &name) ||
        !take(p, TOK_SEMICOLON, NULL)) {
        return NULL;
    }

    /* Allocate only after the field syntax matches; malformed input gets no node. */
    FieldDecl *field = arena_alloc(p->arena, sizeof(*field), _Alignof(FieldDecl));
    if (field == NULL) {
        return NULL;
    }
    *field = (FieldDecl){
        .type = type,
        .name = name,
        .next = NULL,
    };
    return field;
}
```

Trace `parse_field` on `int count;`: after `take(TOK_KW_INT)` the current token is `count`, and after `take(TOK_IDENTIFIER)` it's `;`. On `int count` without the semicolon, the final `take` sees EOF instead of `;`, so the field rule returns `NULL` without allocating. That is the first rejection to test if you wire this sketch to a caller. Later, report the expected token and distinguish allocation failure from syntax errors.

Start `parse_struct` with **one** call to `parse_field` between the braces. Test `struct Record { char tag; };` and check that the node name is `tag` and its `next` is null. Then add `int count;` before `}` and require `tag` followed by `count`. The one-field version fails on the second field. Generalize only then, using this sequence:

1. Take `TOK_KW_STRUCT`, the tag identifier, and `TOK_LBRACE`.
2. Read fields until the current token is `TOK_RBRACE`. For each field, call `parse_field`; **stop if it fails**, including on unexpected EOF. Append each node at the tail, not the head, or you'll reverse the declaration order and compute the wrong layout.
3. Reject an empty body for this subset. Take `TOK_RBRACE` and then `TOK_SEMICOLON`.
4. Allocate a `StructDecl` and store the tag and the field list. At file scope, call `parse_struct` repeatedly until EOF and append each result to a struct list. Don't continue after a rule fails in this initial version.

One way to append without a special case for the first field uses a pointer to the link where the next field goes:

```c file:memorymigration/memory_test/fixtures/ast_example.c
static StructDecl *parse_struct(Parser *p)
{
    // ... (read struct, the tag, and the opening brace)

    FieldDecl *first = NULL;
    FieldDecl **link = &first;

    while (p->current.kind != TOK_RBRACE) {
        FieldDecl *field = parse_field(p);
        if (field == NULL) {
            return NULL;
        }
        /* Write the tail link and advance it without reversing declaration order. */
        *link = field;
        link = &field->next;
    }

    // ... (check the closing brace and semicolon and return the StructDecl)
}
```

`link` begins by referring to `first`. After the first append, it refers to the first field's `next`. Draw those two states if the double pointer feels unfamiliar. A regular `first` and `last` pair works too.

## 4. Compute layout in a second pass

Pick a target. For this exercise, use **MSVC x64 with default packing**. Microsoft's [x64 type and storage layout rules](https://learn.microsoft.com/en-us/cpp/build/x64-software-conventions#x64-type-and-storage-layout) give the member alignments and aggregate padding rules for that target. You can get the size and natural alignment of `char`, `int`, and `double` from `sizeof` and `_Alignof` **if your parser is compiled for the same target**. `_Alignof` is C11; if you compile the optional `ast_example.c` with MSVC, use `/TC /std:c11` and the existing `memory/` include path. If you want your tool to analyze another target, pass it that target's type layout information instead of using the tool's own `sizeof`.

Start with `cursor = 0` and `struct_alignment = 1`. For each field, in declaration order:

1. Look up its `size` and `alignment` from its type.
2. Round `cursor` up to a multiple of the field's alignment. That is the **field offset**.
3. Advance `cursor` to `field_offset + size`.
4. Track the largest alignment of any field.

Finally, round the cursor up to the struct's alignment to get the **struct size**. That trailing padding makes the next element in an array of these structs start at a correctly aligned address. Divide the cursor by the alignment and keep the remainder. For example, cursor `17` is one byte past the eight-byte boundary at `16`, so add `8 - 1 = 7` bytes to land at `24`. If the remainder is already zero, add nothing. Check for overflow before adding padding or field size in a general layout pass.

For `Record`, under the stated target and packing:

| Field | Size | Alignment | Offset | Padding before |
| --- | ---: | ---: | ---: | ---: |
| `tag` | 1 | 1 | 0 | 0 |
| `count` | 4 | 4 | 4 | 3 |
| `value` | 8 | 8 | 8 | 0 |
| `end` | 1 | 1 | 16 | 0 |

The cursor ends at 17. The struct has alignment 8, so its size is **24 bytes**, including 7 bytes of tail padding. If you later inspect an actual `Record` object, the address of a field is the object's byte address plus that field's offset. **No runtime address exists just because you parsed a declaration.**

Store this separately from the AST at first. For example, a layout record can point to its `StructDecl`, store the total size and alignment, and have one `{field, offset, size, alignment}` result per field. Later, this also gives you a place to store layouts for the same AST under different targets or packing rules.

## 5. Make the layout rule pass two compiler checks

Before walking an AST, test the rule for **placing one member**. In `memorymigration/memory_test/fixtures/member_layout.c`, add this compiling stub. Add the file to the Google Test project as an Existing Item; set its file properties to compile as C (`/TC`, **ISO C11** on MSVC) and **Not Using Precompiled Headers**. Here `cursor` is the end of the preceding member and `alignment` is a known nonzero target alignment. The C++ test calls the C function through the `extern "C"` declaration; it doesn't compile the parser sketch.

```c file:memorymigration/memory_test/fixtures/member_layout.c
#include <stddef.h>

size_t member_offset(size_t cursor, size_t alignment)
{
    (void)cursor;
    (void)alignment;
    return (size_t)-1;
}
```

Create `memorymigration/memory_test/layout_test.cpp` and add it to the existing Google Test project so Test Explorer can discover the new cases:

```c file:memorymigration/memory_test/layout_test.cpp
#include "pch.h"
#include <stddef.h>
extern "C" size_t member_offset(size_t, size_t);

struct OneMember { char tag; };

TEST(MemberLayout, PlacesFirstMemberAtZero)
{
    EXPECT_EQ(offsetof(OneMember, tag), member_offset(0, alignof(char)));
}
```

> [!failure] Red
> Run `MemberLayout.PlacesFirstMemberAtZero`: the stub returns `(size_t)-1`.

> [!success] Green
> In `member_offset`, keep `(void)alignment;` and replace the rest of the body with `return cursor;`. Rerun the case. At the start of this struct there is no padding.

Now append a second case with a member that cannot start immediately after the preceding byte:

```c file:memorymigration/memory_test/layout_test.cpp
// ... (your existing MemberLayout.PlacesFirstMemberAtZero test)

struct TwoMembers { char tag; int count; };

TEST(MemberLayout, PadsBeforeAnInt)
{
    EXPECT_EQ(offsetof(TwoMembers, count), member_offset(sizeof(char), alignof(int)));
}
```

> [!failure] Red
> The helper gives offset 1, while MSVC x64 puts `count` at offset 4.

> [!success] Green
> Replace the body with the padding calculation below. This helper is for the small test inputs; validate overflow and alignment before applying it to a general layout.

```c file:memorymigration/memory_test/fixtures/member_layout.c
size_t member_offset(size_t cursor, size_t alignment)
{
    /* A cursor already on a boundary needs zero padding. */
    const size_t remainder = cursor % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }
    const size_t aligned_offset = cursor + padding;
    return aligned_offset;
}
```

Run both `MemberLayout` cases. They should pass. Now append one `Record` test to compare the full calculation from §4 with the compiler. Include `"fixtures/record_fixture.h"` beside the other includes at the top of `layout_test.cpp` so the compiler test uses the same `Record` definition as §1. Use four explicit calls instead of walking the AST yet:

```c file:memorymigration/memory_test/layout_test.cpp
// ... (your existing MemberLayout.PadsBeforeAnInt test; keep the fixture include at the top)

TEST(MemberLayout, MatchesRecordIncludingTailPadding)
{
    const size_t tag = member_offset(0, alignof(char));
    const size_t after_tag = tag + sizeof(char);
    const size_t count = member_offset(after_tag, alignof(int));
    const size_t after_count = count + sizeof(int);
    const size_t value = member_offset(after_count, alignof(double));
    const size_t after_value = value + sizeof(double);
    const size_t end = member_offset(after_value, alignof(char));
    EXPECT_EQ(offsetof(Record, tag), tag);
    EXPECT_EQ(offsetof(Record, count), count);
    EXPECT_EQ(offsetof(Record, value), value);
    EXPECT_EQ(offsetof(Record, end), end);
    /* Array stride includes tail padding; the last field ends at byte 17. */
    const size_t after_last_member = end + sizeof(char);
    const size_t record_stride = member_offset(after_last_member, alignof(Record));
    EXPECT_EQ(sizeof(Record), record_stride);
}
```

Build **Debug | x64** and run the `MemberLayout` group in Test Explorer. Expect three passes. If `member_offset` is unresolved at link time, check that `member_layout.c` is in the test project as a C file and that the test declaration still says `extern "C"`. If the exact offsets differ, check the target and packing before changing the rule. **Predict, then verify:** if you compared `after_last_member` directly with `sizeof(Record)`, would the member offsets already being correct make that check pass? Try it: it fails with 17 versus 24. Restore the round-up and rerun. This is the same remainder rule from Step 03, applied to a struct's array stride rather than an arena cursor. The compiler is the independent check, not a second copy of your algorithm.

**What to add next:** Try fixed-size arrays, then pointers, then fields that are another previously defined struct. At that point, you'll want a type representation richer than the three-value `TypeKind` and a lookup table for struct tags. Treat `#pragma pack`, explicit alignment, unions, and bit-fields as later features; don't silently claim correct offsets for input that uses rules you haven't modeled. If you plan to migrate memory between struct versions, record the layout for **each version separately**—matching field names do not imply matching offsets.

Return to the main path at [05 · The `.mem` code generator](05-c-codegen-tutorial.md).
