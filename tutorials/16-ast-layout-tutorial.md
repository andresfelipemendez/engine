# 16 · From lexer tokens to a C struct AST and memory layout (optional)

> [!info] What you'll accomplish
> 🌿 **Represent** struct declarations and linked fields in an AST.
>
> 📏 **Compute** member offsets and compare the result with the compiler.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md): `build.exe` (Windows) or `./build` (POSIX) compiles and runs the C99 test program from the lists in `memorymigration/memory/builder.c`. Revisit [Lesson 02's arena alignment](02-arena-tutorial.md#4.%20Align%20the%20address%2C%20including%20the%20padding%20in%20the%20fit%20check): §5 reuses its remainder rule. For the parser sketch, use the [Lesson 12 scanner](12-lexer-tutorial.md) with `struct` and braces from [Lesson 13 §2](13-c-codegen-tutorial.md#2.%20Teach%20the%20lexer%20just%20three%20new%20tokens) and the `Parser`, `parser_init`, `take`, and `spelling_is` from [Lesson 13 §§3.3–3.5](13-c-codegen-tutorial.md#3.3%20%60parser_init%60:%20load%20the%20first%20token). For the runnable checkpoint, you only need the `Record` fixture in §1 and the tests in §5; you can skip the parser sketch in §§2–3. `member_offset` is library code, so it goes in `memorymigration/memory/`; keep the fixtures and tests in `memorymigration/memory_test/`. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on POSIX in any terminal with `cc`.

**Where this fits in migration.** The main path in [Lesson 13](13-c-codegen-tutorial.md) asks the compiler for `offsetof` and `sizeof`; the host doesn't implement the compiler's layout rules. This optional detour lets you predict those numbers yourself. First parse a small C declaration into an abstract syntax tree (AST), a structured description of its declarations. Then compute its layout under one target's rules and compare with the compiler. If parsing and layout disagree, neither lesson changes what the runtime host reads from a DLL. Work through one struct first; the parser snippets are a sketch, not a complete C parser.

> [!note] Porting from the Google Test version
> Skip this box if you haven't done this lesson before. Your checkout has no `member_layout.c` and no `MemberLayout` tests yet, so you're starting fresh.
>
> If you finished it under Google Test, you have `memorymigration/memory/member_layout.h` and `member_layout.c`, `memorymigration/memory_test/fixtures/record_fixture.h`, and three tests in `memorymigration/memory_test/layout_test.cpp`: `MemberLayout.PlacesFirstMemberAtZero`, `PadsBeforeAnInt`, and `MatchesRecordIncludingTailPadding`.
>
> 1. `git mv memorymigration/memory_test/layout_test.cpp memorymigration/memory_test/layout_test.c`. Replace `#include "pch.h"` with `#include "utest.h"` and change each `TEST(` to `UTEST(`.
> 2. C has no `alignof` operator, and C99 has no `_Alignof`. Replace each `alignof(T)` with the probe from §5 (`offsetof(IntAlignProbe, value)` and so on).
> 3. In C a struct tag is not a type name. Write `struct Record` in `offsetof` and `sizeof`, and give `OneMember` and `TwoMembers` a `typedef`, as §5 shows.
> 4. Delete the `#ifdef __cplusplus` / `extern "C"` blocks from `member_layout.h`. Tests are C now. `member_layout.c` doesn't change.
> 5. The tests use no `malloc`, so nothing moves to the test arena.
> 6. Add the files to `builder.c` as in §5, rerun `build.bat` (POSIX: `./build.sh`), then run `out\memory_test.exe --filter=MemberLayout.*` (POSIX: `out/memory_test '--filter=MemberLayout.*'`). Expect `[  PASSED  ] 3 tests.`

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

Reuse the lexer in `memorymigration/memory/lexer.c` without changing it or making a copy. The scanner reports `char` and `double` as identifiers, so this optional parser checks their spelling in the type position. `int` already has `TOK_KW_INT`. If your lexer setup is uncertain, run `out\memory_test.exe --filter=Lexer.ScansAStructHeaderAndBraces` (POSIX: `out/memory_test '--filter=Lexer.ScansAStructHeaderAndBraces'`), the test from Lesson 13 §2. It checks that the lexer reads the same `struct`–name–`{` prefix used by `Record`.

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

Keep the parser sketch in `memorymigration/memory_test/fixtures/ast_example.c`, next to the fixture. Don't add it to `TEST_SOURCES` until you give it a caller and tests. Include `generate_memory.h` from Lesson 13: it already brings in `Token`, `Lexer`, and `Arena`, and it declares the `Parser`, `parser_init`, `take`, and `spelling_is` you built there. That header also declares the `.mem` parser's `FieldDecl`, `StructDecl`, and `parse_field`, so this sketch gives its C-header nodes and rules a `C`/`c_` prefix. Here, a name token is a compact reference back to the original source bytes. An arena-allocated linked list is a simple first choice: you can add fields without knowing how many are coming, and you can keep them in declaration order.

```c file:memorymigration/memory_test/fixtures/ast_example.c
/* Parser, parser_init, take, and spelling_is from Lesson 13; also lexer.h and arena.h. */
#include "generate_memory.h"
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    C_TYPE_CHAR, C_TYPE_INT, C_TYPE_DOUBLE
} CTypeKind;

typedef struct CFieldDecl {
    CTypeKind type;
    Token name;
    struct CFieldDecl *next;
} CFieldDecl;

typedef struct CStructDecl {
    Token tag;
    CFieldDecl *first_field;
    struct CStructDecl *next;
} CStructDecl;
```

![The parser follows Record’s field nodes in declaration order; none of the links are byte offsets within Record.](diagrams/ast-structure.svg)

Trace `first_field` and `next` to find `count`. What can the parser tell you about it before any layout calculation? Use §5's `MemberLayout.PadsBeforeAnInt` to check the separate prediction about its byte offset.

The links aren't the layout of the described C structs: they are just how your **parser's own objects** are organized. A `Token` holds only `start` and `length`, so keep the source text alive as long as the AST. When you wire a caller, give the parser the fixture's text as a string literal in the test, or read `record_fixture.h` into an arena buffer with Lesson 01's `open_file` and `read_file`; don't use `fopen`. Then print a name with `printf("%.*s", (int)name.length, source + name.start)`.

## 3. Build one node at a time with one lookahead token

A parser often needs to look before consuming. For example, when reading a struct body, `}` means “there are no more fields.” Lesson 13's `Parser` keeps one current token, and its `take` advances only when that token is the kind you expected. Reuse both rather than writing a second copy.

Call `parser_init(&p, source, length)` **once** before parsing; it loads the first token. From then on, `take` is what advances through the input. The `.mem` `Parser` has no arena field, so pass the `Arena *` to each rule that allocates, as `parse_struct` does in Lesson 13.

Each grammar rule can be a function. Here's the field rule. Notice that it validates the tokens before it allocates the node. Lesson 13's `parse_field` keeps the `.mem` rule; this one is `c_parse_field`:

```c file:memorymigration/memory_test/fixtures/ast_example.c
// ... (your existing CTypeKind, CFieldDecl, and CStructDecl declarations)

/* C99 has no _Alignof; the offset of a member placed after one char is its alignment. */
typedef struct {
    char c;
    CFieldDecl field;
} CFieldDeclAlignProbe;

bool c_parse_field(Parser *p, Arena *arena, CFieldDecl **out)
{
    CTypeKind type;
    if (take(p, TOK_KW_INT, NULL)) {
        type = C_TYPE_INT;
    } else if (spelling_is(p->lex.source, p->current, "char")) {
        type = C_TYPE_CHAR;
        take(p, TOK_IDENTIFIER, NULL);
    } else if (spelling_is(p->lex.source, p->current, "double")) {
        type = C_TYPE_DOUBLE;
        take(p, TOK_IDENTIFIER, NULL);
    } else {
        return false;
    }

    Token name;
    if (!take(p, TOK_IDENTIFIER, &name) ||
        !take(p, TOK_SEMICOLON, NULL)) {
        return false;
    }

    /* Allocate only after the field syntax matches; malformed input gets no node. */
    CFieldDecl *field = arena_alloc(arena, sizeof(*field),
                                    offsetof(CFieldDeclAlignProbe, field));
    if (field == NULL) {
        return false;
    }
    *field = (CFieldDecl){
        .type = type,
        .name = name,
        .next = NULL,
    };
    *out = field;
    return true;
}
```

`offsetof(CFieldDeclAlignProbe, field)` is a C99 way to ask for an alignment: mainstream ABIs, including MSVC x64 and the x86-64 System V and AArch64 ABIs used on Linux and macOS, place `field` at the first suitably aligned offset after one `char`, so that offset is the member alignment. In C11, `_Alignof(CFieldDecl)` gives the same number for this struct; with MSVC you can also write `__alignof(CFieldDecl)`. Keep the probe: these lessons are C99, and clang's `-std=c99 -pedantic` warns about `_Alignof`.

Trace `c_parse_field` on `int count;`: after `take(TOK_KW_INT)` the current token is `count`, and after `take(TOK_IDENTIFIER)` it's `;`. On `int count` without the semicolon, the final `take` sees EOF instead of `;`, so the field rule returns `false` without allocating. That is the first rejection to test if you wire this sketch to a caller. Later, report the expected token and distinguish allocation failure from syntax errors.

Start `c_parse_struct` with **one** call to `c_parse_field` between the braces. Test `struct Record { char tag; };` and check that the node name is `tag` and its `next` is null. Then add `int count;` before `}` and require `tag` followed by `count`. The one-field version fails on the second field. Generalize only then, using this sequence:

1. Take `TOK_KW_STRUCT`, the tag identifier, and `TOK_LBRACE`.
2. Read fields until the current token is `TOK_RBRACE`. For each field, call `c_parse_field`; **stop if it fails**, including on unexpected EOF. Append each node at the tail, not the head, or you'll reverse the declaration order and compute the wrong layout.
3. Reject an empty body for this subset. Take `TOK_RBRACE` and then `TOK_SEMICOLON`.
4. Allocate a `CStructDecl` and store the tag and the field list. At file scope, call `c_parse_struct` repeatedly until EOF and append each result to a struct list. Don't continue after a rule fails in this initial version.

One way to append without a special case for the first field uses a pointer to the link where the next field goes:

```c file:memorymigration/memory_test/fixtures/ast_example.c
bool c_parse_struct(Parser *p, Arena *arena, CStructDecl **out)
{
    // ... (read struct, the tag, and the opening brace)

    CFieldDecl *first = NULL;
    CFieldDecl **link = &first;

    while (p->current.kind != TOK_RBRACE) {
        CFieldDecl *field = NULL;
        if (!c_parse_field(p, arena, &field)) {
            return false;
        }
        /* Write the tail link and advance it without reversing declaration order. */
        *link = field;
        link = &field->next;
    }

    // ... (check the closing brace and semicolon, allocate the CStructDecl, and set *out)
}
```

`link` begins by referring to `first`. After the first append, it refers to the first field's `next`. Draw those two states if the double pointer feels unfamiliar. A regular `first` and `last` pair works too.

To check that the sketch still compiles against your current `generate_memory.h`, compile it on its own without linking. The output goes to `out/`, like every other build product:

```bat
cl /nologo /std:c11 /W4 /c /I memorymigration\memory /Fo:out\ast_example.obj memorymigration\memory_test\fixtures\ast_example.c
```

```sh
cc -std=c99 -Wall -Wextra -pedantic -c -I memorymigration/memory -o out/ast_example.o memorymigration/memory_test/fixtures/ast_example.c
```

Expect no warnings or errors (`cl` echoes only the file name). `error: unknown type name 'Parser'` means `generate_memory.h` isn't found or doesn't declare `Parser` yet: check the `-I` path and Lesson 13 §3.3.

## 4. Compute layout in a second pass

Pick a target. For this exercise, use **MSVC x64 with default packing**. Microsoft's [x64 type and storage layout rules](https://learn.microsoft.com/en-us/cpp/build/x64-software-conventions#x64-type-and-storage-layout) give the member alignments and aggregate padding rules for that target. The x86-64 System V and AArch64 ABIs used on Linux and macOS give `char`, `int`, and `double` the same sizes and alignments, so `Record` gets the same numbers there. You can get the size and natural alignment of `char`, `int`, and `double` from `sizeof` and an alignment query **if your parser is compiled for the same target**. In C99, use the probe pattern from §3: declare `typedef struct { char c; double value; } DoubleAlignProbe;` and read `offsetof(DoubleAlignProbe, value)`. In C11, write `_Alignof(double)`; with MSVC, `__alignof(double)` also works. If you want your tool to analyze another target, pass it that target's type layout information instead of using the tool's own `sizeof`.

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

Store this separately from the AST at first. For example, a layout record can point to its `CStructDecl`, store the total size and alignment, and have one `{field, offset, size, alignment}` result per field. Later, this also gives you a place to store layouts for the same AST under different targets or packing rules.

## 5. Make the layout rule pass two compiler checks

Before walking an AST, test the rule for **placing one member**. `member_offset` is code under test, so it goes in the library with the other implementation sources, not in `memory_test/`. Here `cursor` is the end of the preceding member and `alignment` is a known nonzero target alignment. The function needs only `<stddef.h>`.

Create `memorymigration/memory/member_layout.h`:

```c file:memorymigration/memory/member_layout.h
#ifndef MEMBER_LAYOUT_H
#define MEMBER_LAYOUT_H

#include <stddef.h>

size_t member_offset(size_t cursor, size_t alignment);

#endif /* MEMBER_LAYOUT_H */
```

Start the source file with a compiling stub:

```c file:memorymigration/memory/member_layout.c
#include "member_layout.h"

size_t member_offset(size_t cursor, size_t alignment)
{
    (void)cursor;
    (void)alignment;
    return (size_t)-1;
}
```

Create `memorymigration/memory_test/layout_test.c`. It doesn't compile the parser sketch. C has no `alignof` operator and C99 has no `_Alignof`, so each alignment comes from a probe struct, the same pattern as `CFieldDeclAlignProbe` in §3:

```c file:memorymigration/memory_test/layout_test.c
#include "utest.h"
#include "member_layout.h"
#include <stddef.h>

/* C99 has no _Alignof: a member placed right after one char starts at its alignment. */
typedef struct { char c; char value; } CharAlignProbe;

typedef struct { char tag; } OneMember;

UTEST(MemberLayout, PlacesFirstMemberAtZero)
{
    const size_t char_alignment = offsetof(CharAlignProbe, value);
    EXPECT_EQ(offsetof(OneMember, tag), member_offset(0, char_alignment));
}
```

Add both source files to `TEST_SOURCES` in `memorymigration/memory/builder.c`, before `PLATFORM_SOURCE`, and the header to `TEST_HEADERS` so `build watch` sees edits to it:

```c file:memorymigration/memory/builder.c
#define TEST_SOURCES                \
    // ... (your existing test and library files) ...
    TESTS "layout_test.c",          \
    LIBRARY "member_layout.c",      \
    PLATFORM_SOURCE

// ... (existing test_compile_command and test_compile_command_count) ...

#define TEST_HEADERS                \
    // ... (your existing headers, ending with "engine_string.h") ...
    "engine_string.h",              \
    LIBRARY "member_layout.h"
```

The `// ...` lines mark entries you keep; don't type them into the macro. Every line except the last ends with `\`, so add one to the line that used to be last in `TEST_HEADERS`. `build.exe` carries its own compiled copy of these lists (Lesson 04 §3), so rerun the bootstrap script once: `build.bat` on Windows, `./build.sh` on POSIX.

> [!failure] Red
> The bootstrap script builds and runs the tests. `MemberLayout.PlacesFirstMemberAtZero` fails: the stub returns `(size_t)-1`. Under clang:
>
> ```text
> memorymigration/memory_test/layout_test.c:13: Failure
>   Expected : (__builtin_offsetof(OneMember, tag)) == (member_offset(0, char_alignment))
>     Actual : 0 vs 18446744073709551615
> ```
>
> MSVC prints only `memorymigration\memory_test\layout_test.c:13: Failure (Expected == Actual)`, without the values ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

**Common failure:** `cannot open source file` (MSVC `C1083`) or `no such file or directory` for `layout_test.c` or `member_layout.c` means a path in `TEST_SOURCES` has a typo. An unresolved `member_offset` at link time means `LIBRARY "member_layout.c"` is missing from `TEST_SOURCES`, or you didn't rerun the bootstrap script after editing the list.

> [!success] Green
> Fake it: return the cursor unchanged. Run `build.exe` (POSIX: `./build`). At the start of this struct there is no padding.

```c file:memorymigration/memory/member_layout.c
size_t member_offset(size_t cursor, size_t alignment)
{
    (void)alignment;
    return cursor;
}
```

Now append a second case with a member that cannot start immediately after the preceding byte:

```c file:memorymigration/memory_test/layout_test.c
// ... (your existing MemberLayout.PlacesFirstMemberAtZero test)

typedef struct { char c; int value; } IntAlignProbe;

typedef struct { char tag; int count; } TwoMembers;

UTEST(MemberLayout, PadsBeforeAnInt)
{
    const size_t int_alignment = offsetof(IntAlignProbe, value);
    EXPECT_EQ(offsetof(TwoMembers, count), member_offset(sizeof(char), int_alignment));
}
```

> [!failure] Red
> Run `build.exe`. The helper gives offset 1, while the compiler puts `count` at offset 4 (clang: `Actual : 4 vs 1`).

> [!success] Green
> Replace the body with the padding calculation below. This helper is for the small test inputs; validate overflow and alignment before applying it to a general layout.

```c file:memorymigration/memory/member_layout.c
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

Run `out\memory_test.exe --filter=MemberLayout.*` (POSIX: `out/memory_test '--filter=MemberLayout.*'`) after the build. Both cases should pass. Now append one `Record` test to compare the full calculation from §4 with the compiler. Add `#include "fixtures/record_fixture.h"` below `#include "member_layout.h"` at the top of `layout_test.c`, so the compiler test uses the same `Record` definition as §1. The path is relative to `layout_test.c`, so neither compiler needs another include directory. Add the fixture to `TEST_HEADERS` too, after `member_layout.h`, and rerun the bootstrap script for the list change:

```c file:memorymigration/memory/builder.c
    // ... (your existing TEST_HEADERS entries)
    LIBRARY "member_layout.h",      \
    TESTS "fixtures/record_fixture.h"
```

The forward slash works on Windows too: the platform layer's `open_file` passes the path to `CreateFileA`, which accepts `/` as a separator ([Microsoft: Naming files, paths, and namespaces](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file#namespaces): the Windows file I/O functions convert `/` to `\`). `Watch.EveryWatchedFileExists` from Lesson 04 checks the new entry.

Use four explicit calls instead of walking the AST yet. In C the struct's name is `struct Record`; the fixture has no `typedef`. Start with the obvious guess for the struct size, the byte after the last member:

```c file:memorymigration/memory_test/layout_test.c
// ... (your existing MemberLayout.PadsBeforeAnInt test; keep the fixture include at the top)

typedef struct { char c; double value; } DoubleAlignProbe;

UTEST(MemberLayout, MatchesRecordIncludingTailPadding)
{
    const size_t char_alignment = offsetof(CharAlignProbe, value);
    const size_t int_alignment = offsetof(IntAlignProbe, value);
    const size_t double_alignment = offsetof(DoubleAlignProbe, value);

    const size_t tag = member_offset(0, char_alignment);
    const size_t after_tag = tag + sizeof(char);
    const size_t count = member_offset(after_tag, int_alignment);
    const size_t after_count = count + sizeof(int);
    const size_t value = member_offset(after_count, double_alignment);
    const size_t after_value = value + sizeof(double);
    const size_t end = member_offset(after_value, char_alignment);
    EXPECT_EQ(offsetof(struct Record, tag), tag);
    EXPECT_EQ(offsetof(struct Record, count), count);
    EXPECT_EQ(offsetof(struct Record, value), value);
    EXPECT_EQ(offsetof(struct Record, end), end);
    const size_t after_last_member = end + sizeof(char);
    EXPECT_EQ(sizeof(struct Record), after_last_member);
}
```

> [!failure] Red
> All four offset assertions pass, but the size assertion fails with `24` versus `17` (clang: `Actual : 24 vs 17`). The members are placed correctly; the struct also needs tail padding so the next `Record` in an array starts on an eight-byte boundary.

> [!success] Green
> Replace the last line with the round-up from §4. `member_offset` already rounds a cursor up to an alignment, so reuse it with the struct's alignment, which another probe measures. Run `build.exe`, then the `MemberLayout` filter: expect `[  PASSED  ] 3 tests.`

```c file:memorymigration/memory_test/layout_test.c
// ... (your existing DoubleAlignProbe typedef)
typedef struct { char c; struct Record value; } RecordAlignProbe;

UTEST(MemberLayout, MatchesRecordIncludingTailPadding)
{
    // ... (keep the alignments, the member_offset calls, and the four offset checks)
    const size_t after_last_member = end + sizeof(char);
    /* Array stride includes tail padding; the last field ends at byte 17. */
    const size_t record_alignment = offsetof(RecordAlignProbe, value);
    const size_t record_stride = member_offset(after_last_member, record_alignment);
    EXPECT_EQ(sizeof(struct Record), record_stride);
}
```

If the exact offsets differ, check the target and packing before changing the rule. This is the same remainder rule from Lesson 02, applied to a struct's array stride rather than an arena cursor. The compiler is the independent check, not a second copy of your algorithm.

**Predict, then verify.** In a temporary test, declare `struct Reordered { char tag; char end; int count; double value; };` and predict its `sizeof` before computing it with `member_offset`. `end` now fills a byte that used to be padding, `count` still starts at 4, `value` at 8, and the cursor ends at 16, already a multiple of 8: 16 bytes, not 24. Delete the temporary test afterward.

## What you proved

Run `build.exe` (POSIX: `./build`), then `out\memory_test.exe --filter=MemberLayout.*`. Expect `[  PASSED  ] 3 tests.` and exit status `0` from `build`.

- `member_offset` places a member at the next multiple of its alignment, and the same rule gives a struct's tail padding, checked against the compiler's `offsetof` and `sizeof` for `Record`.
- The parser sketch in §§2–3 is not compiled into the tests, so nothing here proves it parses `Record`. Wire it to a caller with its own tests before relying on it.

**What to add next:** Try fixed-size arrays, then pointers, then fields that are another previously defined struct. At that point, you'll want a type representation richer than the three-value `CTypeKind` and a lookup table for struct tags. Treat `#pragma pack`, explicit alignment, unions, and bit-fields as later features; don't silently claim correct offsets for input that uses rules you haven't modeled. If you plan to migrate memory between struct versions, record the layout for **each version separately**—matching field names do not imply matching offsets.

**Next lesson:** the main path continues at [17 · Builder](17-builder-tutorial.md).
