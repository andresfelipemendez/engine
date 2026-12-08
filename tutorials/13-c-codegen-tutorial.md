# 13 · Build a tiny memory-schema generator in C

> [!info] What you'll accomplish
> 🔍 **Parse** a `.mem` schema by test-driving each parser function on its own: `parser_init`, `take`, `spelling_is`, `parse_field`, `parse_struct`, `parse_schema`.
>
> 🧠 **Explain** why each one works: which token it looks at, what it consumes, and where it leaves the cursor. Every function has a diagram.
>
> 🛠️ **Generate** C declarations and layout metadata the compiler can measure.
>
> 🧾 **Emit** into arena-backed `Text`, check it in memory with `EXPECT_STREQ`, and save each file with one platform write.
>
> 📚 **Extend** the parser to handle multiple structs, earlier-defined types, pointers, and fixed arrays.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md): `devenv` compiles and runs the C99 test program from the lists in `memory/builder.c`, and every test that needs memory takes it from `test_arena_reset()` ([Lesson 03](03-lifetimes-tutorial.md)). You also need [02 · Arena](02-arena-tutorial.md), the file functions from [01 · Platform layer](01-platform-layer-tutorial.md#4.%20Files), and [12 · Lexer](12-lexer-tutorial.md) with its tests in `lexer_test.c`. The generator's source and templates live in `memory/` beside the lexer; its tests go in `memory_test/generate_memory_test.c`, and its fixtures in `memory_test/schemas/`. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on POSIX in any terminal with `cc`.

**Pick your checkpoint.** [§3.2](#3.2%20Start%20from%20the%20outside:%20%60parse_schema%60) gives the parser a caller-owned arena from the first test. If your lexer and field parser already pass, go to [§3.7](#Parse%20one%20field%20into%20the%20arena) to build the struct parser. If you already built the earlier fixed-size parser (`SCHEMA_MAX_FIELDS`) under Google Test, work through the porting callout below first. When the single-struct parser is green, [§3.9](#3.9%20Parse%20multiple%20structs%20in%20one%20string) adds `SchemaDocument.KeepsTwoDefinitionsInOrder`. §§3.10–3.11 add earlier-defined types, pointers, and arrays before you emit C in §4. The layout generator in §§5–6 still targets the scalar DLL fixtures.

**Where this fits in migration.** Lesson 12 can find `hp` in source text, and Lesson 07 can move `hp` using hand-written field rows. This build tool connects them: read a tiny `.mem` schema and emit both the declarations and the metadata expressions from it, so a reorder can't leave a separate table out of date. The C compiler measures the layout; the generator doesn't guess offsets, and the runtime host doesn't read `.mem`. Lesson 14 takes the generated field rows and combines them with each DLL's live placement.

The generator is a library, not a program. Its tests call `generate_memory_file` directly and write into `out/generated/<fixture>/`; Lesson 17 links the same `generate_memory.c` into `build.exe`, which calls it before compiling engine DLLs. There is no separate generator executable.

![The same generator processes two schemas. The compiler measures hp at field offset 0 in V1 and 4 in V2, giving each DLL its own table.](diagrams/codegen-pipeline.svg)

Predict which stage first knows that `hp` moved by four **memory** bytes. Compare the two field rows in `GeneratedLayout.FileFixturesDriveTheSamePlanner`, which [Lesson 14 §3.6](14-dll-migration-tutorial.md#3.6%20Compile%20the%20generated%20tables%20and%20capture%20them) compiles from this lesson's output; the lexer and parser do not compute either offset.

> [!note] Porting from the Google Test version
> You're partway through §3 under Google Test: your `test.cpp` has the `ParserInit`, `Take`, `SpellingIs`, and `ParseField` tests, a half-converted `ParseStruct` suite, and one `EmitStruct` test. Your `parse_schema` and `parse_struct` still use the fixed-size design. Port first, then upgrade. Your `parser_init`, `take`, `spelling_is`, and `parse_field` need no changes.
>
> **Port the tests to C.**
>
> 1. Create `memory_test/generate_memory_test.c` with the include block from §3.1 and register it and `generate_memory.c` in `builder.c` as §3.1 shows. Save.
> 2. Move these tests from `test.cpp` to the new file: `ParserInit` (2), `Take` (5), `SpellingIs` (4), `ParseField` (6), every `ParseStruct` test, and `ParseSchema.RejectsTextAfterTheStruct`. Change `TEST(` to `UTEST(`. The assertion names and argument order stay the same. `Lexer.ScansAStructHeaderAndBraces` already moved to `lexer_test.c` with Lesson 12's port; §2 shows its C form.
> 3. Change every `= {}` to `= {0}`. Replace `ASSERT_NE(nullptr, x)` with `ASSERT_TRUE(x != NULL)` and `EXPECT_EQ(nullptr, x)` with `EXPECT_TRUE(x == NULL)`.
> 4. Delete `SchemaParser.ParsesOneField` and `SchemaParser.ParsesTwoField`: they duplicate §3.2's `ParseSchema` tests (and `ParsesTwoField` declares `hp` twice, which §3.12 shows a C compiler rejects). Delete `kScratchPath`, `openScratch`, `ReadBack`, `EmitFn`, `EmitText`, and `EmitStruct.EmitsOneFieldStruct` too: §4 replaces the scratch file with in-memory text. (Your `ReadBack` wrote `'\n'` where the terminator belongs, and your `emit_struct` fake is one `\n` short, so that test was red anyway.)
> 5. In `generate_memory.h`, delete `#include <stdio.h>`, the `#ifdef __cplusplus` / `extern "C"` blocks, and the `emit_struct` declaration (§4 brings it back with a new signature). Delete the commented-out and fake `emit_struct` bodies and the `schema_types` table from `generate_memory.c`; §4.2 rebuilds them. If `lexer.h` still has its `extern "C"` block, delete it: tests are C now.
>
> **Upgrade to the arena.** These are the pieces that stop compiling once `parse_schema` and `parse_struct` take an `Arena *`:
>
> 6. **`generate_memory.h`.** Delete `#define SCHEMA_MAX_FIELDS 32`. Replace the `parse_schema` declaration with §3.2's, which adds `Arena *arena` before `out`. Keep `FieldDecl *fields;` and the `parse_struct` declaration you already have.
> 7. **`parse_schema` body.** `parse_struct(&p, out)` is now missing an argument. Replace the body with §3.8's final arena form: save the mark, call `parse_struct(&p, arena, out)`, require `TOK_EOF`, and rewind on failure.
> 8. **`parse_struct` body.** Delete the leftover growth code: `field_capacity`, `max_fields_in_size_t`, and the capacity `if` (it reads an undeclared `f`). Reset the body to §3.7's stub and replay §3.7 from its first test.
> 9. **`ParseSchema.RejectsTextAfterTheStruct`.** It calls `parse_schema` with three arguments. Start it with `Arena *arena = test_arena_reset();`, pass `arena` before `&decl`, and add `EXPECT_EQ(0u, arena->used);` after the call.
> 10. **`ParsesStructText` helper and the `ParseStruct` tests.** They call `parse_struct(&p, decl)` with two arguments. Replace the helper with §3.7's `ParseStructText(text, arena, &decl)` and replace each `ParseStruct` test with its §3.7 version as you reach it. Your `ParseStruct.ParsesOneFieldStruct` builds its own stack arena; the §3.7 version takes `test_arena_reset()` instead. Your copy spells some names `RejectA...` and `ParseEveryField`; §3.7 uses `RejectsA...` and `ParsesEveryField`. Keep one spelling.
> 11. **`ParseGeneratedFields`, `ParseStruct.AcceptsTheFieldLimit`, `ParseStruct.RejectsOneOverTheLimit`.** They depend on the deleted `SCHEMA_MAX_FIELDS`. Delete all three. The limit is now the arena's byte budget, which §3.7's `ParseStruct.RewindsWhenTheNextFieldDoesNotFit` tests.
>
> **Old §§4–6 names.** If you read ahead in the Google Test version: `write_layout_file`, `open_output`, `finish_output`, and every `FILE *` emitter parameter are gone. Emitters append to a `Text` (§4.1), `emit_layout_file` (§6.4) replaces `write_layout_file`, and `write_text_file` (§6.1) is the only function that writes a file.
>
> **Verify the port.** Save, then `out\memory_test.exe --filter=ParserInit.*`, `--filter=Take.*`, `--filter=SpellingIs.*`, and `--filter=ParseField.*` (POSIX: `out/memory_test '--filter=Take.*'` and so on). Expect `[  PASSED  ] 2 tests.`, `5`, `4`, and `6`. Every remaining failure in `ParseStruct` or `ParseSchema` is an assertion that a §3.7 or §3.8 step fixes. Then delete the moved tests from `test.cpp`; the builder doesn't compile it.

**How the checkpoints work.** Test each starter parser function directly. Start with a compiling stub so the first failure is an *assertion*, not a compile error or a crash. Make the smallest change that passes, then add a case that breaks the shortcut.

## 1. Create two input fixtures

From the repository root, open or create `memory_test/schemas/` and save this first fixture. The checkout has prototype `player-v1.m` and `player-v2.m` files; the tests in §6 use the `.mem` names and the field order shown here. These are inputs the generator reads at run time, not files the compiler sees.

```text file:memory_test/schemas/player-v1.mem
struct Player {
    i32 hp
}
```

Create the second fixture in the same directory. Put `ammo` first so that `hp` actually moves:

```text file:memory_test/schemas/player-v2.mem
struct Player {
    i32 ammo
    i32 hp
}
```

These files describe the language. The rules of that language, the **grammar**, fit in three lines:

```text
file              = struct_definition EOF
struct_definition = "struct" name "{" field+ "}"
field             = type_name name
```

Read each line as "the thing on the left is made of the things on the right, in this order":

- Quoted text such as `"struct"` or `"{"` must appear exactly. These are **terminals**: one token each.
- Unquoted words such as `name` or `field` refer to another rule or token kind. `name` and `type_name` are both identifier tokens; the difference is only where they appear.
- `+` means "one or more". `field+` means at least one field, and possibly many.
- `EOF` is the end-of-input token the lexer returns once the bytes run out.

A field is exactly two words, so whitespace separates tokens, but newlines and semicolons aren't needed to end a field. `type_name` is a word the parser looks up in a small table. Start with `i32` and `u32`, which emit `int32_t` and `uint32_t` from `<stdint.h>`. Later, add `i8`, `u8`, `i16`, `u16`, `i64`, and `u64` by extending the table, not the grammar.

Start with exactly one definition per file and store its fields in the caller's arena. §3.9 changes the file rule to `struct_definition+ EOF`. Leave defaults and numeric field IDs out of the grammar too. The engine initializes its defaults. The host matches names within each struct, so for now renaming a field means removing the old field and adding a new one.

## 2. Teach the lexer just three new tokens

The parser in §3 needs to see `struct`, `{`, and `}` as their own token kinds. Prove that the lexer doesn't produce them yet before changing it. Later, the parser will also reuse the existing `*`, `[`, `]`, and decimal tokens; those don't need new lexer rules.

In `memory/lexer.h`, ensure `TokenKind` contains `TOK_KW_STRUCT`, `TOK_LBRACE`, and `TOK_RBRACE`. Don't add duplicates if you kept them from the checkout. Adding enum names isn't behavior; it only lets the test below compile, so the failure you see is an assertion rather than an "undeclared identifier" error.

Then append this test to `memory_test/lexer_test.c` (Lesson 12's test file), after the existing `Lexer` tests. If you kept working `struct` and brace recognition from the checkout, run the test as a baseline: it should already pass. To replay red, temporarily remove only the `struct` branch and brace cases, not the enum entries.

```c file:memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ScansAStructHeaderAndBraces)
{
    const char text[] = "struct Player { i32 hp }";
    Lexer lex = {
        .source = text,
        .length = sizeof(text) - 1,
        .pos = 0,
    };
    /* i32 and hp stay identifiers: the lexer doesn't know which words are types. */
    const TokenKind expected[] = {
        TOK_KW_STRUCT, TOK_IDENTIFIER, TOK_LBRACE,
        TOK_IDENTIFIER, TOK_IDENTIFIER, TOK_RBRACE, TOK_EOF,
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        const TokenKind kind = lexer_next(&lex).kind;
        /* utest messages are plain strings, so format the index first. */
        char which[32];
        snprintf(which, sizeof(which), "token %u", (unsigned)i);
        EXPECT_EQ_MSG(expected[i], kind, which);
    }
}
```

`EXPECT_EQ_MSG` prints `which` with a failure, so the output tells you *which* token was wrong. utest has no `<<` streaming, so the message is formatted into a buffer first. Add `#include <stdio.h>` at the top of `lexer_test.c` if it isn't there, for `snprintf`.

> [!failure] Red
> Save. Expect three failures in `Lexer.ScansAStructHeaderAndBraces`, with `Message : token 0`, `token 2`, and `token 5`: token 0 is `TOK_IDENTIFIER` instead of `TOK_KW_STRUCT`, and tokens 2 and 5 are `TOK_ERROR` instead of the brace kinds. Under clang, utest prints enum values as numbers (with the three kinds added at the end of Lesson 12's `TokenKind`: `Actual : 13 vs 2`, `14 vs 1`, and `15 vs 1`); if you put them elsewhere, compare the numbers with the order in your `TokenKind`. Under MSVC it prints `Failure (Expected == Actual)` and the message, without values ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

> [!success] Green (keyword)
> In `memory/lexer.c`, add the `struct` check to `name_kind` before its fallback. Rerun: token 0 now passes; tokens 2 and 5 still fail.

```c file:memory/lexer.c
TokenKind name_kind(const char *text, size_t length)
{
    // ... (keep the existing keyword checks)

    if (length == 6 && memcmp(text, "struct", 6) == 0) {
        return TOK_KW_STRUCT;
    }

    // ... (keep return TOK_IDENTIFIER;)
}
```

> [!success] Green (braces)
> Add the two brace cases to the punctuation switch in `lexer_next`. Keep its other cases and default branch. Rerun the whole `Lexer` suite; all cases pass.

```c file:memory/lexer.c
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

**Why this works.** A keyword is an identifier with a reserved spelling, so it goes through the same word scanner and is only relabeled at the end by `name_kind`. A brace is a single byte, so it goes in the one-byte switch. Nothing else in the lexer changes.

Note what the lexer *still* can't tell you: `i32 hp` and `hp i32` produce the same two `TOK_IDENTIFIER` tokens. Telling a type from a name depends on **position**, and position is the parser's job.

## 3. Parse a schema in generate_memory.c

Every parser function in this section is **public**: declared in `generate_memory.h` and called directly from a utest case. A function you can call is a function you can test on its own, with the smallest input that exercises it. `take` can be tested on `"{ hp"` without a struct around it. Nothing here is engine runtime API: the generator is a build tool, so exposing its pieces costs nothing. Public C names share one global namespace; if one ever collides with another library, add a `schema_` prefix.

Each function is grown the same way:

1. Write a test that calls it and states the result you expect.
2. Add a stub so the test compiles, run it, and watch the assertion fail.
3. Make it pass with the dumbest code possible, usually a hard-coded value.
4. Write another test that the hard-coded value can't pass. Generalize just enough.
5. Repeat until the tests leave no room for a shortcut. Rerun every earlier test after each green.

Every function that answers "did it work?" returns `bool` from `<stdbool.h>`, and its tests use `EXPECT_TRUE` and `EXPECT_FALSE`. The diagrams write `true` and `false` as `1` and `0`, their values in C.

### 3.0 What a parser adds to the tokens

Here is everything the lexer gives you for `struct Player { i32 hp }`:

| # | Kind | Spelling | Byte span |
| --- | --- | --- | --- |
| 0 | `TOK_KW_STRUCT` | `struct` | `[0, 6)` |
| 1 | `TOK_IDENTIFIER` | `Player` | `[7, 13)` |
| 2 | `TOK_LBRACE` | `{` | `[14, 15)` |
| 3 | `TOK_IDENTIFIER` | `i32` | `[16, 19)` |
| 4 | `TOK_IDENTIFIER` | `hp` | `[20, 22)` |
| 5 | `TOK_RBRACE` | `}` | `[23, 24)` |
| 6 | `TOK_EOF` | — | `[24, 24)` |

It's a flat list. Nothing says token 1 is the struct's name, that tokens 3 and 4 belong together, or that token 3 is a type. A **parser** answers two questions about the list: *is it valid* (do the tokens come in an order the grammar allows?), and *what does it mean* (which word is the struct name, which are the fields?). The answer to the second question is the **syntax tree**. Ours is one `StructDecl` holding a name and an array of `FieldDecl`s. Each name is a `Token`, a byte span pointing back into the source, so the parser never copies a string.

The parser follows the grammar almost word for word. This style is called **recursive descent**; Crafting Interpreters' [Recursive Descent Parsing](https://craftinginterpreters.com/parsing-expressions.html#recursive-descent-parsing) section shows the same translation for expressions.

| Grammar piece | Function you'll build |
| --- | --- |
| `file = struct_definition EOF` | `parse_schema` |
| `struct_definition = "struct" name "{" field+ "}"` | `parse_struct` |
| `field = type_name name` | `parse_field` |
| a terminal such as `"{"`, or a `name` | `take`: require one token of a given kind and step past it |
| `type_name` (`i32`, `u32`) | `spelling_is`: compare a token's bytes with a word |
| "start reading" | `parser_init`: load the first token |

All of these share one piece of state, `Parser.current`: the next token nobody has consumed yet. Keep this rule in mind; every diagram below shows where `current` points:

> **Invariant.** Between parser calls, `current` is the first token nobody has consumed yet.

### 3.1 Create the generator files and register them

`generate_memory.h` will declare types that contain `Token` and `Lexer`, so it includes `lexer.h`. The tests are C now, so neither header needs an `extern "C"` block; if `lexer.h` still has one from the Google Test days, delete it.

If you're replaying the whole red–green sequence, back up your current parser source, header, and tests outside the checkout first. Reset the parser source and header to the shells below. Create the test file with only its include block: the parser tests arrive one at a time from §3.2 on.

```c file:memory/generate_memory.h
#ifndef GENERATE_MEMORY_H
#define GENERATE_MEMORY_H

#include <stddef.h>
#include <stdbool.h>
#include "arena.h"
#include "lexer.h"

/* Declarations go here, one step at a time. */

#endif
```

```c file:memory/generate_memory.c
#include "generate_memory.h"
#include <string.h>
```

```c file:memory_test/generate_memory_test.c
#include "utest.h"
#include "generate_memory.h"
#include "test_arena.h"

#include <string.h>
```

`test_arena.h` gives every test its memory through `test_arena_reset()` ([Lesson 03](03-lifetimes-tutorial.md)). `<string.h>` is for `strlen` and `strstr` in tests.

Register both `.c` files in `memory/builder.c`. Append them to `TEST_SOURCES` after the lexer lines, keeping the platform file last:

```c file:memory/builder.c
#define TEST_SOURCES                \
    // ... existing entries through LIBRARY "lexer.c" ...
    TESTS "generate_memory_test.c", \
    LIBRARY "generate_memory.c",    \
    PLATFORM_SOURCE
```

The `// ...` lines stand for your existing entries; don't paste them inside the macro. `devenv` picks the list up when you save: it recompiles the builder before every build. Everything that passed before still passes, and the new file adds no tests yet.

- `undefined symbol: parse_schema` or `unresolved external symbol` later in this section: a declaration has no stub in `generate_memory.c` yet. Every step below adds the stub with the declaration.
- `generate_memory_test.c: No such file` from the compiler: the `TESTS` entry and the file name disagree. The builder only compiles what the list names.

### 3.2 Start from the outside: `parse_schema`

Start with the generator's call: pass in schema text and an initialized `Arena`, get a `StructDecl` back. The caller owns the backing bytes; `StructDecl.fields` points into them. Keep the arena storage alive until you're done using the fields, and keep the input text alive while reading their name spans. Add these declarations to `generate_memory.h` between the includes and `#endif`. If you're updating an older exercise, replace the inline `fields` array with this pointer and delete its limit macro.

```c file:memory/generate_memory.h
typedef enum {
    SCHEMA_I32,
} SchemaType;

typedef struct {
    SchemaType type;
    Token name;
} FieldDecl;

typedef struct {
    Token name;
    size_t field_count;
    FieldDecl *fields;
} StructDecl;

/* file = struct_definition EOF. Use out only when parsing succeeds. */
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out);
```

Add a stub to `generate_memory.c`:

```c file:memory/generate_memory.c
// ... (includes)

bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)
{
    (void)source;
    (void)length;
    (void)arena;
    (void)out;
    return false;
}
```

Append the first test to `memory_test/generate_memory_test.c`:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(ParseSchema, ParsesOneFieldStruct)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Player { i32 hp }";
    StructDecl decl = {0};
    EXPECT_TRUE(parse_schema(text, sizeof(text) - 1, arena, &decl));
    EXPECT_EQ(1u, decl.field_count);
}
```

`sizeof(text) - 1` is the length without the terminating zero byte: the lexer works with a byte count, not a C string. `StructDecl decl = {0};` zero-fills the struct: in C, members without an initializer are set to zero ([C99 §6.7.8 ¶21](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). `test_arena_reset()` comes first in every test that needs memory: it poisons whatever the previous test used with `0xCD`, empties the shared arena, and hands it back, so `arena->used` starts at `0` ([Lesson 03](03-lifetimes-tutorial.md)). The parser keeps its arena for as long as you read the `StructDecl`; the test does, because the arena isn't reset until the next test starts.

> [!failure] Red
> Save; to rerun only this set, use `out\memory_test.exe --filter=ParseSchema.*` (POSIX: `out/memory_test '--filter=ParseSchema.*'`). Both assertions in `ParseSchema.ParsesOneFieldStruct` fail: `parse_schema` returns `false` and `field_count` stays `0`.

> [!success] Green
> Fake the count. Replace the stub's `(void)out;` and `return false;`:

```c file:memory/generate_memory.c
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)
{
    (void)source;
    (void)length;
    (void)arena;
    out->field_count = 1;
    return true;
}
```

The fake doesn't allocate a field, so don't read `decl.fields` yet. §3.7 is where the real parser starts filling arena slots. Now write a test the fake can't pass:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseSchema test)

UTEST(ParseSchema, RejectsAnUnknownType)
{
    Arena *arena = test_arena_reset();
    /* i23 is a valid identifier token, so only the parser can reject it. */
    const char text[] = "struct Player { i23 hp }";
    StructDecl decl = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &decl));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the fake returns `true`.

**Park it and go one level in.** To pass this honestly, `parse_schema` has to step through tokens, check a type word, and understand fields. None of those pieces exists yet. Make the test's first statement a skip:

```c file:memory_test/generate_memory_test.c
UTEST(ParseSchema, RejectsAnUnknownType)
{
    UTEST_SKIP("parked until 3.8: parse_schema needs the inner parser");
    // ... keep the rest of the test ...
}
```

[`UTEST_SKIP`](https://github.com/sheredom/utest.h) records the test as skipped and returns. Every run then ends with `[  SKIPPED ] 1 tests, listed below:` and the test's name, so the outer goal stays visible, and a skip doesn't fail the build. MSVC also warns `C4702: unreachable code` for the lines after the skip; clang doesn't. Treat that warning as the same reminder: it goes away when you delete the skip. Now build the inner pieces, each with its own tests, and come back in §3.8.

### 3.3 `parser_init`: load the first token

![Before parser_init, current is a zeroed token that reads as TOK_EOF. After it, current is the struct token and the lexer position is 6.](diagrams/parser-init.svg)

**Predict:** a parser that skipped this step would see `TOK_EOF` before reading anything. Why? (Look at the "Before" row: a zeroed `Token` has kind `0`, the first enum value.)

Declare the parser state and the function in `generate_memory.h`, after `StructDecl`:

```c file:memory/generate_memory.h
typedef struct {
    Lexer lex;
    /* The first token nobody has consumed yet. */
    Token current;
} Parser;

void parser_init(Parser *p, const char *source, size_t length);
```

Add an empty stub in `generate_memory.c` that casts its three parameters to `void`. Then test it:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(ParserInit, LoadsTheFirstToken)
{
    const char text[] = "struct Player";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_EQ(TOK_KW_STRUCT, p.current.kind);
    EXPECT_EQ(0u, p.current.start);
    EXPECT_EQ(6u, p.current.length);
}
```

> [!failure] Red
> `current` is still zeroed: kind `TOK_EOF` (`0`) and length `0`.

> [!success] Green
> Hard-code the token the test expects.

```c file:memory/generate_memory.c
void parser_init(Parser *p, const char *source, size_t length)
{
    (void)source;
    (void)length;
    p->current = (Token){ .kind = TOK_KW_STRUCT, .start = 0, .length = 6 };
}
```

Break the fake with different text:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParserInit test)

UTEST(ParserInit, SkipsLeadingSpaceLikeTheLexer)
{
    const char text[] = "  hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_EQ(TOK_IDENTIFIER, p.current.kind);
    EXPECT_EQ(2u, p.current.start);
    EXPECT_EQ(2u, p.current.length);
}
```

> [!failure] Red
> All three values come from the hard-coded `struct` token.

> [!success] Green
> Set up the lexer over the text and ask it for the first token. Rerun `ParserInit.*`.

```c file:memory/generate_memory.c
void parser_init(Parser *p, const char *source, size_t length)
{
    p->lex = (Lexer){ .source = source, .length = length, .pos = 0 };
    /* Read one token ahead so current is valid before anyone inspects it. */
    p->current = lexer_next(&p->lex);
}
```

**Why this works.** The lexer already knows how to skip spaces and find a word's span; the parser never looks at bytes itself. After this call `lex.pos` sits just past the first token, and `current` holds that token: the invariant is established. Reading one token ahead like this is called **priming** the cursor.

### 3.4 `take`: expect a kind, then consume it

![take on "{ hp": a matching TOK_LBRACE is copied to got and current moves to hp; a mismatching TOK_RBRACE leaves current on the brace.](diagrams/parser-take.svg)

**Predict:** after a failed `take`, which token is `current`? The right panel answers it; the fourth test below pins it.

Declare it after `parser_init`:

```c file:memory/generate_memory.h
/* If current has this kind: copy it to *out (unless out is NULL), advance, return true. Else return false. */
bool take(Parser *p, TokenKind kind, Token *out);
```

Stub: cast the parameters to `void`, `return false;`. Every `take` test parses the same two tokens, `{` then `hp`.

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(Take, AcceptsTheExpectedKind)
{
    const char text[] = "{ hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_TRUE(take(&p, TOK_LBRACE, NULL));
}
```

> [!failure] Red
> `EXPECT_TRUE` fails: the stub returns `false`.

> [!success] Green
> Fake it: replace `return false;` with `return true;`.

```c file:memory_test/generate_memory_test.c
// ... (your existing Take tests)

UTEST(Take, RefusesADifferentKind)
{
    const char text[] = "{ hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_FALSE(take(&p, TOK_RBRACE, NULL));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the fake returns `true`.

> [!success] Green
> Compare the kinds. Rerun `Take.*`.

```c file:memory/generate_memory.c
bool take(Parser *p, TokenKind kind, Token *out)
{
    (void)out;
    if (p->current.kind != kind) {
        return false;
    }
    return true;
}
```

`take` answers correctly but never moves. The next test catches that:

```c file:memory_test/generate_memory_test.c
// ... (your existing Take tests)

UTEST(Take, MovesToTheNextToken)
{
    const char text[] = "{ hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    ASSERT_TRUE(take(&p, TOK_LBRACE, NULL));
    EXPECT_EQ(TOK_IDENTIFIER, p.current.kind);
    EXPECT_EQ(2u, p.current.start);
}
```

> [!failure] Red
> `current` is still `{` at byte 0.

> [!success] Green
> Load the next token before `return true;`.

```c file:memory/generate_memory.c
bool take(Parser *p, TokenKind kind, Token *out)
{
    (void)out;
    if (p->current.kind != kind) {
        return false;
    }
    p->current = lexer_next(&p->lex);
    return true;
}
```

Now pin the right panel of the diagram:

```c file:memory_test/generate_memory_test.c
// ... (your existing Take tests)

UTEST(Take, StaysOnTheTokenItRefused)
{
    const char text[] = "{ hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    ASSERT_FALSE(take(&p, TOK_RBRACE, NULL));
    EXPECT_EQ(TOK_LBRACE, p.current.kind);
    EXPECT_EQ(0u, p.current.start);
}
```

It passes immediately, because the kind check already returns before advancing. A test that has never failed hasn't proved it can, so do a **mutation check**: add `p->current = lexer_next(&p->lex);` just before `return false;`, rerun, and watch this test fail while `RefusesADifferentKind` still passes. That's why both tests exist: one checks the answer, the other checks that a refusal moves nothing. Remove the line.

Last, the token itself. `parse_struct` and `parse_field` will need the name tokens they take:

```c file:memory_test/generate_memory_test.c
// ... (your existing Take tests)

UTEST(Take, CopiesTheTokenItConsumed)
{
    const char text[] = "{ hp";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    Token got = {0};
    ASSERT_TRUE(take(&p, TOK_LBRACE, &got));
    EXPECT_EQ(TOK_LBRACE, got.kind);
    EXPECT_EQ(0u, got.start);
    EXPECT_EQ(1u, got.length);
}
```

> [!failure] Red
> `got` stays zeroed: kind `TOK_EOF`, length `0`.

> [!success] Green
> Copy `current` into `*out` after the kind check and before advancing. Rerun `Take.*`.

```c file:memory/generate_memory.c
bool take(Parser *p, TokenKind kind, Token *out)
{
    if (p->current.kind != kind) {
        /* Leave the refused token current so an error can point at it. */
        return false;
    }
    /* The four earlier tests pass NULL: callers that only need the kind skip the copy. */
    if (out != NULL) {
        *out = p->current;
    }
    p->current = lexer_next(&p->lex);
    return true;
}
```

**Why this works.** Two details are forced by tests you already have:

- **The `NULL` check.** The first four tests pass `NULL`. Without the check they'd write through a null pointer and crash. That's the reason the `NULL` tests came first: they make the guard necessary rather than speculative.
- **Copy before advancing.** After `lexer_next`, `current` is `hp`. Mutation check: swap the copy and the advance; `CopiesTheTokenItConsumed` fails with `IDENTIFIER` at byte `2`. Swap them back.

### 3.5 `spelling_is`: compare a token with a word

![Byte grid of "u32 i32": the token spans offsets 4 to 6, lengths match, memcmp matches. Byte grid of "i320": length 4 differs from 3, so it returns 0 (false) without reading bytes.](diagrams/spelling-is.svg)

**Predict:** why can't this use `strcmp`? (A token isn't zero-terminated: `source + 4` in `"u32 i32"` is followed by more text, or by nothing at all.)

Declare it after `take`:

```c file:memory/generate_memory.h
/* True if the bytes t covers in source are exactly word. */
bool spelling_is(const char *source, Token t, const char *word);
```

Stub returns `false`. These tests build the `Token` by hand, with no lexer, so each one controls the span exactly:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(SpellingIs, MatchesTheSameWord)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 3 };
    EXPECT_TRUE(spelling_is("i32", t, "i32"));
}
```

> [!failure] Red
> `EXPECT_TRUE` fails: the stub returns `false`.

> [!success] Green
> Fake it: `return true;` (keep the `(void)` casts).

```c file:memory_test/generate_memory_test.c
// ... (your existing SpellingIs tests)

UTEST(SpellingIs, RejectsADifferentWord)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 3 };
    EXPECT_FALSE(spelling_is("i23", t, "i32"));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the fake returns `true`.

> [!success] Green
> Compare bytes. This version ignores where the token starts; the next test exposes that.

```c file:memory/generate_memory.c
bool spelling_is(const char *source, Token t, const char *word)
{
    (void)t;
    return memcmp(source, word, strlen(word)) == 0;
}
```

```c file:memory_test/generate_memory_test.c
// ... (your existing SpellingIs tests)

UTEST(SpellingIs, ReadsTheTokensOwnBytes)
{
    /* The token is the second word, so its bytes start at offset 4. */
    const Token t = { .kind = TOK_IDENTIFIER, .start = 4, .length = 3 };
    EXPECT_TRUE(spelling_is("u32 i32", t, "i32"));
}
```

> [!failure] Red
> `EXPECT_TRUE` fails: it compared `u32`, the first three bytes of the source.

> [!success] Green
> Start the comparison at `source + t.start`, and remove `(void)t;`.

```c file:memory_test/generate_memory_test.c
// ... (your existing SpellingIs tests)

UTEST(SpellingIs, RejectsALongerTokenWithTheSamePrefix)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 4 };
    EXPECT_FALSE(spelling_is("i320", t, "i32"));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the first three bytes of `i320` are `i32`.

> [!success] Green
> Compare lengths first. Rerun `SpellingIs.*`.

```c file:memory/generate_memory.c
bool spelling_is(const char *source, Token t, const char *word)
{
    size_t length = strlen(word);
    /* Check the length first: memcmp alone would accept "i320" and could read past a short token. */
    return t.length == length && memcmp(source + t.start, word, length) == 0;
}
```

**Why this works.** `&&` evaluates its left side first and skips the right side when the left is false ([C99 §6.5.13](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). When the lengths differ, `memcmp` never runs, so it never reads bytes beyond the token. When they're equal, comparing exactly `length` bytes covers the whole token and the whole word.

### 3.6 `parse_field`: look, then take two words

![parse_field on "i32 hp }": look at i32 without consuming it, take the type, take the name; current ends on the closing brace. For i23 nothing is consumed.](diagrams/parse-field.svg)

**Predict:** in step ①, why does the parser *look* at `current` instead of calling `take`? (Hint: `take` only checks the kind, and `i32` and `i23` are both `TOK_IDENTIFIER`.)

Declare it after `spelling_is`:

```c file:memory/generate_memory.h
/* field = type_name name. On success current is the token after the name. */
bool parse_field(Parser *p, FieldDecl *out);
```

Stub returns `false`. Every test starts the parser at the first token of a field:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(ParseField, ParsesAnI32Field)
{
    const char text[] = "i32 hp }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    EXPECT_TRUE(parse_field(&p, &field));
    EXPECT_EQ(SCHEMA_I32, field.type);
    EXPECT_EQ(4u, field.name.start);
    EXPECT_EQ(2u, field.name.length);
}
```

`FieldDecl field = {};` zero-fills the struct, like `StructDecl` in §3.2.

> [!failure] Red
> `EXPECT_TRUE` fails: the stub returns `false`; the name span is `0`, `0`.

> [!success] Green
> Fake the whole field:

```c file:memory/generate_memory.c
bool parse_field(Parser *p, FieldDecl *out)
{
    (void)p;
    out->type = SCHEMA_I32;
    out->name = (Token){ .kind = TOK_IDENTIFIER, .start = 4, .length = 2 };
    return true;
}
```

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseField tests)

UTEST(ParseField, TakesTheNameAndStopsAfterIt)
{
    const char text[] = "i32 ammo }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    ASSERT_TRUE(parse_field(&p, &field));
    EXPECT_EQ(4u, field.name.length);
    /* Leave the cursor on the token after the field, ready for the caller. */
    EXPECT_EQ(TOK_RBRACE, p.current.kind);
}
```

> [!failure] Red
> The name length is `2` (the hard-coded `hp`) and `current` is still `i32`.

> [!success] Green
> Use `take` for both words. The type is still hard-coded.

```c file:memory/generate_memory.c
bool parse_field(Parser *p, FieldDecl *out)
{
    out->type = SCHEMA_I32;
    take(p, TOK_IDENTIFIER, NULL);
    return take(p, TOK_IDENTIFIER, &out->name);
}
```

This version accepts *any* word as a type. Prove it:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseField tests)

UTEST(ParseField, RejectsAnUnknownType)
{
    const char text[] = "i23 hp }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    EXPECT_FALSE(parse_field(&p, &field));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: any word passes as a type.

> [!success] Green
> Check the spelling before consuming anything. Rerun `ParseField.*`.

```c file:memory/generate_memory.c
bool parse_field(Parser *p, FieldDecl *out)
{
    /* Look without consuming: on an unknown type, current must still point at it. */
    if (spelling_is(p->lex.source, p->current, "i32")) {
        out->type = SCHEMA_I32;
    } else {
        return false;
    }
    /* The spelling matched, so current is an identifier and this take cannot fail. */
    take(p, TOK_IDENTIFIER, NULL);
    return take(p, TOK_IDENTIFIER, &out->name);
}
```

Pin the failure path from the diagram:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseField tests)

UTEST(ParseField, LeavesAnUnknownTypeUnderTheCursor)
{
    const char text[] = "i23 hp }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    ASSERT_FALSE(parse_field(&p, &field));
    EXPECT_EQ(0u, p.current.start);
}
```

It passes. Mutation check: move the first `take` above the `if`; this test fails (and so does `ParsesAnI32Field`, because the parser now checks `hp` as the type). Move it back.

Now a second type. Add `SCHEMA_U32` to `SchemaType` in the header first, so the test compiles:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseField tests)

UTEST(ParseField, ParsesAU32Field)
{
    const char text[] = "u32 score }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    ASSERT_TRUE(parse_field(&p, &field));
    EXPECT_EQ(SCHEMA_U32, field.type);
}
```

> [!failure] Red
> `ASSERT_TRUE` fails: `u32` isn't a known spelling.

> [!success] Green
> Add a branch between the `i32` check and the `else`. Rerun `ParseField.*`.

```c file:memory/generate_memory.c
    if (spelling_is(p->lex.source, p->current, "i32")) {
        out->type = SCHEMA_I32;
    } else if (spelling_is(p->lex.source, p->current, "u32")) {
        out->type = SCHEMA_U32;
    } else {
        return false;
    }
```

Last, a field with no name:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseField tests)

UTEST(ParseField, RejectsAFieldWithoutAName)
{
    const char text[] = "i32 }";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {0};
    EXPECT_FALSE(parse_field(&p, &field));
}
```

It passes immediately: the second `take` refuses `}`. The code got this right as a side effect of using `take` for the name in the second test. Mutation check: replace `return take(p, TOK_IDENTIFIER, &out->name);` with `take(p, TOK_IDENTIFIER, &out->name); return true;` and watch it fail. Restore it.

**Why this works.** A type and a name are both identifiers. Only their **position** tells them apart: the first word of a field is a type, the second is a name. `parse_field` encodes that order. It decides by looking at `current` (no consumption), then consumes exactly two tokens, and its return value comes from the last `take`. If your transcribed version also checks `p->current.kind != TOK_IDENTIFIER` first, that check can never change the result: anything spelled `i32` is an identifier.

### 3.7 `parse_struct`: header, loop, close

![parse_struct on "struct Player { i32 ammo i32 hp }": three header takes, a loop calling parse_field while current is not the closing brace, then take of the brace. The StructDecl holds only spans.](diagrams/parse-struct.svg)

**Predict:** the loop never counts fields in advance. What does it look at to decide whether another field follows?

#### Parse one field into the arena

Declare `parse_struct` after `parse_field` in `memory/generate_memory.h`. If you're updating older tests, use this signature for their calls too.

```c file:memory/generate_memory.h
/* struct_definition = "struct" name "{" field+ "}" */
bool parse_struct(Parser *p, Arena *arena, StructDecl *out);
```

`parse_struct` allocates `FieldDecl` slots, and `arena_alloc` needs their alignment. C11 spells that `_Alignof(FieldDecl)`, but these lessons are C99, and clang's `-pedantic` warns that `_Alignof` is a C11 extension. Use [Lesson 02's probe](02-arena-tutorial.md#What%20you%20proved) instead: the compiler places a member right after one `char` at the first offset that satisfies its alignment. Put it in `generate_memory.h` after `StructDecl`, because the tests need the same number:

```c file:memory/generate_memory.h
// ... existing StructDecl ...

/* C99 has no _Alignof: a type's alignment is the offset where it lands after one char. */
typedef struct { char c; FieldDecl value; } FieldDeclAlignProbe;
#define FIELD_DECL_ALIGN offsetof(FieldDeclAlignProbe, value)
```

Name the probe type rather than writing `struct { ... }` inside `offsetof`: C23 makes defining a new type there undefined. `offsetof` comes from `<stddef.h>`, which the header already includes.

In `memory/generate_memory.c`, add a stub after `parse_field` that casts all three arguments to `void` and returns `false`. In `generate_memory_test.c`, add this helper and test after the `ParseField` tests. The helper returns the result instead of asserting: utest's `ASSERT_*` and `EXPECT_*` macros write to the test's own result, so they compile only inside a `UTEST` body. The arena comes from the test, not the helper: the test reads `decl.fields` after the helper returns.

```c file:memory_test/generate_memory_test.c
// ... (keep the ParseField tests above)
static bool ParseStructText(const char *text, Arena *arena, StructDecl *decl)
{
    Parser p = {0};
    parser_init(&p, text, strlen(text));
    return parse_struct(&p, arena, decl);
}

UTEST(ParseStruct, ParsesOneFieldStruct)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Player { i32 hp }";
    StructDecl decl = {0};
    ASSERT_TRUE(ParseStructText(text, arena, &decl));
    EXPECT_EQ(7u, decl.name.start);
    EXPECT_EQ(6u, decl.name.length);
    ASSERT_EQ(1u, decl.field_count);
    ASSERT_TRUE(decl.fields != NULL);
    EXPECT_TRUE(spelling_is(text, decl.fields[0].name, "hp"));
    /* The test arena starts empty and page-aligned, so one slot is exactly one FieldDecl. */
    EXPECT_EQ(sizeof(FieldDecl), arena->used);
}
```

> [!failure] Red
> Save. `ParseStruct.ParsesOneFieldStruct` fails at `ASSERT_TRUE`; no field is read.

> [!success] Green
> Fake it. Hard-code the name, and take one slot from the arena for a hard-coded `hp` field: the test checks the slot and the arena cursor as well as the name. Rerun the test.

```c file:memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    (void)p;
    /* Fake: one hard-coded slot from the arena. */
    FieldDecl *field = arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN);
    field->type = SCHEMA_I32;
    field->name = (Token){ .kind = TOK_IDENTIFIER, .start = 20, .length = 2 };
    out->name = (Token){ .kind = TOK_IDENTIFIER, .start = 7, .length = 6 };
    out->fields = field;
    out->field_count = 1;
    return true;
}
```

Break the fake with a different struct name, which also moves the field:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, StoresTheNameAndTheField)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Enemy { i32 hp }";
    StructDecl decl = {0};
    ASSERT_TRUE(ParseStructText(text, arena, &decl));
    EXPECT_EQ(5u, decl.name.length);
    ASSERT_EQ(1u, decl.field_count);
    EXPECT_EQ(19u, decl.fields[0].name.start);
}
```

> [!failure] Red
> Name length `6` instead of `5`; field start `20` instead of `19`.

> [!success] Green
> Walk the grammar in order with the pieces you tested. **Ignore every result for now**: no test has asked for a rejection yet. Rerun `ParseStruct.*`.

```c file:memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    take(p, TOK_KW_STRUCT, NULL);
    take(p, TOK_IDENTIFIER, &out->name);
    take(p, TOK_LBRACE, NULL);
    FieldDecl *field = arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN);
    parse_field(p, field);
    take(p, TOK_RBRACE, NULL);
    out->fields = field;
    out->field_count = 1;
    return true;
}
```

#### Reject one wrong token at a time

Each of the next five tests breaks one ignored result. Each gets `true` from the code above, and each green adds one check. Every test gets the shared test arena (64 MB committed), so the allocation above can't fail. The `arena->used` checks decide where each new check goes: a header error must be found **before** the field slot is allocated, and a field error must give its slot back.

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsAMissingStructKeyword)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("Player { i32 hp }", arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingStructKeyword`: `EXPECT_FALSE` fails, and `arena.used` isn't `0`. The first `take` fails, but the function ignores it, allocates a slot, and parses the rest.

> [!success] Green
> Replace the first line, `take(p, TOK_KW_STRUCT, NULL);`, with a check that returns before anything is allocated:

```c file:memory/generate_memory.c
    if (!take(p, TOK_KW_STRUCT, NULL)) {
        return false;
    }
```

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsAMissingName)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct { i32 hp }", arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingName` gets `true`, and `arena.used` isn't `0`: the name `take` finds `{`, not an identifier, and its result is ignored.

> [!success] Green
> Wrap `take(p, TOK_IDENTIFIER, &out->name);` in `if (!take(...)) { return false; }` with the same arguments.

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsAMissingOpeningBrace)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct Player i32 hp }", arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingOpeningBrace` gets `true`, and `arena.used` isn't `0`: the brace `take` finds `i32` and leaves it for the field parser.

> [!success] Green
> Check `take(p, TOK_LBRACE, NULL)` the same way.

**Refactor with the suite green.** Three `if` blocks that each return `false` say "these must all succeed, in order". Merge them into one condition and rerun `ParseStruct.*`:

```c file:memory/generate_memory.c
    /* || stops at the first failed take, so the checks run in grammar order. */
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return false;
    }
```

`||` evaluates left to right and stops at the first operand that is true ([C99 §6.5.14](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). Each `!take(...)` is true only on failure, so the chain stops at the first wrong token and consumes nothing after it.

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsABadField)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct Player { i23 hp }", arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `ParseStruct.RejectsABadField` gets `true`, and `arena.used` isn't `0`: the header is valid, the slot is allocated, and the failed field parse is ignored.

> [!success] Green
> Save the arena cursor before allocating, and give the slot back when the field fails. Replace the lines from the allocation through `take(p, TOK_RBRACE, NULL);`:

```c file:memory/generate_memory.c
    // ... (keep the header checks joined by ||)
    /* Everything this struct allocates comes after mark. */
    const size_t mark = arena->used;
    FieldDecl *field = arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN);
    if (!parse_field(p, field)) {
        arena->used = mark;
        return false;
    }
    take(p, TOK_RBRACE, NULL);
    // ... (keep the three out-> assignments and return true)
```

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsAMissingClosingBrace)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct Player { i32 hp", arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingClosingBrace` gets `true`, and `arena.used` isn't `0`: the final `take` sees EOF, but its result is ignored.

> [!success] Green
> Join the closing brace to the field check, so either failure rewinds. Rerun `ParseStruct.*`. The whole function now reads:

```c file:memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    /* || stops at the first failed take. Check the header before allocating. */
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return false;
    }
    const size_t mark = arena->used;
    FieldDecl *field = arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN);
    if (!parse_field(p, field) || !take(p, TOK_RBRACE, NULL)) {
        /* A failed parse gives its slot back. */
        arena->used = mark;
        return false;
    }
    out->fields = field;
    out->field_count = 1;
    return true;
}
```

#### Bump the arena once per field

A second field breaks the one-field shortcut. Append this test after the rejection tests:

```c file:memory_test/generate_memory_test.c
// ... (keep the earlier ParseStruct tests)
UTEST(ParseStruct, ParsesEveryField)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Player { i32 ammo i32 hp }";
    StructDecl decl = {0};
    ASSERT_TRUE(ParseStructText(text, arena, &decl));
    ASSERT_EQ(2u, decl.field_count);
    ASSERT_TRUE(decl.fields != NULL);
    EXPECT_TRUE(spelling_is(text, decl.fields[0].name, "ammo"));
    EXPECT_TRUE(spelling_is(text, decl.fields[1].name, "hp"));
    /* Two slots back to back: no padding between them. */
    EXPECT_EQ(2 * sizeof(FieldDecl), arena->used);
}
```

> [!failure] Red
> Run `ParseStruct.ParsesEveryField`. After `ammo`, the one-field parser demands `}` but sees the next `i32`. The parse fails even though the arena has room.

> [!success] Green
> Replace everything after the header checks with the loop below. Rerun `ParseStruct.*`: both fields fit exactly and stay in declaration order.

The [bump allocator](../memory/arena.c) aligns the first slot and advances the cursor by `sizeof(FieldDecl)`. That size is a multiple of the type's alignment, so there's no padding between slots. `parse_field` fills a slot and advances the lexer without allocating; nothing else can move the cursor between those slots. That's what lets emitters use `fields[i]` without any capacity bookkeeping or copies.

This green also adds one guard no test has asked for yet: `field == NULL`. No test so far runs out of room, but a loop eventually will, and without the guard that red would be a write through a null pointer in `parse_field`, not a failed assertion. The exhaustion test below pins it.

```c file:memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    // ... (keep the three header checks above this mark)
    const size_t mark = arena->used;
    FieldDecl *first = NULL;
    size_t field_count = 0;

    while (p->current.kind != TOK_RBRACE) {
        /* Nothing else allocates here, so successive slots are contiguous. */
        FieldDecl *field = arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN);
        if (field == NULL || !parse_field(p, field)) {
            /* Drop every slot from this struct, not just the last one. */
            arena->used = mark;
            return false;
        }
        if (first == NULL) {
            first = field;
        }
        ++field_count;
    }
    take(p, TOK_RBRACE, NULL); /* The loop stopped only because this matches. */
    out->fields = first;
    out->field_count = field_count;
    return true;
}
```

**Why this works: trace it.** Here is every step for `struct Player { i32 ammo i32 hp }` (33 bytes). Spans are `[start, end)` byte offsets.

| Step | Code running | `current` before | What happens | `current` after |
| --- | --- | --- | --- | --- |
| 1 | `parser_init` | — | first token read | `struct` `[0,6)` |
| 2 | `take(KW_STRUCT)` | `struct` | matches, consumed | `Player` `[7,13)` |
| 3 | `take(IDENTIFIER, &out->name)` | `Player` | name = `{7, 6}` | `{` `[14,15)` |
| 4 | `take(LBRACE)` | `{` | matches, consumed | `i32` `[16,19)` |
| 5 | `while` test | `i32` | not `}`, enter loop | `i32` |
| 6 | `parse_field` | `i32`, `ammo` | fields[0] = `{I32, {20, 4}}` | `i32` `[25,28)` |
| 7 | `++field_count`, `while` test | `i32` | count = 1, not `}`, loop again | `i32` |
| 8 | `parse_field` | `i32`, `hp` | fields[1] = `{I32, {29, 2}}` | `}` `[32,33)` |
| 9 | `++field_count`, `while` test | `}` | count = 2, **is** `}`, leave loop | `}` |
| 10 | `take(RBRACE)` | `}` | matches, consumed | EOF `[33,33)` |

**Why the loop ends.** A successful `parse_field` consumes two tokens. At EOF or a lexer error, `parse_field` rejects the token if the slot allocation succeeds; otherwise the allocation itself fails. Either way, the parser rewinds and returns `false`. An immediate `}` is different: the loop runs zero times. The next test is about that case.

#### Require at least one field

The loop broke something the one-field version got right for free. Append this test after `ParsesEveryField`:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsAnEmptyStruct)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct Player { }", arena, &decl));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails. `current` is `}` on the first `while` test, so the loop never runs and the parse "succeeds" with zero fields. The one-field version rejected this because `parse_field` refused `}`.

The grammar says `field+`, one or more, and C agrees: a struct needs at least one member ([C99 §6.7.2.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf), *struct-declaration-list*). An empty `typedef struct { } Player;` wouldn't compile in MSVC.

> [!success] Green
> Add this check between the loop and the final `take`. Rerun `ParseStruct.*`.

```c file:memory/generate_memory.c
    // ... (keep the while loop above)
    /* field+ requires at least one field. An empty body allocated nothing. */
    if (field_count == 0) {
        return false;
    }
    take(p, TOK_RBRACE, NULL); /* The loop stopped only because this matches. */
    // ... (keep the out-> assignments and return true)
```

#### Check exhaustion and rewind

Append this test after `RejectsAnEmptyStruct` in `generate_memory_test.c`. The input is still valid, but the arena fits only the first field. The shared test arena is far too big for that, so the test takes exactly one `FieldDecl` from it and builds a small arena over those bytes with `arena_init`. Predict how many bytes will remain in use after the second allocation fails.

```c file:memory_test/generate_memory_test.c
// ... (keep the exact-fit test above)
UTEST(ParseStruct, RewindsWhenTheNextFieldDoesNotFit)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Player { i32 ammo i32 hp }";
    /* A small arena over one FieldDecl of the test arena: room for ammo, not hp. */
    Arena one_field;
    arena_init(&one_field, arena_alloc(arena, sizeof(FieldDecl), FIELD_DECL_ALIGN), sizeof(FieldDecl));
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText(text, &one_field, &decl));
    EXPECT_EQ(0u, one_field.used);
}
```

Run `out\memory_test.exe --filter=ParseStruct.*` (POSIX: `out/memory_test '--filter=ParseStruct.*'`). It passes on the first run: the `field == NULL` guard from the loop green already handles it. The two-field test passes, and the one-slot test rejects the same text and restores the cursor to zero. Mutation check: delete `arena->used = mark;` inside the loop and rerun; this test fails with `one_field.used` equal to `sizeof(FieldDecl)` (`Actual : 0 vs 32` under clang at this point; 56 once §3.11 grows `FieldDecl`), the slot `ammo` kept. Restore the line. The arena's byte budget is not a grammar limit.

For a syntax-failure variation, copy the rewind test, give it two slots, and change the second type from `i32` to `i23`. Now the second allocation fits but `parse_field` fails. Expect the same `false` and zero cursor. Discard the output on failure; rewinding the arena does not rewind the lexer.

### 3.8 Back outside: finish `parse_schema`

![parse_schema: in valid text, current is EOF after parse_struct, so it returns 1. With an extra closing brace, parse_struct still succeeds but current is the extra brace, so it returns 0.](diagrams/parse-schema.svg)

Delete the `UTEST_SKIP` line from `ParseSchema.RejectsAnUnknownType`.

> [!failure] Red
> Run `ParseSchema.*`: the fake still returns `true`.

> [!success] Green
> Replace the fake with the pieces you built. Rerun everything.

```c file:memory/generate_memory.c
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)
{
    Parser p;
    parser_init(&p, source, length);
    return parse_struct(&p, arena, out);
}
```

Now that `parse_schema` really fills the arena, strengthen `ParseSchema.ParsesOneFieldStruct`: change its success and count checks to `ASSERT_TRUE` and `ASSERT_EQ`, then add `ASSERT_TRUE(decl.fields != NULL);` and `EXPECT_TRUE(spelling_is(text, decl.fields[0].name, "hp"));` after them. This checks that the public entry point passes the caller's arena through to the field parser.

One rule of the grammar is still missing, the `EOF` in `file = struct_definition EOF`:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseSchema tests)

UTEST(ParseSchema, RejectsTextAfterTheStruct)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Player { i32 hp } }";
    StructDecl decl = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &decl));
    EXPECT_EQ(0u, arena->used);
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the text *starts* with a valid struct, a **valid prefix**, so `parse_struct` returns `true`.

> [!success] Green
> Require EOF after the struct. If trailing text invalidates an otherwise successful parse, rewind its allocations too. Replace `parse_schema` again and rerun every suite.

```c file:memory/generate_memory.c
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)
{
    const size_t mark = arena->used;
    Parser p;
    parser_init(&p, source, length);
    if (!parse_struct(&p, arena, out) || p.current.kind != TOK_EOF) {
        arena->used = mark;
        return false;
    }
    return true;
}
```

**Why this works.** By the invariant, when `parse_struct` succeeds, `current` is the first token after the struct. In a valid file that can only be `TOK_EOF`.

### 3.9 Parse multiple structs in one string

The EOF check from §3.8 works for one definition, but now `struct Stats { i32 hp } struct Player { i32 ammo }` should succeed too. Change the file rule to `file = struct_definition+ EOF`. Keep `parse_struct` responsible for just one definition. Its caller, `parse_schema`, will append each completed definition to a `Schema`. Allocate the struct nodes in the same arena as their field arrays. Each node is allocated before its field loop, so it doesn't interrupt the run of field slots. Existing addresses don't change when another definition is added.

In `generate_memory.h`, tag the existing `StructDecl` (`typedef struct StructDecl { ... } StructDecl;`) and add `struct StructDecl *next;` at its end. Put the `Schema` typedef after it and replace the existing `parse_schema` declaration. Next to the `FieldDeclAlignProbe`, add the same probe for the struct nodes `parse_schema` will allocate: `typedef struct { char c; StructDecl value; } StructDeclAlignProbe;` and `#define STRUCT_DECL_ALIGN offsetof(StructDeclAlignProbe, value)`. In `generate_memory_test.c`, change `parse_schema` callers to pass `&doc` for a `Schema doc = {0};`. Where the test inspects the old `decl`, assert success and a non-null `doc.first_struct`, then inspect that node (`doc.first_struct->field_count`, for example). `ParseStruct` tests still use `StructDecl` directly. Emitter tests come later: [§4.1](#4.1%20%60Text%60:%20append%20formatted%20output%20to%20arena%20memory) starts them on in-memory text.

```c file:memory/generate_memory.h
// ... (after StructDecl)
typedef struct {
    StructDecl *first_struct;
    size_t struct_count;
} Schema;

// ... (keep Parser and the other declarations)
bool parse_schema(const char *source, size_t length, Arena *arena, Schema *out);
```

Append to `generate_memory_test.c` after the parser tests. Different names reveal a list accidentally built in reverse order. The exhaustion test builds a small arena over a slice of the test arena, as `RewindsWhenTheNextFieldDoesNotFit` did, and reserves 64 bytes of it *before* parsing. On a 64-bit target the remaining bytes fit the first struct node and its one field, but not the second node. `parse_struct` can only rewind its own slots; `parse_schema` must rewind the whole document.

```c file:memory_test/generate_memory_test.c
// ... (keep the existing ParseStruct tests)
UTEST(SchemaDocument, KeepsTwoDefinitionsInOrder)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { i32 ammo }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, arena, &doc));
    ASSERT_EQ(2u, doc.struct_count);
    const StructDecl *first = doc.first_struct;
    ASSERT_TRUE(first != NULL);
    ASSERT_TRUE(first->next != NULL);
    EXPECT_TRUE(spelling_is(text, first->name, "Stats"));
    EXPECT_TRUE(spelling_is(text, first->next->name, "Player"));
    EXPECT_EQ(1u, first->field_count);
    EXPECT_EQ(1u, first->next->field_count);
    EXPECT_TRUE(first->next->next == NULL);
}

UTEST(SchemaDocument, RollsBackOnArenaExhaustion)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { i32 ammo }";
    const size_t reserved_bytes = 64;
    const size_t first_struct_bytes = sizeof(StructDecl) + sizeof(FieldDecl);
    const size_t small_bytes = reserved_bytes + first_struct_bytes;
    Arena small;
    arena_init(&small, arena_alloc(arena, small_bytes, STRUCT_DECL_ALIGN), small_bytes);
    ASSERT_TRUE(arena_alloc(&small, reserved_bytes, 1) != NULL);
    const size_t before = small.used;
    Schema doc = { .first_struct = NULL, .struct_count = 99 };
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, &small, &doc));
    EXPECT_EQ(before, small.used);
    EXPECT_TRUE(doc.first_struct == NULL);
    EXPECT_EQ(99u, doc.struct_count);
}
```

In `generate_memory.c`, replace the one-struct `parse_schema` definition with the loop below. For the first run, preserve the old one-struct rule by adding this temporary guard as the **first statement inside the `while`**: `if (doc.struct_count == 1) { arena->used = mark; return false; }`. Single-definition tests can still pass with the new API.

> [!failure] Red
> Run `out\memory_test.exe --filter=SchemaDocument.*` (POSIX: `out/memory_test '--filter=SchemaDocument.*'`). `KeepsTwoDefinitionsInOrder` fails at `ASSERT_TRUE` because the first definition filled the only slot the temporary rule allows.

> [!success] Green
> Remove the temporary guard. Now every valid definition is appended until EOF. Run `SchemaDocument.*` and the earlier parser suites.

```c file:memory/generate_memory.c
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
        StructDecl *node = arena_alloc(arena, sizeof(*node), STRUCT_DECL_ALIGN);
        if (node == NULL || !parse_struct(&p, arena, node)) {
            arena->used = mark;
            return false;
        }
        node->next = NULL;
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

### 3.10 Resolve names against completed definitions

Change the successful fixture's second definition to `struct Player { Stats stats }`. `Stats` isn't a new built-in keyword; it's the spelling of the earlier definition. `FieldDecl` should hold a `SCHEMA_STRUCT` tag and a pointer to that exact node. At this stage, definitions can refer **only to earlier completed definitions**, including through pointers later on. This intentionally rejects forward references and self-references.

In `generate_memory.h`, add `SCHEMA_STRUCT` to `SchemaType`, add `const struct StructDecl *record_type;` to `FieldDecl` after `name`, and add `const Schema *visible;` to `Parser` after `current`. In `parser_init`, set `p->visible = NULL` so direct helper tests still work. In `parse_schema`, set `p.visible = &doc` just after `parser_init`. Keep the append **after** `parse_struct` succeeds so that the current definition is never visible to its own fields.

Copy `KeepsTwoDefinitionsInOrder` to a new `SchemaDocument.ResolvesAnEarlierType` test. Change the fixture as above; after the existing assertions, read `first->next->fields[0]`. Expect its `type` to be `SCHEMA_STRUCT` and its `record_type` to equal `first`.

```c file:memory_test/generate_memory_test.c
// ... existing SchemaDocument.KeepsTwoDefinitionsInOrder ...

UTEST(SchemaDocument, ResolvesAnEarlierType)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { Stats stats }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, arena, &doc));
    ASSERT_EQ(2u, doc.struct_count);
    const StructDecl *first = doc.first_struct;
    ASSERT_TRUE(first != NULL);
    ASSERT_TRUE(first->next != NULL);
    EXPECT_TRUE(spelling_is(text, first->name, "Stats"));
    EXPECT_TRUE(spelling_is(text, first->next->name, "Player"));
    EXPECT_EQ(1u, first->field_count);
    EXPECT_EQ(1u, first->next->field_count);
    EXPECT_TRUE(first->next->next == NULL);

    const FieldDecl *stats = &first->next->fields[0];
    EXPECT_EQ(SCHEMA_STRUCT, stats->type);
    EXPECT_TRUE(stats->record_type == first);
}
```

> [!failure] Red
> `ResolvesAnEarlierType` stops at `ASSERT_TRUE`: `parse_field` knows only the two built-ins.

**Park it and go one level in.** `parse_field` needs to ask "is this word the name of an earlier definition?", and nothing answers that yet. Park the test with `UTEST_SKIP("parked: needs find_struct");` as its first statement and build the lookup on its own.

#### `find_struct`: look up an earlier definition

Declare it in `generate_memory.h` after `Parser`:

```c file:memory/generate_memory.h
/* The visible definition spelled like name, or NULL. */
const StructDecl *find_struct(const Parser *p, Token name);
```

Add a stub to `generate_memory.c`, before `parse_field`, that casts both parameters to `void` and returns `NULL`. These tests build the visible definitions by hand, like the `SpellingIs` tests build tokens, so each one controls which names exist and where they're spelled:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(FindStruct, FindsAVisibleDefinition)
{
    /* The definition's name is at offset 0; the name being looked up is at offset 6. */
    const char text[] = "Stats Stats";
    StructDecl stats = { .name = { .kind = TOK_IDENTIFIER, .start = 0, .length = 5 } };
    const Schema doc = { .first_struct = &stats, .struct_count = 1 };
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    p.visible = &doc;
    const Token name = { .kind = TOK_IDENTIFIER, .start = 6, .length = 5 };
    EXPECT_TRUE(find_struct(&p, name) == &stats);
}
```

> [!failure] Red
> The stub returns `NULL`, not `&stats`.

> [!success] Green
> Fake it: return the first visible definition.

```c file:memory/generate_memory.c
const StructDecl *find_struct(const Parser *p, Token name)
{
    (void)name;
    return p->visible->first_struct;
}
```

```c file:memory_test/generate_memory_test.c
// ... (your existing FindStruct tests)

UTEST(FindStruct, ReturnsNullForAnotherName)
{
    const char text[] = "Stats Enemy";
    StructDecl stats = { .name = { .kind = TOK_IDENTIFIER, .start = 0, .length = 5 } };
    const Schema doc = { .first_struct = &stats, .struct_count = 1 };
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    p.visible = &doc;
    const Token name = { .kind = TOK_IDENTIFIER, .start = 6, .length = 5 };
    EXPECT_TRUE(find_struct(&p, name) == NULL);
}
```

> [!failure] Red
> The fake returns `&stats` for `Enemy`.

> [!success] Green
> Compare the first definition's spelling with the name's. Rerun `FindStruct.*`.

```c file:memory/generate_memory.c
const StructDecl *find_struct(const Parser *p, Token name)
{
    const StructDecl *s = p->visible->first_struct;
    /* Compare source bytes, not token offsets: the two spellings live at different offsets. */
    if (s->name.length == name.length &&
        memcmp(p->lex.source + s->name.start, p->lex.source + name.start, name.length) == 0) {
        return s;
    }
    return NULL;
}
```

Same length, so the five-byte name `Enemy` reaches `memcmp`; a different length stops at the first comparison, as in `spelling_is`. Now a definition that isn't first:

```c file:memory_test/generate_memory_test.c
// ... (your existing FindStruct tests)

UTEST(FindStruct, SearchesPastTheFirstDefinition)
{
    const char text[] = "Stats Player Player";
    StructDecl player = { .name = { .kind = TOK_IDENTIFIER, .start = 6, .length = 6 } };
    StructDecl stats = { .name = { .kind = TOK_IDENTIFIER, .start = 0, .length = 5 }, .next = &player };
    const Schema doc = { .first_struct = &stats, .struct_count = 2 };
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    p.visible = &doc;
    const Token name = { .kind = TOK_IDENTIFIER, .start = 13, .length = 6 };
    EXPECT_TRUE(find_struct(&p, name) == &player);
}
```

> [!failure] Red
> `NULL`: only `Stats` is compared.

> [!success] Green
> Turn the single comparison into a walk along `next`. Rerun `FindStruct.*`.

```c file:memory/generate_memory.c
const StructDecl *find_struct(const Parser *p, Token name)
{
    for (const StructDecl *s = p->visible->first_struct; s != NULL; s = s->next) {
        /* Compare source bytes, not token offsets: the two spellings live at different offsets. */
        if (s->name.length == name.length &&
            memcmp(p->lex.source + s->name.start, p->lex.source + name.start, name.length) == 0) {
            return s;
        }
    }
    return NULL;
}
```

Last, the parser that no document is using. `parser_init` sets `visible` to `NULL`, and every direct `ParseField` and `ParseStruct` test parses that way:

```c file:memory_test/generate_memory_test.c
// ... (your existing FindStruct tests)

UTEST(FindStruct, ReturnsNullWithoutAVisibleSchema)
{
    const char text[] = "Stats";
    Parser p = {0};
    parser_init(&p, text, sizeof(text) - 1);
    const Token name = { .kind = TOK_IDENTIFIER, .start = 0, .length = 5 };
    EXPECT_TRUE(find_struct(&p, name) == NULL);
}
```

Add the guard **before** running this test. Without it, the loop reads `p->visible->first_struct` through a null pointer: the red would be a crash, not a failed assertion. Insert this at the top of `find_struct`, then run `FindStruct.*`; all four pass:

```c file:memory/generate_memory.c
    /* parser_init leaves visible NULL: a parser outside parse_schema has no definitions. */
    if (p->visible == NULL) {
        return NULL;
    }
```

#### Use the lookup in `parse_field`

Delete the `UTEST_SKIP` line from `ResolvesAnEarlierType`.

> [!failure] Red
> It stops at `ASSERT_TRUE` as before: `parse_field` doesn't call the lookup yet.

> [!success] Green
> In `parse_field`, replace the type-selection block with the lookup below. Keep the two `take` calls. Rerun `SchemaDocument.*`, `ParseField.*`, and `FindStruct.*`.

```c file:memory/generate_memory.c
bool parse_field(Parser *p, FieldDecl *out)
{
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

There's still no `p->current.kind != TOK_IDENTIFIER` check (see §3.6). A definition's name was stored by a `take(p, TOK_IDENTIFIER, ...)`, and the lexer gives the same bytes the same kind, so any token `find_struct` matches is an identifier too. The type `take` after the lookup still can't fail.

Add `SchemaDocument.RejectsAForwardType`: swap the two definitions from `ResolvesAnEarlierType` and expect `false`. This should already pass. Then try `struct Stats { i32 hp } struct Stats { i32 ammo }` in `SchemaDocument.RejectsADuplicateDefinition`, also expecting `false`.

```c file:memory_test/generate_memory_test.c
// ... existing SchemaDocument.ResolvesAnEarlierType ...

UTEST(SchemaDocument, RejectsAForwardType)
{
    Arena *arena = test_arena_reset();
    /* Player names Stats before Stats is complete. */
    const char text[] = "struct Player { Stats stats } struct Stats { i32 hp }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}

UTEST(SchemaDocument, RejectsADuplicateDefinition)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Stats { i32 ammo }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}
```

> [!failure] Red
> `RejectsADuplicateDefinition` gets `true`: both definitions parse, but publishing the second would make `Stats` ambiguous.

> [!success] Green
> In `parse_struct`, after the header checks and before the arena mark, refuse a name that's already visible. Rerun `SchemaDocument.*`.

```c file:memory/generate_memory.c
    // ... (keep the header checks joined by ||)
    /* The current definition isn't visible yet, so this finds only earlier ones. */
    if (find_struct(p, out->name) != NULL) {
        return false;
    }
    const size_t mark = arena->used;
    // ... (keep the field loop and the rest)
```

A struct can also collide with a built-in. `i32` is an identifier token, so the name `take` accepts it, and every later `i32` field would be ambiguous:

```c file:memory_test/generate_memory_test.c
// ... (your existing ParseStruct tests)

UTEST(ParseStruct, RejectsABuiltinStructName)
{
    Arena *arena = test_arena_reset();
    StructDecl decl = {0};
    EXPECT_FALSE(ParseStructText("struct i32 { u32 hp }", arena, &decl));
    EXPECT_FALSE(ParseStructText("struct u32 { i32 hp }", arena, &decl));
}
```

> [!failure] Red
> Both calls return `true`: nothing checks a struct name against the built-in spellings.

> [!success] Green
> Add the check right after the duplicate check. Rerun `ParseStruct.*` and `SchemaDocument.*`.

```c file:memory/generate_memory.c
    // ... (keep the duplicate check)
    if (spelling_is(p->lex.source, out->name, "i32") ||
        spelling_is(p->lex.source, out->name, "u32")) {
        return false;
    }
    const size_t mark = arena->used;
```

The built-ins are still a small fixed mapping to C types; user-defined names come from the ordered list, not a growing enum. If you add more built-ins, share the spelling lookup between `parse_field` and the struct-name check.

### 3.11 Recognize a pointer or a fixed array

The base type answers “what kind of value?” The **field form** answers “one value, one pointer, or a fixed array of values?” This subset deliberately avoids full C declarator syntax. Accept these forms and reject combinations like `Stats *targets[3]`:

```text
field = type_name name | type_name "*" name | type_name name "[" DECIMAL "]"
```

Add `FieldForm` with `FIELD_VALUE`, `FIELD_POINTER`, and `FIELD_ARRAY` to `generate_memory.h` before `FieldDecl`. Add `FieldForm form;` and `size_t element_count;` to `FieldDecl` after `record_type`; keep the count `0` unless the form is an array. For each case below, start in `generate_memory_test.c` by using the same setup as `ResolvesAnEarlierType`, but inspect the first field of the second definition only after parse success. Keep these as separate tests:

| Test in `SchemaDocument` | `Player` body | Expect |
| --- | --- | --- |
| `ParsesAPointer` | `Stats *target` | `type == SCHEMA_STRUCT`, `record_type == first`, `form == FIELD_POINTER` |
| `ParsesAFixedArray` | `i32 scores[3]` | `type == SCHEMA_I32`, `form == FIELD_ARRAY`, `element_count == 3` |
| `RejectsZeroLengthArray` | `i32 scores[0]` | `false` |
| `RejectsPointerArray` | `Stats *targets[3]` | `false` |
| `RejectsMissingArrayBracket` | `i32 scores[3` | `false` (the fixture still has the closing `}` of `Player`) |
| `RejectsOverflowingArrayCount` | `i32 scores[99999999999999999999999999999999]` | `false` with a 64-bit `size_t` |

```c file:memory_test/generate_memory_test.c
// ... existing SchemaDocument.RejectsADuplicateDefinition ...

UTEST(SchemaDocument, ParsesAPointer)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { Stats *target }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, arena, &doc));
    const StructDecl *first = doc.first_struct;
    const FieldDecl *target = &first->next->fields[0];
    EXPECT_EQ(SCHEMA_STRUCT, target->type);
    EXPECT_TRUE(target->record_type == first);
    EXPECT_EQ(FIELD_POINTER, target->form);
    EXPECT_TRUE(spelling_is(text, target->name, "target"));
}

UTEST(SchemaDocument, ParsesAFixedArray)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { i32 scores[3] }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(text, sizeof(text) - 1, arena, &doc));
    const FieldDecl *scores = &doc.first_struct->next->fields[0];
    EXPECT_EQ(SCHEMA_I32, scores->type);
    EXPECT_EQ(FIELD_ARRAY, scores->form);
    EXPECT_EQ((size_t)3, scores->element_count);
    EXPECT_TRUE(spelling_is(text, scores->name, "scores"));
}

UTEST(SchemaDocument, RejectsZeroLengthArray)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { i32 scores[0] }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}

UTEST(SchemaDocument, RejectsPointerArray)
{
    Arena *arena = test_arena_reset();
    const char text[] = "struct Stats { i32 hp } struct Player { Stats *targets[3] }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}

UTEST(SchemaDocument, RejectsMissingArrayBracket)
{
    Arena *arena = test_arena_reset();
    /* The closing } belongs to Player, so only the ] is missing. */
    const char text[] = "struct Stats { i32 hp } struct Player { i32 scores[3 }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}

UTEST(SchemaDocument, RejectsOverflowingArrayCount)
{
    Arena *arena = test_arena_reset();
    /* 32 digits: larger than SIZE_MAX with a 64-bit size_t. */
    const char text[] = "struct Stats { i32 hp } struct Player { i32 scores[99999999999999999999999999999999] }";
    Schema doc = {0};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, arena, &doc));
}
```

The four `Rejects…` tests pass from the start: until `parse_field` accepts `*` and `[`, neither can appear in a field, so every one of these fixtures already fails to parse. Keep them anyway. Once the array form works, they pin what it must still refuse.

> [!failure] Red (pointer)
> `ParsesAPointer` fails: the field-name `take` sees `*`, not an identifier.

> [!success] Green (pointer)
> In `parse_field`, immediately after the type `take`, set `out->form = take(p, TOK_STAR, NULL) ? FIELD_POINTER : FIELD_VALUE;` and `out->element_count = 0;`. Keep the name `take` after that. A missing `*` leaves `current` alone. Run the pointer test and earlier suites.

> [!failure] Red (array)
> Now run `ParsesAFixedArray`. The name parses, but `[` remains; the next call to `parse_field` tries to read it as a type.

**Park it and go one level in.** To finish an array field, `parse_field` has to turn the digits between the brackets into a `size_t`. Park the test with `UTEST_SKIP("parked: needs positive_count");` as its first statement and build that conversion on its own.

#### `positive_count`: read a decimal span as a count

Declare it in `generate_memory.h` next to `parse_field`:

```c file:memory/generate_memory.h
/* Reads the decimal span digits into *out. False for 0 or a count that doesn't fit in size_t. */
bool positive_count(const char *source, Token digits, size_t *out);
```

Add a stub before `parse_field` in `generate_memory.c` that casts its parameters to `void` and returns `false`. Like the `SpellingIs` tests, these build the token by hand:

```c file:memory_test/generate_memory_test.c
// ... (your existing tests)

UTEST(PositiveCount, ReadsOneDigit)
{
    const Token digits = { .kind = TOK_DECIMAL, .start = 0, .length = 1 };
    size_t count = 0;
    EXPECT_TRUE(positive_count("3", digits, &count));
    EXPECT_EQ(3u, count);
}
```

> [!failure] Red
> The stub returns `false`; `count` stays `0`.

> [!success] Green
> Fake it: `*out = 3; return true;` (keep the other `(void)` casts).

```c file:memory_test/generate_memory_test.c
// ... (your existing PositiveCount tests)

UTEST(PositiveCount, ReadsEveryDigitOfTheSpan)
{
    /* The digits sit inside brackets, as in a field, so the span starts at 1. */
    const Token digits = { .kind = TOK_DECIMAL, .start = 1, .length = 3 };
    size_t count = 0;
    EXPECT_TRUE(positive_count("[255]", digits, &count));
    EXPECT_EQ(255u, count);
}
```

> [!failure] Red
> `count` is `3`.

> [!success] Green
> Accumulate one digit at a time: multiply what you have by ten, then add the next digit.

```c file:memory/generate_memory.c
bool positive_count(const char *source, Token digits, size_t *out)
{
    size_t count = 0;
    for (size_t i = 0; i < digits.length; ++i) {
        /* The lexer already proved every byte in this span is a decimal digit. */
        const size_t digit = (size_t)(source[digits.start + i] - '0');
        count = (count * 10) + digit;
    }
    *out = count;
    return true;
}
```

```c file:memory_test/generate_memory_test.c
// ... (your existing PositiveCount tests)

UTEST(PositiveCount, RejectsZero)
{
    const Token digits = { .kind = TOK_DECIMAL, .start = 0, .length = 1 };
    size_t count = 0;
    EXPECT_FALSE(positive_count("0", digits, &count));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: zero is read like any other count.

> [!success] Green
> Insert this check between the loop and `*out = count;`. A zero-length array isn't valid C ([C99 §6.7.5.2](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)).

```c file:memory/generate_memory.c
    // ... (keep the loop above)
    if (count == 0) {
        return false;
    }
    *out = count;
```

The last case is a count too large for `size_t`. On every 64-bit target in these lessons (x64 Windows, arm64 or x86-64 macOS and Linux) that's 64 bits, so `SIZE_MAX` is `18446744073709551615`. `(count * 10) + digit` is unsigned, so it wraps around instead of failing. `SIZE_MAX + 1` wraps to exactly `0`, which `RejectsZero`'s check would reject for the wrong reason. `SIZE_MAX + 2` wraps to `1`, a plausible count:

```c file:memory_test/generate_memory_test.c
// ... (your existing PositiveCount tests)

UTEST(PositiveCount, RejectsACountThatWraps)
{
    /* SIZE_MAX + 2 with a 64-bit size_t: without a check, this wraps to 1. */
    const char text[] = "18446744073709551617";
    const Token digits = { .kind = TOK_DECIMAL, .start = 0, .length = sizeof(text) - 1 };
    size_t count = 0;
    EXPECT_FALSE(positive_count(text, digits, &count));
}
```

> [!failure] Red
> `EXPECT_FALSE` fails: the wrapped count is `1`.

> [!success] Green
> Check that the next digit fits **before** appending it. Rerun `PositiveCount.*`.

Include `<stdint.h>` in `generate_memory.c` if it isn't already present, for `SIZE_MAX`. The decimal token already bounds the input: the helper never reads beyond that span. Before appending a digit, `(count * 10) + digit` must fit in `size_t`: subtract the digit from the maximum first, then divide the remaining budget by ten. For a maximum of 255, prefix `25` followed by `5` fits; prefix `25` followed by `6` does not.

```c file:memory/generate_memory.c
bool positive_count(const char *source, Token digits, size_t *out)
{
    size_t count = 0;
    for (size_t i = 0; i < digits.length; ++i) {
        /* The lexer already proved every byte in this span is a decimal digit. */
        const size_t digit = (size_t)(source[digits.start + i] - '0');
        /* Subtract before dividing so the check itself cannot wrap. */
        const size_t largest_prefix = (SIZE_MAX - digit) / 10;
        if (count > largest_prefix) {
            return false;
        }
        count = (count * 10) + digit;
    }
    if (count == 0) {
        return false;
    }
    *out = count;
    return true;
}
```

Pin the boundary, the `255` case at full size. Add `#include <stdint.h>` to `generate_memory_test.c` if `SIZE_MAX` is undeclared:

```c file:memory_test/generate_memory_test.c
// ... (your existing PositiveCount tests)

UTEST(PositiveCount, AcceptsTheLargestSize)
{
    /* SIZE_MAX with a 64-bit size_t: prefix 1844674407370955161 followed by 5 fits exactly. */
    const char text[] = "18446744073709551615";
    const Token digits = { .kind = TOK_DECIMAL, .start = 0, .length = sizeof(text) - 1 };
    size_t count = 0;
    ASSERT_TRUE(positive_count(text, digits, &count));
    EXPECT_EQ(SIZE_MAX, count);
}
```

It passes. Mutation check: change `count > largest_prefix` to `count >= largest_prefix`; this test fails. Restore it. The two large-number tests assume a 64-bit `size_t`, like every build in these lessons.

#### Finish the array form in `parse_field`

Delete the `UTEST_SKIP` line from `ParsesAFixedArray`.

> [!failure] Red (array)
> It fails as before: `[` is still left for the next field.

> [!success] Green (array)
> After taking the name, look for `[`. If present, require a non-pointer field, a positive decimal count, and `]`. Leave a following field's type untouched when there is no bracket. In `parse_field`, keep the base-type lookup, the type `take`, and the optional star, and replace the final `return take(p, TOK_IDENTIFIER, &out->name);` with:

```c file:memory/generate_memory.c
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

### 3.12 Predict, then check

Answer each question before opening the answers, then add the case as a `ParseSchema` test and run it.

1. `struct Player { hp i32 }`
2. `struct Player { i32 struct }`
3. `struct Player{i32 hp}` (no spaces)
4. `struct Player { i32 hp } // trailing comment`

> [!question]- Answers
> 1. `false`. `parse_field` looks at `hp`, which isn't a type spelling. Position decides meaning.
> 2. `false`. `struct` lexes as `TOK_KW_STRUCT`, so the name `take` in `parse_field` refuses it. Keywords can't be field names.
> 3. `true`. The lexer splits words at punctuation, so the tokens are the same as with spaces.
> 4. `true`. The lexer skips comments, so the token after `}` is `TOK_EOF`.

**Your turn: duplicate names.** `struct Player { i32 hp i32 hp }` parses as two fields today, but the C compiler would reject the generated struct ("redefinition"). Write `ParseStruct.RejectsDuplicateFieldNames`, see it fail with `true`, and make it pass. You'll need to compare two token spans; decide whether that deserves its own function with its own tests (say, `same_spelling(source, a, b)`), and whether the check belongs inside the loop or after it.

**What §3 proved.** Each function does its one job, and the tests list every input it handles. The spans these functions store are checked by the emitter tests in §4.

## 4. Emit memory.h one line at a time

The emitter turns a `StructDecl` back into C. Its target for the V2 fixture, which §6 writes to `out/generated/player-v2/memory.h`:

```c
#ifndef GENERATED_MEMORY_H
#define GENERATED_MEMORY_H

#include <stdint.h>

typedef struct {
    int32_t ammo;
    int32_t hp;
} Player;

typedef struct {
    Player region_Player;
} EngineMemory;

#endif
```

![emit_struct: the spans fields[0].name {20,4}, fields[1].name {29,2} and name {7,6} become the lines "int32_t ammo;", "int32_t hp;" and "} Player;" through %.*s.](diagrams/emit-struct.svg)

Each emitter is public and takes an already-parsed `StructDecl`, so its tests are only about text. Emitters don't write files. Each one appends to a `Text`: a character buffer taken from an arena, with a length and a capacity. Three things follow from that:

- **Tests compare in memory.** `EXPECT_STREQ` reads `text.data` directly. No scratch file, no read-back helper, nothing to clean up.
- **A whole file exists before anything touches the disk.** §6 builds all three outputs, then writes each with one platform call. A template that fails to load leaves no half-written header behind.
- **The arena sets the limit.** A text that runs out of room is a `false` the caller can report, not a write past a buffer.

### 4.1 `Text`: append formatted output to arena memory

Add the type and its two functions to `generate_memory.h`, after the parser declarations:

```c file:memory/generate_memory.h
// ... existing parser declarations ...

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} Text;

/* Takes capacity bytes from arena: room for capacity - 1 characters and the terminator. */
bool text_init(Text *text, Arena *arena, size_t capacity);
/* Appends printf-style output. On overflow returns false and leaves the text unchanged. */
bool text_append(Text *text, const char *format, ...);
```

`data` is always terminated at `length`, so a test can hand `text.data` to `EXPECT_STREQ` and a writer can hand `length` bytes to `write_file`. `capacity` counts the terminator's byte too.

**`text_init`.** Add a stub that casts its parameters to `void` and returns `false`. Then the first test, in `generate_memory_test.c` after the parser tests:

```c file:memory_test/generate_memory_test.c
// ... existing parser tests ...

UTEST(TextInit, StartsEmptyInsideTheArena)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 16));
    EXPECT_EQ(0u, text.length);
    EXPECT_EQ(16u, text.capacity);
    EXPECT_TRUE((unsigned char *)text.data == arena->base);
    EXPECT_EQ(16u, arena->used);
    /* The test arena is poisoned with 0xCD, so an empty string proves text_init wrote the terminator. */
    EXPECT_STREQ("", text.data);
}
```

> [!failure] Red
> Save. `TextInit.StartsEmptyInsideTheArena` stops at `ASSERT_TRUE`: the stub returns `false`.

> [!success] Green
> Take the bytes from the arena, terminate them, and fill in the struct. Add `#include <stdarg.h>` and `#include <stdio.h>` to `generate_memory.c` now; `text_append` needs both. Rerun.

```c file:memory/generate_memory.c
bool text_init(Text *text, Arena *arena, size_t capacity)
{
    /* Characters need no alignment beyond 1. */
    char *data = arena_alloc(arena, capacity, 1);
    data[0] = '\0';
    *text = (Text){ .data = data, .length = 0, .capacity = capacity };
    return true;
}
```

Mutation check: delete `data[0] = '\0';` and save, which runs the **whole** suite. The `EXPECT_STREQ` fails, because the first byte is `0xCD`, poison from whatever an earlier test used. Run it alone with `--filter=TextInit.*` and it may pass: only bytes a previous test used are poisoned, and a fresh page reads as zeros. Restore the line.

The next test asks for more than the arena has. Build a small arena over 8 bytes of the test arena, the same way §3.7's `RewindsWhenTheNextFieldDoesNotFit` did:

```c file:memory_test/generate_memory_test.c
// ... existing TextInit.StartsEmptyInsideTheArena ...

UTEST(TextInit, RefusesACapacityTheArenaCannotGive)
{
    Arena *arena = test_arena_reset();
    Arena small;
    arena_init(&small, arena_alloc(arena, 8, 1), 8);
    Text text = {0};
    EXPECT_FALSE(text_init(&text, &small, 16));
    EXPECT_EQ(0u, small.used);
}
```

This is a guard that must come **before** its test runs. Without it, `arena_alloc` returns `NULL` and `data[0] = '\0'` writes through it: a crash, not a failed assertion. Add the check after the allocation, then run `TextInit.*`; both pass.

```c file:memory/generate_memory.c
    char *data = arena_alloc(arena, capacity, 1);
    /* Check before the terminator write below. */
    if (data == NULL) {
        return false;
    }
    data[0] = '\0';
```

Mutation check: change that `return false;` to `return true;`. `EXPECT_FALSE` fails, and nothing writes through `NULL`, because the function still returns before the write. Restore it.

**`text_append`.** Stub: `(void)text; (void)format; return false;`.

```c file:memory_test/generate_memory_test.c
// ... existing TextInit tests ...

UTEST(TextAppend, AppendsPlainText)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 16));
    EXPECT_TRUE(text_append(&text, "hp"));
    EXPECT_STREQ("hp", text.data);
    EXPECT_EQ(2u, text.length);
}
```

> [!failure] Red
> Three failures: `false`, `""` instead of `"hp"`, and length `0`.

> [!success] Green
> Fake it: copy exactly `"hp"` and its terminator.

```c file:memory/generate_memory.c
bool text_append(Text *text, const char *format, ...)
{
    (void)format;
    memcpy(text->data, "hp", 3);
    text->length = 2;
    return true;
}
```

A second append breaks it:

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

UTEST(TextAppend, AppendsAfterExistingText)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 16));
    ASSERT_TRUE(text_append(&text, "ammo"));
    EXPECT_TRUE(text_append(&text, " hp"));
    EXPECT_STREQ("ammo hp", text.data);
    EXPECT_EQ(7u, text.length);
}
```

> [!failure] Red
> `"hp"` instead of `"ammo hp"`, and length `2`.

> [!success] Green
> Copy the format string to the end of the text. Rerun `TextAppend.*`.

```c file:memory/generate_memory.c
bool text_append(Text *text, const char *format, ...)
{
    const size_t length = strlen(format);
    /* length + 1 copies the terminator too. */
    memcpy(text->data + text->length, format, length + 1);
    text->length += length;
    return true;
}
```

Every emitter will pass arguments: a type name, a span's length and bytes. The copy above prints the `%` codes themselves:

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

UTEST(TextAppend, FormatsItsArguments)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 32));
    /* "hp }" stands in for a span: %.*s prints only its first 2 bytes. */
    EXPECT_TRUE(text_append(&text, "    %s %.*s;\n", "int32_t", 2, "hp }"));
    EXPECT_STREQ("    int32_t hp;\n", text.data);
}
```

> [!failure] Red
> The text is the format itself, `"    %s %.*s;\n"`.

> [!success] Green
> Format with [`vsnprintf`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.19.6.12), the `va_list` form of `snprintf`. Rerun `TextAppend.*`.

```c file:memory/generate_memory.c
bool text_append(Text *text, const char *format, ...)
{
    /* Bytes left, including the one the terminator needs. */
    const size_t remaining = text->capacity - text->length;
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(text->data + text->length, remaining, format, args);
    va_end(args);
    text->length += (size_t)written;
    return true;
}
```

`vsnprintf` writes at most `remaining` bytes, terminator included, and returns how many characters the **whole** output needed, not how many it wrote. MSVC's `vsnprintf` follows the C99 rule since Visual Studio 2015; the older `_vsnprintf` doesn't ([Microsoft: `vsnprintf`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/vsnprintf-vsnprintf-vsnprintf-l-vsnwprintf-vsnwprintf-l)). That return value is how the next test catches overflow.

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

UTEST(TextAppend, RefusesTextThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 8));
    ASSERT_TRUE(text_append(&text, "hp"));
    /* 2 + 6 characters need 9 bytes with the terminator; the text has 8. */
    EXPECT_FALSE(text_append(&text, " ammo;"));
    EXPECT_EQ(2u, text.length);
}
```

Work it through: capacity `8`, length `2`, so `remaining` is `6`. `" ammo;"` is 6 characters and needs 7 bytes with its terminator. `vsnprintf` writes `" ammo"` and a terminator into the 6 bytes, and returns `6`.

> [!failure] Red
> `EXPECT_FALSE` fails, and the length is `8` (`Actual : 2 vs 8`): the code added the 6 characters it *wanted* to write. No byte past the buffer was written; `vsnprintf` never writes more than `remaining`. The bug is in the bookkeeping.

> [!success] Green
> Refuse when the output didn't fit: `written` characters need `written + 1` bytes, so `written >= remaining` means overflow. A negative `written` is an encoding error; no format in this lesson produces one, so that half isn't test-driven. Insert this between `va_end` and the length update:

```c file:memory/generate_memory.c
    va_end(args);
    if (written < 0 || (size_t)written >= remaining) {
        return false;
    }
    text->length += (size_t)written;
```

The length is right now, but look at the bytes:

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

UTEST(TextAppend, KeepsTheTextUnchangedOnOverflow)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 8));
    ASSERT_TRUE(text_append(&text, "hp"));
    ASSERT_FALSE(text_append(&text, " ammo;"));
    EXPECT_STREQ("hp", text.data);
}
```

> [!failure] Red
> `Expected : "hp"`, `Actual : "hp ammo"`. `vsnprintf` wrote the part that fit, and the terminator moved with it.

> [!success] Green
> Put the terminator back at the old length before returning `false`. Rerun `TextAppend.*`.

```c file:memory/generate_memory.c
    if (written < 0 || (size_t)written >= remaining) {
        /* vsnprintf wrote what fit; cut it off so the text reads as before the call. */
        text->data[text->length] = '\0';
        return false;
    }
```

Last, the exact fit, one character shorter than the refused append:

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

UTEST(TextAppend, FillsTheLastByteBeforeTheTerminator)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 8));
    ASSERT_TRUE(text_append(&text, "hp"));
    /* 2 + 5 characters and the terminator are exactly 8 bytes. */
    EXPECT_TRUE(text_append(&text, " ammo"));
    EXPECT_STREQ("hp ammo", text.data);
}
```

It passes. Mutation check: change `(size_t)written >= remaining` to `(size_t)written >= remaining - 1`; this test fails. Change it to `(size_t)written > remaining` instead and `RefusesTextThatDoesNotFit` fails. The two tests pin the boundary from both sides. Restore it.

### 4.2 `emit_struct`

Declare it in `generate_memory.h`, after `text_append`:

```c file:memory/generate_memory.h
bool emit_struct(Text *out, const char *source, const StructDecl *decl);
```

Every emitter returns `false` when its text runs out of room. Add a stub that casts its three parameters to `void` and returns `true` without appending anything, so the first red is about text, not the return value. The test expects four spaces of indentation, not a tab.

Every emitter test parses a schema and runs one emitter. Put that in a helper above the first emitter test. Like `ParseStructText`, it returns `bool` instead of asserting, because utest's `ASSERT_*` macros only compile inside a `UTEST` body:

```c file:memory_test/generate_memory_test.c
// ... existing TextAppend tests ...

typedef bool (*EmitFn)(Text *out, const char *source, const StructDecl *decl);

/* Parses one struct and runs one emitter into text. False if any step fails. */
static bool EmitText(Arena *arena, EmitFn emit, const char *schema, Text *text)
{
    Schema doc = {0};
    if (!parse_schema(schema, strlen(schema), arena, &doc) || doc.struct_count != 1) {
        return false;
    }
    if (!text_init(text, arena, 1024)) {
        return false;
    }
    return emit(text, schema, doc.first_struct);
}

UTEST(EmitStruct, EmitsOneFieldStruct)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_struct, "struct Player { i32 hp }", &text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Player;\n\n", text.data);
}
```

C joins adjacent string literals into one, so the expected text can be laid out like the output. The schema is a string literal, and the parsed spans point into it, so it outlives everything the test reads.

> [!failure] Red
> `Expected : "typedef struct {` … `Actual : ""`. The stub appended nothing. (MSVC prints only `Failure (Expected == Actual)`.)

> [!success] Green
> Fake it with one append of the exact text:

```c file:memory/generate_memory.c
bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    (void)source;
    (void)decl;
    return text_append(out, "typedef struct {\n    int32_t hp;\n} Player;\n\n");
}
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitStruct, UsesTheParsedStructName)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_struct, "struct Enemy { i32 hp }", &text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Enemy;\n\n", text.data);
}
```

> [!failure] Red
> The text ends with `} Player;`.

> [!success] Green
> Print the name from its span. The member line stays hard-coded.

```c file:memory/generate_memory.c
bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    text_append(out, "typedef struct {\n");
    text_append(out, "    int32_t hp;\n");
    /* %.*s prints exactly `length` bytes: the span is not NUL-terminated. */
    return text_append(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

**Why `%.*s`.** The name is `{start 7, length 5}` inside `"struct Enemy { i32 hp }"`. A plain `%s` would print until the next zero byte: `Enemy { i32 hp }`. The `.*` precision takes an extra `int` argument and prints at most that many bytes ([C99 §7.19.6.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). The argument must be an `int`, hence the cast; §6 caps schema files at 4096 bytes, so no span overflows it.

The green ignores two results. Because a refused append leaves the text unchanged, a *later, shorter* append can still succeed, and the emitter would report success for a text missing its first lines. The next test makes that happen:

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitStruct, ReportsTextThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    const char schema[] = "struct Player { i32 hp }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    /* 12 bytes: too small for the first two lines, exactly enough for "} Player;\n\n". */
    ASSERT_TRUE(text_init(&text, arena, 12));
    EXPECT_FALSE(emit_struct(&text, schema, doc.first_struct));
}
```

The arithmetic: `"typedef struct {\n"` is 17 characters and `"    int32_t hp;\n"` is 16, so neither fits in 12 bytes. `"} Player;\n\n"` is 11 characters plus a terminator: exactly 12.

> [!failure] Red
> `EXPECT_FALSE` fails: the first two appends were refused, the last one fit, and its `true` is what the function returned.

> [!success] Green
> Return `false` as soon as any append fails. Rerun `EmitStruct.*`.

```c file:memory/generate_memory.c
bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    /* Stop at the first refusal: a later, shorter line could still fit. */
    if (!text_append(out, "typedef struct {\n")) {
        return false;
    }
    if (!text_append(out, "    int32_t hp;\n")) {
        return false;
    }
    return text_append(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitStruct, EmitsEveryFieldName)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_struct, "struct Player { i32 ammo i32 hp }", &text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t ammo;\n"
                 "    int32_t hp;\n"
                 "} Player;\n\n", text.data);
}
```

> [!failure] Red
> Only one member line, `hp`.

> [!success] Green
> Loop over the fields; the type is still hard-coded. Rerun `EmitStruct.*`.

```c file:memory/generate_memory.c
bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    if (!text_append(out, "typedef struct {\n")) {
        return false;
    }
    /* Declaration order is layout order: the compiler places members in this sequence. */
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        if (!text_append(out, "    int32_t %.*s;\n",
                         (int)field->name.length, source + field->name.start)) {
            return false;
        }
    }
    return text_append(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitStruct, MapsU32ToUint32)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_struct, "struct Player { u32 score }", &text));
    EXPECT_STREQ("typedef struct {\n"
                 "    uint32_t score;\n"
                 "} Player;\n\n", text.data);
}
```

> [!failure] Red
> The member line says `int32_t score;`.

> [!success] Green
> Add a table indexed by `SchemaType` above `emit_struct` and print from it. Rerun `EmitStruct.*`.

```c file:memory/generate_memory.c
/* Indexed by SchemaType; the designators keep each row next to its enum value. */
static const struct {
    const char *c_type;
} schema_types[] = {
    [SCHEMA_I32] = { .c_type = "int32_t" },
    [SCHEMA_U32] = { .c_type = "uint32_t" },
};

bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    if (!text_append(out, "typedef struct {\n")) {
        return false;
    }
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        if (!text_append(out, "    %s %.*s;\n", schema_types[field->type].c_type,
                         (int)field->name.length, source + field->name.start)) {
            return false;
        }
    }
    return text_append(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

`schema_types` is data, not a function, so it stays `static`. `[SCHEMA_U32] = …` is a C99 designated initializer ([§6.7.8](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)): it puts the row at that index even if someone reorders the lines. §5 adds a second column, so every fact about `u32` lives in one row.

### 4.3 `emit_memory_header`

Declare it next to `emit_struct`, add a stub that returns `true` and appends nothing, and test the whole file for one schema:

```c file:memory/generate_memory.h
bool emit_memory_header(Text *out, const char *source, const StructDecl *decl);
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitMemoryHeader, WrapsPlayerInAGuardedHeader)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_memory_header, "struct Player { i32 hp }", &text));
    EXPECT_STREQ("#ifndef GENERATED_MEMORY_H\n"
                 "#define GENERATED_MEMORY_H\n"
                 "\n"
                 "#include <stdint.h>\n"
                 "\n"
                 "typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Player;\n"
                 "\n"
                 "typedef struct {\n"
                 "    Player region_Player;\n"
                 "} EngineMemory;\n"
                 "\n"
                 "#endif\n", text.data);
}
```

> [!failure] Red
> An empty string.

> [!success] Green
> Fake the wrapper, but reuse `emit_struct` for the part it already does. `&&` stops at the first `false` ([C99 §6.5.13](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), the same way the `||` chain in `parse_struct` stops at the first failed `take`:

```c file:memory/generate_memory.c
bool emit_memory_header(Text *out, const char *source, const StructDecl *decl)
{
    return text_append(out, "#ifndef GENERATED_MEMORY_H\n#define GENERATED_MEMORY_H\n\n"
                            "#include <stdint.h>\n\n") &&
           emit_struct(out, source, decl) &&
           text_append(out, "typedef struct {\n    Player region_Player;\n} EngineMemory;\n\n#endif\n");
}
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitMemoryHeader test ...

UTEST(EmitMemoryHeader, NamesTheRegionAfterTheStruct)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_memory_header, "struct Enemy { i32 hp }", &text));
    EXPECT_TRUE(strstr(text.data, "    Enemy region_Enemy;\n") != NULL);
}
```

> [!failure] Red
> `EXPECT_TRUE` fails: `strstr` returns `NULL`, because the region line still says `Player`.

> [!success] Green
> Print the region line from the name span. Rerun `EmitMemoryHeader.*`.

```c file:memory/generate_memory.c
bool emit_memory_header(Text *out, const char *source, const StructDecl *decl)
{
    const int length = (int)decl->name.length;
    const char *name = source + decl->name.start;
    /* && stops at the first append that doesn't fit, like the || chain in parse_struct. */
    return text_append(out, "#ifndef GENERATED_MEMORY_H\n#define GENERATED_MEMORY_H\n\n"
                            "#include <stdint.h>\n\n") &&
           emit_struct(out, source, decl) &&
           text_append(out, "typedef struct {\n") &&
           /* §5's REGION rows refer to this member, so both emitters must spell it region_<Struct>. */
           text_append(out, "    %.*s region_%.*s;\n", length, name, length, name) &&
           text_append(out, "} EngineMemory;\n\n#endif\n");
}
```

Each `%.*s` consumes **two** arguments, a length and a pointer, which is why `length, name` appears twice. `EngineMemory` is the whole block in this lesson: one member per region. §7 explains why its offsets are only valid until you add the Lesson 08 index.

Pin the overflow case, as for `emit_struct`:

```c file:memory_test/generate_memory_test.c
// ... existing EmitMemoryHeader tests ...

UTEST(EmitMemoryHeader, ReportsTextThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    const char schema[] = "struct Player { i32 hp }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    /* Room for the guard and include lines, but not for the EngineMemory wrapper. */
    ASSERT_TRUE(text_init(&text, arena, 120));
    EXPECT_FALSE(emit_memory_header(&text, schema, doc.first_struct));
}
```

It passes: the guard lines take 76 bytes, `emit_struct`'s first two lines 33 more, and `"} Player;\n\n"` needs 12 of the 11 left. Mutation check: replace the `return` with `const bool ok = ...;` followed by `(void)ok; return true;`. The test fails. Restore it.

**What §§4.1–4.3 proved.** The fixture text is right for these one-struct schemas with `i32` and `u32` fields, and every emitter reports a text that ran out of room. The parser doesn't check all C reserved names or duplicate member names, so use distinct field names and non-reserved C identifiers in these exercises. The text tests don't prove the output compiles; §6.6 compiles one header, and Lesson 14 compiles the layout files.

### 4.4 Emit a multi-struct C header

This checkpoint produces **type declarations only**, not the migration tables. The dependency order you enforced in §3.10 is already the order the C compiler needs: a `Stats` definition before a by-value `Stats` member in `Player`. See [C99 §6.7.2.1 and §6.7.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) for member types and pointer/array declarators. Use distinct, non-reserved C names in this fixture; checking every C identifier collision or whether an array fits the target's maximum object size is outside this lesson.

First the field forms from §3.11, with built-in types:

```c file:memory_test/generate_memory_test.c
// ... existing EmitMemoryHeader tests ...

UTEST(EmitStruct, EmitsArrayAndPointerForms)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_struct, "struct Player { i32 scores[3] u32 *next }", &text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t scores[3];\n"
                 "    uint32_t *next;\n"
                 "} Player;\n\n", text.data);
}
```

> [!failure] Red
> The members read `int32_t scores;` and `uint32_t next;`: the form is parsed but not printed.

> [!success] Green
> Replace `emit_struct` with the version below. It prints the base type, then the optional `*`, the name, and the optional `[count]`. A struct-typed field prints its resolved declaration's name instead of indexing `schema_types`. Rerun `EmitStruct.*`.

```c file:memory/generate_memory.c
bool emit_struct(Text *out, const char *source, const StructDecl *decl)
{
    if (!text_append(out, "typedef struct {\n")) {
        return false;
    }
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        bool ok = false;
        if (field->type == SCHEMA_STRUCT) {
            /* schema_types has no row for SCHEMA_STRUCT: indexing it would read past the table. */
            const Token type_name = field->record_type->name;
            ok = text_append(out, "    %.*s", (int)type_name.length, source + type_name.start);
        } else {
            ok = text_append(out, "    %s", schema_types[field->type].c_type);
        }
        if (!ok) {
            return false;
        }
        if (!text_append(out, " %s%.*s", field->form == FIELD_POINTER ? "*" : "",
                         (int)field->name.length, source + field->name.start)) {
            return false;
        }
        if (field->form == FIELD_ARRAY && !text_append(out, "[%zu]", field->element_count)) {
            return false;
        }
        if (!text_append(out, ";\n")) {
            return false;
        }
    }
    return text_append(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

The `SCHEMA_STRUCT` branch came with this green, before its test, because its red would be undefined behavior: the previous version indexes `schema_types[SCHEMA_STRUCT]`, one row past the table, and prints whatever pointer it finds there. Now pin it. `EmitText` parses only one-struct schemas, so this test parses the two definitions itself and emits the second:

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

UTEST(EmitStruct, NamesAnEarlierStructType)
{
    Arena *arena = test_arena_reset();
    const char schema[] = "struct Stats { i32 hp } struct Player { Stats stats }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 1024));
    ASSERT_TRUE(emit_struct(&text, schema, doc.first_struct->next));
    EXPECT_STREQ("typedef struct {\n"
                 "    Stats stats;\n"
                 "} Player;\n\n", text.data);
}
```

It passes. Mutation check: in the `SCHEMA_STRUCT` branch, print `field->name` instead of `type_name`. The member becomes `stats stats;` and the test fails. Restore it.

Now the whole document. Declare `emit_schema_types` after `emit_memory_header` and add a stub that returns `true` and appends nothing. It writes every typedef in definition order inside its own include guard:

```c file:memory/generate_memory.h
bool emit_schema_types(Text *out, const char *source, const Schema *doc);
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitStruct tests ...

static const char kTypesSchema[] = "struct Stats { i32 hp } "
                                   "struct Player { Stats stats i32 scores[3] Stats *target }";

UTEST(EmitSchemaTypes, WritesEveryDefinitionInOrder)
{
    Arena *arena = test_arena_reset();
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(kTypesSchema, sizeof(kTypesSchema) - 1, arena, &doc));
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 1024));
    ASSERT_TRUE(emit_schema_types(&text, kTypesSchema, &doc));
    EXPECT_STREQ("#ifndef SCHEMA_TYPES_CHECK_H\n"
                 "#define SCHEMA_TYPES_CHECK_H\n"
                 "#include <stdint.h>\n"
                 "\n"
                 "typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Stats;\n"
                 "\n"
                 "typedef struct {\n"
                 "    Stats stats;\n"
                 "    int32_t scores[3];\n"
                 "    Stats *target;\n"
                 "} Player;\n"
                 "\n"
                 "#endif\n", text.data);
}
```

> [!failure] Red
> An empty string.

> [!success] Green
> Walk the document's list and reuse `emit_struct` for each node. Rerun `EmitSchemaTypes.*`.

```c file:memory/generate_memory.c
// ... after emit_memory_header ...

bool emit_schema_types(Text *out, const char *source, const Schema *doc)
{
    if (!text_append(out, "#ifndef SCHEMA_TYPES_CHECK_H\n#define SCHEMA_TYPES_CHECK_H\n#include <stdint.h>\n\n")) {
        return false;
    }
    /* Definition order is dependency order: §3.10 rejects forward references. */
    for (const StructDecl *decl = doc->first_struct; decl != NULL; decl = decl->next) {
        if (!emit_struct(out, source, decl)) {
            return false;
        }
    }
    return text_append(out, "#endif\n");
}
```

Here a short line *does* follow the long ones, so ignoring `emit_struct`'s result would be caught:

```c file:memory_test/generate_memory_test.c
// ... existing EmitSchemaTypes test ...

UTEST(EmitSchemaTypes, ReportsTextThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(kTypesSchema, sizeof(kTypesSchema) - 1, arena, &doc));
    Text text = {0};
    /* 120 bytes: Stats's closing line does not fit, but the 7-byte "#endif\n" would. */
    ASSERT_TRUE(text_init(&text, arena, 120));
    EXPECT_FALSE(emit_schema_types(&text, kTypesSchema, &doc));
}
```

It passes. Mutation check: replace the `if (!emit_struct(...)) { return false; }` with a bare `emit_struct(out, source, doc);` call. The test fails: the guard (79 bytes) and the first two `Stats` lines (33) fit, `"} Stats;\n\n"` is refused with 8 bytes left, every later line is refused too, and then `"#endif\n"` fits and returns `true`. Restore it.

§6.6 writes this text to `out/generated/schema_types/schema_types_check.h` and compiles a C caller against it. **Move on when** the `EmitStruct` and `EmitSchemaTypes` tests pass. This proves that an arena-backed document can drive C declaration emission. It does **not** make every parsed struct a region or every field migratable. Keep the scalar fixtures for [Lesson 14](14-dll-migration-tutorial.md). Before enabling these types in `memory_layout.inc`, choose the root region explicitly and describe nested fields and array counts/strides. Follow [Lesson 15](15-array-migration-tutorial.md) for the first array copy rule.

## 5. Emit the tables and shared API

Generate expressions such as `offsetof(Player, hp)` rather than calculating padding in the generator. The compiler that builds each DLL then measures the layout it actually uses; [`offsetof` returns the member's byte offset](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.17). This is why you can reorder the fixture and see the metadata follow the declaration.

This field table is the other required output of the DSL. `memory.h` lets engine code use fields normally; `memory_layout.inc` lets the host inspect the layout using data rather than C member names baked into the host. That's **generated reflection metadata**: the compiler checks and measures the declared fields, and the DLL exposes a table you can inspect at runtime. It is not built-in C reflection and describes only the types in your schema.

### Task 1: Emit the field table and the region table

Declare `emit_layout_tables` next to the other emitters and add a stub that returns `true` and appends nothing:

```c file:memory/generate_memory.h
bool emit_layout_tables(Text *out, const char *source, const StructDecl *decl);
```

```c file:memory_test/generate_memory_test.c
// ... existing emitter tests ...

UTEST(EmitLayoutTables, EmitsOneRowPerField)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_layout_tables, "struct Player { i32 hp }", &text));
    EXPECT_STREQ("static const FieldLayout fields_Player[] = {\n"
                 "    FIELD(STORAGE_I32, Player, hp, int32_t),\n"
                 "};\n"
                 "\n"
                 "static const RegionLayout regions[] = {\n"
                 "    REGION(\"Player\", region_Player, Player, fields_Player),\n"
                 "};\n"
                 "\n", text.data);
}
```

> [!failure] Red
> An empty string.

> [!success] Green
> Fake it: one `text_append` of the expected text, returning its result. (Write it out; `\"` inside the C string becomes `"` in the output.)

Break the fake with a different name, two fields, and a second type:

```c file:memory_test/generate_memory_test.c
// ... existing EmitLayoutTables test ...

UTEST(EmitLayoutTables, UsesNamesAndStorageKindsFromTheDecl)
{
    Arena *arena = test_arena_reset();
    Text text = {0};
    ASSERT_TRUE(EmitText(arena, emit_layout_tables, "struct Enemy { i32 ammo u32 hp }", &text));
    EXPECT_STREQ("static const FieldLayout fields_Enemy[] = {\n"
                 "    FIELD(STORAGE_I32, Enemy, ammo, int32_t),\n"
                 "    FIELD(STORAGE_U32, Enemy, hp, uint32_t),\n"
                 "};\n"
                 "\n"
                 "static const RegionLayout regions[] = {\n"
                 "    REGION(\"Enemy\", region_Enemy, Enemy, fields_Enemy),\n"
                 "};\n"
                 "\n", text.data);
}
```

> [!failure] Red
> The fake prints `Player` and one `hp` row.

> [!success] Green
> Add a `storage_kind` column to `schema_types`, then replace the fake. Rerun every `Emit*` suite.

This green step is larger than most because every piece is a pattern you already drove out in §4: a loop over fields, `%.*s` for spans, a table lookup, and a stop at the first refused append. If it fails, compare the field table first.

```c file:memory/generate_memory.c
static const struct {
    const char *c_type;
    const char *storage_kind;
} schema_types[] = {
    [SCHEMA_I32] = { .c_type = "int32_t", .storage_kind = "STORAGE_I32" },
    [SCHEMA_U32] = { .c_type = "uint32_t", .storage_kind = "STORAGE_U32" },
};

// ... existing emitters ...

bool emit_layout_tables(Text *out, const char *source, const StructDecl *decl)
{
    const int length = (int)decl->name.length;
    const char *name = source + decl->name.start;
    if (!text_append(out, "static const FieldLayout fields_%.*s[] = {\n", length, name)) {
        return false;
    }
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        /* One row per field, in declaration order, from the same type row as memory.h. */
        if (!text_append(out, "    FIELD(%s, %.*s, %.*s, %s),\n",
                         schema_types[field->type].storage_kind,
                         length, name,
                         (int)field->name.length, source + field->name.start,
                         schema_types[field->type].c_type)) {
            return false;
        }
    }
    /* region_<Struct> must match the EngineMemory member from emit_memory_header. */
    return text_append(out, "};\n\nstatic const RegionLayout regions[] = {\n") &&
           text_append(out, "    REGION(\"%.*s\", region_%.*s, %.*s, fields_%.*s),\n",
                       length, name, length, name, length, name, length, name) &&
           text_append(out, "};\n\n");
}
```

Add the overflow test, which passes on its first run:

```c file:memory_test/generate_memory_test.c
// ... existing EmitLayoutTables tests ...

UTEST(EmitLayoutTables, ReportsTextThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    const char schema[] = "struct Player { i32 hp }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    /* Room for the field table, not for the region table. */
    ASSERT_TRUE(text_init(&text, arena, 100));
    EXPECT_FALSE(emit_layout_tables(&text, schema, doc.first_struct));
}
```

The field table's two lines take 45 + 45 = 90 bytes, and the next append needs 42 of the 10 left. Mutation check: end the function with `return true;` after the three appends. The test fails. Restore it.

**What each row becomes.** `FIELD(STORAGE_I32, Player, hp, int32_t)` is a macro from the template you'll add in Task 2. It expands to a row with `.name = "hp"`, `.kind = STORAGE_I32`, `.offset = offsetof(Player, hp)`, `.size = sizeof(int32_t)`, and `.alignment = _Alignof(int32_t)`. `offsetof(Player, hp)` is relative to the start of `Player`; `offsetof(EngineMemory, region_Player)` in `REGION` is relative to the start of the block. **The generator prints expressions; the compiler supplies the actual numbers.**

### Task 2: Assemble a complete `memory_layout.inc`

The rest of `memory_layout.inc` is fixed text: macros before the tables and the layout functions after them. Fixed text has no logic to test-drive here. Lesson 14 compiles it, and test-drives the functions it calls.

Create `memory/templates/` and the two files below. They're generator inputs, read at run time; don't add them to `TEST_SOURCES`. The prefix defines the `FIELD` and `REGION` macros the generated rows use. `offsetof` measures a member relative to its enclosing type ([C99 §7.17](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), and `COUNT` divides an array's byte size by one element's, so use it only on arrays, never pointers.

The templates use `_Alignof`, which is C11, not C99. Unlike the generator itself, generated layout files are compiled in C11 mode (`/std:c11` with MSVC, `-std=c11` with `cc`) by whatever builds the engine DLLs; Lesson 14 does. A C99-only compiler would need a probe like §3.7's `FieldDeclAlignProbe` for every type, which a macro can't declare inside an initializer.

```c file:memory/templates/memory_layout_prefix.inc
#include "engine_api.h"
#include "memory.h"
#include <stddef.h>

#define COUNT(array) ((uint32_t)(sizeof(array) / sizeof((array)[0])))
/* Parameter names differ from member names so .name and .kind stay intact. */
#define FIELD(storage_kind, T, member, C) \
    {.name = #member, .kind = storage_kind, .offset = offsetof(T, member), \
     .size = sizeof(C), .alignment = _Alignof(C)}
#define REGION(region_name, member, T, table) \
    {.name = region_name, .field_count = COUNT(table), \
     .offset = offsetof(EngineMemory, member), .size = sizeof(T), \
     .alignment = _Alignof(T), .fields = table}
```

The suffix gives every generated layout the three exports the host calls. Each is a thin wrapper: the real work, copying the private tables into a host arena, is `snapshot_size` and `snapshot_layout` from `layout_snapshot.h`, which you build and test in [Lesson 14 §3](14-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL). `block` and `block_size` are ignored for now; Lesson 14 first refuses them, then uses them. The default export attribute depends on the compiler: `__declspec(dllexport)` on Windows, default symbol visibility elsewhere. Lesson 14 may define `ENGINE_LAYOUT_EXPORT` itself before including the file.

```c file:memory/templates/memory_layout_suffix.inc
#include "layout_snapshot.h"

#ifndef ENGINE_LAYOUT_EXPORT
#ifdef _WIN32
#define ENGINE_LAYOUT_EXPORT __declspec(dllexport)
#else
#define ENGINE_LAYOUT_EXPORT __attribute__((visibility("default")))
#endif
#endif

/* The private tables above, as the aggregate EngineMemory places them. */
static EngineLayout fixed_layout(void)
{
    const EngineLayout layout = {
        .block_size = sizeof(EngineMemory),
        .block_alignment = _Alignof(EngineMemory),
        .region_count = COUNT(regions),
        .regions = regions,
    };
    return layout;
}

ENGINE_LAYOUT_EXPORT uint32_t ENGINE_CALL engine_api_version(void)
{
    return ENGINE_API_VERSION;
}

ENGINE_LAYOUT_EXPORT size_t ENGINE_CALL engine_get_layout_size(void)
{
    const EngineLayout layout = fixed_layout();
    return snapshot_size(&layout);
}

ENGINE_LAYOUT_EXPORT bool ENGINE_CALL engine_get_layout(
    const void *block, uint64_t block_size, Arena *arena, EngineLayout *out, Error *err)
{
    (void)block;
    (void)block_size;
    if (err == NULL) {
        return false;
    }
    const EngineLayout layout = fixed_layout();
    return snapshot_layout(&layout, arena, out, err);
}

#undef ENGINE_LAYOUT_EXPORT
#undef REGION
#undef FIELD
#undef COUNT
```

Keep `memory/engine_api.h` from [Lesson 07](07-copy-plan-tutorial.md) as the authoritative ABI header. The generator copies it unchanged into each fixture output directory. [Lesson 02](02-arena-tutorial.md) already put `arena.h` next to it. Only the `Arena` **type** crosses this ABI; each DLL compiles its own copy of the arena and snapshot code (Lesson 14 §4).

Create `memory/engine_error.h` to include the repository's existing [`error.h`](../error.h), which defines `Error` with inline message bytes. Use this one forwarding header rather than maintaining a second definition or adding the repository root to the include path, which [Lesson 01 §1.4](01-platform-layer-tutorial.md#1.4%20Add%20the%20test%20file%20to%20the%20build) rules out.

```c file:memory/engine_error.h
#ifndef ENGINE_ERROR_H
#define ENGINE_ERROR_H
#include "../error.h"
#endif
```

In `memory/engine_api.h`, add `#include <stdbool.h>`, `#include "arena.h"`, `#include "engine_error.h"`, and `#define ENGINE_API_VERSION 2u` after `<stdint.h>`. After `EngineLayout`, before the closing guard, add the declarations below. Regenerate the fixtures (run the §6 tests) and rebuild both sides whenever this ABI changes.

```c file:memory/engine_api.h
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

The generator only copies the suffix text, so §6 works before `layout_snapshot.h` exists. Nothing compiles a generated `memory_layout.inc` until Lesson 14.

End each template with a newline. **Do not copy either sample table** into the templates: `emit_layout_tables` writes those. The ABI header is shared unchanged: editing a `.mem` field must not change the host-side types.

If you want `devenv` to rerun the tests when you edit a template or a schema, add their directories (`"memory/templates"` and `"memory_test/schemas"`) to `directories` in `devenv.c` and rebuild it. The files are read at run time, not compiled, but a change to them changes what the §6 tests see. Add a directory only once it exists: `devenv` stops if it can't read one.

## 6. Wire the steps together

Four more functions touch files: `write_text_file`, `read_schema`, `copy_template`, and `emit_layout_file`, which assembles the layout file in memory. Each gets unit tests. Then `generate_memory_file` only calls tested pieces, and six acceptance tests check it end to end.

All file access goes through the platform layer from [Lesson 01 §4](01-platform-layer-tutorial.md#4.%20Files): `create_file`, `write_file`, `open_file`, `read_file`, `close_file`, and `create_directory`. No `fopen`, no `FILE *`. Paths are `PathView`s, as everywhere since Lesson 01, and failures fill an `Error` instead of printing. Update the includes first:

```c file:memory/generate_memory.h
#include <stddef.h>
#include <stdbool.h>
#include "arena.h"
#include "lexer.h"
#include "../engine_string.h"
#include "../error.h"
#include "../platform.h"  /* PathView */
```

```c file:memory/generate_memory.c
#include "generate_memory.h"
#include "../platform.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
```

The header needs only the `String` and `Error` types; the `.c` file needs the file functions. Both reach the root headers by a path relative to the file, the rule from Lesson 01 §1.4. Add `#include "../platform.h"` to `generate_memory_test.c` as well.

The tests write their small input files under `out/generated/`, which `.gitignore` already covers, the same way Lesson 01's file tests use `out/platform_test/`. The test program runs from the repository root, so the relative paths resolve there on both platforms. Each test creates the directory itself, so it passes when run alone with `--filter`:

```c file:memory_test/generate_memory_test.c
// ... existing emitter tests ...

#define GENERATED_DIR "out/generated"
```

### 6.1 `write_text_file`

```c file:memory/generate_memory.h
/* Creates or truncates path and writes text's bytes, without the terminator. */
bool write_text_file(PathView path, const Text *text, Error *err);
```

Stub it the Lesson 01 way, so the red says what's missing:

```c file:memory/generate_memory.c
bool write_text_file(PathView path, const Text *text, Error *err)
{
    (void)path;
    (void)text;
    SET_ERROR(err, "write_text_file: not implemented");
    return false;
}
```

The test needs to read the file back. A small helper does that with the platform functions; like `EmitText`, it returns `bool` and leaves the assertions to the test:

```c file:memory_test/generate_memory_test.c
// ... existing #define GENERATED_DIR ...

/* Reads the file at path into buffer and terminates it. False if anything fails. */
static bool ReadTestFile(PathView path, char *buffer, size_t capacity, Error *err)
{
    PlatformFile file = {0};
    ByteView got = {0};
    if (!open_file(path, &file, err)) {
        return false;
    }
    /* capacity - 1 keeps a byte for the terminator. */
    ByteBuffer dest = { .data = (unsigned char *)buffer, .capacity = capacity - 1 };
    bool ok = read_file(&file, dest, &got, err);
    buffer[got.length] = '\0';
    return close_file(&file, err) && ok;
}

UTEST(WriteTextFile, WritesTheTextBytes)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 16));
    ASSERT_TRUE(text_append(&text, "hp 37"));
    PathView path = PATH_VIEW(GENERATED_DIR "/write_text.txt");
    ASSERT_TRUE_MSG(write_text_file(path, &text, &err), err.message);

    char back[16] = {0};
    ASSERT_TRUE_MSG(ReadTestFile(path, back, sizeof(back), &err), err.message);
    EXPECT_STREQ("hp 37", back);
}
```

`ReadTestFile` makes one `read_file` call, which is enough for a test file this small; §6.2 explains why `read_schema` loops.

> [!failure] Red
> `Message : write_text_file: not implemented`.

> [!success] Green
> Create, write, close. Rerun `WriteTextFile.*`.

```c file:memory/generate_memory.c
bool write_text_file(PathView path, const Text *text, Error *err)
{
    PlatformFile file = {0};
    if (!create_file(path, &file, err)) {
        return false;
    }
    /* length, not capacity: the terminator and unused bytes stay in memory. */
    ByteView bytes = { .data = (const unsigned char *)text->data, .length = text->length };
    if (!write_file(&file, bytes, err)) {
        /* Close anyway, but keep write_file's message: it names the real failure. */
        Error ignored = {0};
        close_file(&file, &ignored);
        return false;
    }
    return close_file(&file, err);
}
```

`write_file` writes all the bytes or fails (Lesson 01 §4.3), so one call per file is enough. `close_file` can fail too: a delayed write error is reported at close. The failing-write branch isn't test-driven, because no test can make a disk fail on demand.

Now the failure the caller will actually see:

```c file:memory_test/generate_memory_test.c
// ... existing WriteTextFile.WritesTheTextBytes ...

UTEST(WriteTextFile, ReportsAMissingDirectory)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 16));
    EXPECT_FALSE(write_text_file(PATH_VIEW(GENERATED_DIR "/no_such_dir/x.txt"), &text, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_dir") != NULL);
}
```

It passes: `create_file` fails and its message names the path. Mutation check: change the first `return false;` to `return true;`. Both expectations fail (the message still names the path, but `EXPECT_FALSE` doesn't hold). Restore it.

### 6.2 `read_schema`

![read_schema with capacity 5: a 4-byte file gives n = 4, less than capacity, so it fit; a 6-byte file fills all 5 bytes, so it may be larger and is rejected.](diagrams/read-schema.svg)

**Predict:** if the buffer held exactly 4096 bytes, how would you tell a 4096-byte file from a 5000-byte one? (The diagram's bottom row is the answer: you can't, unless you ask for one byte more than you'll accept.)

`read_schema` reads a whole file into `capacity` bytes it takes from the arena, and hands back a `String` over them. The parser reads that `String`; every `Token` points into it, so the arena must outlive parsing and emission. On failure it gives the bytes back.

```c file:memory/generate_memory.h
/* Reads the whole file into capacity bytes from arena. Fails if it has capacity bytes or more. */
bool read_schema(PathView path, Arena *arena, size_t capacity, String *out, Error *err);
```

Stub it with `SET_ERROR(err, "read_schema: not implemented"); return false;` and the other parameters cast to `void`. The tests create their input with `write_text_file`, which now has its own tests. Add a helper for that:

```c file:memory_test/generate_memory_test.c
// ... existing WriteTextFile tests ...

/* Writes bytes to path with write_text_file. False if any step fails. */
static bool WriteTestFile(Arena *arena, PathView path, const char *bytes, Error *err)
{
    Text text = {0};
    if (!text_init(&text, arena, strlen(bytes) + 1) || !text_append(&text, "%s", bytes)) {
        SET_ERROR(err, "WriteTestFile: no room for %s", bytes);
        return false;
    }
    return write_text_file(path, &text, err);
}

UTEST(ReadSchema, ReportsTheFileLength)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/read_schema.mem");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "struct A { i32 x }", &err), err.message);
    String schema = {0};
    EXPECT_TRUE_MSG(read_schema(path, arena, 64, &schema, &err), err.message);
    EXPECT_EQ(18u, schema.length);
}
```

> [!failure] Red
> `Message : read_schema: not implemented`; `length` stays `0`.

> [!success] Green
> Fake it: `*out = (String){ .data = NULL, .length = 18 };` and `return true;` (cast the other parameters to `void`).

```c file:memory_test/generate_memory_test.c
// ... existing ReadSchema tests ...

UTEST(ReadSchema, RejectsAMissingFile)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    String schema = {0};
    EXPECT_FALSE(read_schema(PATH_VIEW(GENERATED_DIR "/no_such_file.mem"), arena, 64, &schema, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_file.mem") != NULL);
}
```

> [!failure] Red
> The fake returns `true`, and the message is empty.

> [!success] Green
> Open the file for real and close it; keep the fake length. `open_file`'s message already names the path.

```c file:memory/generate_memory.c
bool read_schema(PathView path, Arena *arena, size_t capacity, String *out, Error *err)
{
    (void)arena;
    (void)capacity;
    PlatformFile file = {0};
    if (!open_file(path, &file, err)) {
        return false;
    }
    close_file(&file, err);
    *out = (String){ .data = NULL, .length = 18 };
    return true;
}
```

```c file:memory_test/generate_memory_test.c
// ... existing ReadSchema tests ...

UTEST(ReadSchema, CopiesTheFileBytes)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/read_schema.mem");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "abc", &err), err.message);
    String schema = {0};
    ASSERT_TRUE_MSG(read_schema(path, arena, 64, &schema, &err), err.message);
    ASSERT_EQ(3u, schema.length);
    EXPECT_STRNEQ("abc", schema.data, 3);
}
```

`EXPECT_STRNEQ` compares the first 3 bytes: the schema isn't terminated, like any `String`.

> [!failure] Red
> `length` is `18`, not `3`.

> [!success] Green
> Take the buffer from the arena and read into it until `read_file` reports zero bytes or the buffer is full. Rerun `ReadSchema.*`.

```c file:memory/generate_memory.c
bool read_schema(PathView path, Arena *arena, size_t capacity, String *out, Error *err)
{
    PlatformFile file = {0};
    if (!open_file(path, &file, err)) {
        return false;
    }
    char *buffer = arena_alloc(arena, capacity, 1);
    if (buffer == NULL) {
        SET_ERROR(err, "read_schema: no room for %zu bytes", capacity);
        Error ignored = {0};
        close_file(&file, &ignored);
        return false;
    }
    size_t total = 0;
    bool ok = true;
    /* read_file promises "up to" capacity bytes; zero means end of file. */
    while (total < capacity) {
        ByteBuffer rest = { .data = (unsigned char *)buffer + total, .capacity = capacity - total };
        ByteView got = {0};
        if (!read_file(&file, rest, &got, err)) {
            ok = false;
            break;
        }
        if (got.length == 0) {
            break;
        }
        total += got.length;
    }
    Error close_err = {0};
    if (!close_file(&file, &close_err) && ok) {
        *err = close_err;
        ok = false;
    }
    if (!ok) {
        return false;
    }
    *out = (String){ .data = buffer, .length = total };
    return true;
}
```

Two parts of this green aren't driven by a test, and each is there for a reason you can check:

- **The loop.** A regular file returns everything in one `read_file` on both platforms, so no test can force a short read. Lesson 01 §4.5 defines `read_file` as "up to" the requested bytes, with zero at end of file, and a caller that stops after one call would silently truncate when that happens.
- **The `NULL` check.** Without it, `read_file` would get a null buffer. Variation: build a 4-byte arena as in `TextInit.RefusesACapacityTheArenaCannotGive` and pass it with capacity 64; expect `false` and the `no room` message.

Now the bottom row of the diagram:

```c file:memory_test/generate_memory_test.c
// ... existing ReadSchema tests ...

UTEST(ReadSchema, RejectsAFileThatFillsTheBuffer)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/read_schema.mem");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "abcdef", &err), err.message);
    const size_t before = arena->used;
    String schema = {0};
    EXPECT_FALSE(read_schema(path, arena, 5, &schema, &err));
    /* A refused file gives its buffer back. */
    EXPECT_EQ(before, arena->used);
}

UTEST(ReadSchema, AcceptsAFileOneByteSmallerThanTheBuffer)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/read_schema.mem");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "abcd", &err), err.message);
    String schema = {0};
    ASSERT_TRUE_MSG(read_schema(path, arena, 5, &schema, &err), err.message);
    EXPECT_EQ(4u, schema.length);
}
```

> [!failure] Red
> `RejectsAFileThatFillsTheBuffer` gets `true`, and `arena->used` grew by 5 (`Actual : 7 vs 12` under clang: `WriteTestFile` used the first 7 bytes). `AcceptsAFileOneByteSmallerThanTheBuffer` already passes.

> [!success] Green
> Save the arena mark after opening, refuse a full buffer, and rewind on any failure. Rerun `ReadSchema.*`.

```c file:memory/generate_memory.c
bool read_schema(PathView path, Arena *arena, size_t capacity, String *out, Error *err)
{
    PlatformFile file = {0};
    if (!open_file(path, &file, err)) {
        return false;
    }
    /* Everything this call allocates comes after mark. */
    const size_t mark = arena->used;
    char *buffer = arena_alloc(arena, capacity, 1);
    // ... keep the NULL check and the read loop ...
    /* total == capacity means the buffer filled up: more bytes may follow. */
    if (ok && total == capacity) {
        SET_ERROR(err, "read_schema: %.*s does not fit in %zu bytes", (int)path.length, path.data, capacity);
        ok = false;
    }
    // ... keep the close_file check ...
    if (!ok) {
        arena->used = mark;
        return false;
    }
    *out = (String){ .data = buffer, .length = total };
    return true;
}
```

Mutation check: change `total == capacity` to `total >= capacity - 1`; `AcceptsAFileOneByteSmallerThanTheBuffer` fails. Restore it.

### 6.3 `copy_template`

`copy_template` appends a whole file to a `Text`. It reads the file with `read_schema` into arena bytes past the text, appends them, and gives those bytes back. Nothing else in a schema-or-template read differs, so one tested reader serves both.

```c file:memory/generate_memory.h
/* Appends the bytes of the file at path to out. Uses arena only while it runs. */
bool copy_template(Text *out, Arena *arena, PathView path, Error *err);
```

Stub it with a `not implemented` message, like `read_schema`.

```c file:memory_test/generate_memory_test.c
// ... existing ReadSchema tests ...

UTEST(CopyTemplate, CopiesASmallFile)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/template.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "abc\n", &err), err.message);
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 64));
    EXPECT_TRUE_MSG(copy_template(&text, arena, path, &err), err.message);
    EXPECT_STREQ("abc\n", text.data);
}
```

> [!failure] Red
> `Message : copy_template: not implemented`, and the text is empty.

> [!success] Green
> Fake it: `return text_append(out, "abc\n");` (cast the other parameters to `void`).

```c file:memory_test/generate_memory_test.c
// ... existing CopyTemplate tests ...

UTEST(CopyTemplate, RejectsAMissingFile)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 64));
    EXPECT_FALSE(copy_template(&text, arena, PATH_VIEW(GENERATED_DIR "/no_such_template.txt"), &err));
    EXPECT_STREQ("", text.data);
}
```

> [!failure] Red
> It returns `true`, and `abc\n` was appended.

> [!success] Green
> Read the file first; keep the fake append after it.

```c file:memory/generate_memory.c
bool copy_template(Text *out, Arena *arena, PathView path, Error *err)
{
    String bytes = {0};
    if (!read_schema(path, arena, out->capacity - out->length, &bytes, err)) {
        return false;
    }
    return text_append(out, "abc\n");
}
```

The capacity is the text's free space, terminator byte included. A file that fills it can't fit with a terminator, and `read_schema`'s fill rule from §6.2 already refuses exactly that.

```c file:memory_test/generate_memory_test.c
// ... existing CopyTemplate tests ...

UTEST(CopyTemplate, CopiesTheFilesOwnBytes)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/template.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "xyz", &err), err.message);
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 64));
    ASSERT_TRUE(text_append(&text, "/* before */ "));
    EXPECT_TRUE_MSG(copy_template(&text, arena, path, &err), err.message);
    EXPECT_STREQ("/* before */ xyz", text.data);
}
```

> [!failure] Red
> The text is `/* before */ abc\n`.

> [!success] Green
> Append the bytes that were read. They aren't terminated, so print them with `%.*s`; a template is a few kilobytes, far below `INT_MAX`.

```c file:memory/generate_memory.c
    return text_append(out, "%.*s", (int)bytes.length, bytes.data);
```

The green leaves the file's bytes in the arena after they've been copied into the text. `generate_memory_file` copies two templates and would keep both copies for nothing:

```c file:memory_test/generate_memory_test.c
// ... existing CopyTemplate tests ...

UTEST(CopyTemplate, GivesBackItsReadBuffer)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView path = PATH_VIEW(GENERATED_DIR "/template.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, path, "xyz", &err), err.message);
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 64));
    const size_t before = arena->used;
    ASSERT_TRUE_MSG(copy_template(&text, arena, path, &err), err.message);
    EXPECT_EQ(before, arena->used);
}
```

> [!failure] Red
> `arena->used` grew by the 64 bytes of free space the read buffer took (`Actual : 68 vs 132` under clang).

> [!success] Green
> Save the mark before reading and restore it before returning, on success or failure. This is the frame-arena pattern from Lesson 03 at the scale of one call: the read buffer's lifetime ends when the bytes are in the text. Rerun `CopyTemplate.*`.

```c file:memory/generate_memory.c
bool copy_template(Text *out, Arena *arena, PathView path, Error *err)
{
    const size_t mark = arena->used;
    String bytes = {0};
    /* A file that fills the text's free space can't fit with a terminator, so read_schema refuses it. */
    const bool ok = read_schema(path, arena, out->capacity - out->length, &bytes, err) &&
                    text_append(out, "%.*s", (int)bytes.length, bytes.data);
    /* The bytes are in the text now (or nowhere): give the read buffer back. */
    arena->used = mark;
    return ok;
}
```

The rewind is safe only because the `Text` was allocated *before* the mark: `out->data` lies below it, and only the read buffer lies above. Passing a `Text` allocated after the mark would hand its bytes back too.

### 6.4 `emit_layout_file`

`memory_layout.inc` is the prefix template, the tables, and the suffix template, in that order. `emit_layout_file` builds it in a `Text`; writing it is `write_text_file`'s job. It takes the template paths as parameters, so its tests can use small template files under `out/generated/`, like the `CopyTemplate` tests do.

```c file:memory/generate_memory.h
/* Prefix template, layout tables, suffix template, in that order. */
bool emit_layout_file(Text *out, Arena *arena, PathView prefix_path, PathView suffix_path,
                      const char *source, const StructDecl *decl, Error *err);
```

Add a stub with a `not implemented` message.

```c file:memory_test/generate_memory_test.c
// ... existing CopyTemplate tests ...

UTEST(EmitLayoutFile, WrapsTheTablesInTheTemplates)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView prefix = PATH_VIEW(GENERATED_DIR "/prefix.inc");
    PathView suffix = PATH_VIEW(GENERATED_DIR "/suffix.inc");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, prefix, "/* prefix */\n", &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, suffix, "/* suffix */\n", &err), err.message);
    const char schema[] = "struct Player { i32 hp }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 1024));
    EXPECT_TRUE_MSG(emit_layout_file(&text, arena, prefix, suffix, schema, doc.first_struct, &err), err.message);
    EXPECT_STREQ("/* prefix */\n"
                 "static const FieldLayout fields_Player[] = {\n"
                 "    FIELD(STORAGE_I32, Player, hp, int32_t),\n"
                 "};\n"
                 "\n"
                 "static const RegionLayout regions[] = {\n"
                 "    REGION(\"Player\", region_Player, Player, fields_Player),\n"
                 "};\n"
                 "\n"
                 "/* suffix */\n", text.data);
}
```

> [!failure] Red
> `Message : emit_layout_file: not implemented`, and the text is empty.

> [!success] Green
> Call the three pieces in file order:

```c file:memory/generate_memory.c
bool emit_layout_file(Text *out, Arena *arena, PathView prefix_path, PathView suffix_path,
                      const char *source, const StructDecl *decl, Error *err)
{
    copy_template(out, arena, prefix_path, err);
    emit_layout_tables(out, source, decl);
    copy_template(out, arena, suffix_path, err);
    return true;
}
```

```c file:memory_test/generate_memory_test.c
// ... existing EmitLayoutFile test ...

UTEST(EmitLayoutFile, RejectsAMissingPrefix)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    PathView suffix = PATH_VIEW(GENERATED_DIR "/suffix.inc");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(WriteTestFile(arena, suffix, "/* suffix */\n", &err), err.message);
    const char schema[] = "struct Player { i32 hp }";
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(schema, sizeof(schema) - 1, arena, &doc));
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 1024));
    EXPECT_FALSE(emit_layout_file(&text, arena, PATH_VIEW(GENERATED_DIR "/no_such_prefix.inc"), suffix,
                                  schema, doc.first_struct, &err));
    /* Without the prefix's macros the tables can't compile, so append nothing after it. */
    EXPECT_STREQ("", text.data);
}
```

> [!failure] Red
> It returns `true`, and the tables and suffix were appended after the missing prefix.

> [!success] Green
> Return as soon as the prefix fails. Rerun `EmitLayoutFile.*`.

```c file:memory/generate_memory.c
bool emit_layout_file(Text *out, Arena *arena, PathView prefix_path, PathView suffix_path,
                      const char *source, const StructDecl *decl, Error *err)
{
    if (!copy_template(out, arena, prefix_path, err)) {
        return false;
    }
    emit_layout_tables(out, source, decl);
    copy_template(out, arena, suffix_path, err);
    return true;
}
```

**Your turn.** Copy the test as `EmitLayoutFile.RejectsAMissingSuffix`: create only the prefix file, pass `no_such_suffix.inc`, and expect `false`. Watch it fail, then return `copy_template`'s result for the suffix. `emit_layout_tables` reports overflow too, but it has no `Error` to fill, so give it one: `if (!emit_layout_tables(out, source, decl)) { SET_ERROR(err, "emit_layout_file: the layout tables do not fit in the text"); return false; }`. That branch isn't test-driven here; `EmitLayoutTables.ReportsTextThatDoesNotFit` covers the `false` it relies on.

### 6.5 `generate_memory_file`: write the acceptance tests first

`generate_memory_file` reads a schema, parses it, builds the three outputs in memory, and writes them. The layout metadata still describes one scalar-only struct, so it must reject a valid document it cannot describe. Use §4.4 to emit only C declarations for a richer document.

```c file:memory/generate_memory.h
/* Reads a .mem schema and writes memory.h, engine_api.h, memory_layout.inc into output_dir.
   Takes all its working memory from arena. The parent of output_dir must exist. */
bool generate_memory_file(Arena *arena, PathView schema_path, PathView output_dir, Error *err);
```

Three decisions are in that signature:

- **The caller supplies the arena.** The schema bytes, the parse tree, and the three output texts all come from it, so the generator owns no memory of its own. Tests pass `test_arena_reset()`; in Lesson 17, `build.exe` passes an arena from its own reservation. Budget about 210 KB: 4097 bytes of schema, three 64 KB texts, and the tree. The test arena commits 64 MB.
- **Errors go in `err`.** The generator never prints. The tests check the message, and `build.exe` will print it.
- **It creates `output_dir`** (Lesson 01's `create_directory` succeeds when it already exists), but not its parent.

Add a stub that sets `"generate_memory_file: not implemented"` and returns `false`. Create the fixtures next to V1 and V2 in `memory_test/schemas/`:

- `player-invalid.mem`: copy V1 and change `i32` to `i23`.
- `player-multi.mem`: §3.9's fixture, `struct Stats { i32 hp }` then `struct Player { i32 ammo }`.
- `player-array.mem`: `struct Player { i32 scores[3] }`.

The last two parse successfully; they isolate the layout emitter's restriction from syntax errors. Then write all six acceptance tests before the implementation:

| Test in `GenerateMemoryFile` | Schema | Expected result |
| --- | --- | --- |
| `WritesTheV1Files` | `player-v1.mem` | `true`; `out/generated/player-v1/` has `memory.h`, `engine_api.h`, `memory_layout.inc` |
| `PutsAmmoBeforeHpInV2` | `player-v2.mem` | `true`; `memory_layout.inc` has the `ammo` row, then the `hp` row |
| `RejectsAMissingSchema` | `missing.mem` | `false`; message contains `could not read schema` |
| `RejectsAnInvalidSchema` | `player-invalid.mem` | `false`; `invalid .mem schema`; no `memory.h` written |
| `RejectsMoreThanOneStruct` | `player-multi.mem` | `false`; `exactly one struct` |
| `RejectsNonScalarFields` | `player-array.mem` | `false`; `scalar fields` |

```c file:memory_test/generate_memory_test.c
// ... existing EmitLayoutFile tests ...

#define SCHEMAS "memory_test/schemas/"

UTEST(GenerateMemoryFile, WritesTheV1Files)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(generate_memory_file(arena, PATH_VIEW(SCHEMAS "player-v1.mem"),
                                         PATH_VIEW(GENERATED_DIR "/player-v1"), &err), err.message);
    char back[4096] = {0};
    EXPECT_TRUE_MSG(ReadTestFile(PATH_VIEW(GENERATED_DIR "/player-v1/memory.h"), back, sizeof(back), &err), err.message);
    EXPECT_TRUE_MSG(ReadTestFile(PATH_VIEW(GENERATED_DIR "/player-v1/engine_api.h"), back, sizeof(back), &err), err.message);
    EXPECT_TRUE_MSG(ReadTestFile(PATH_VIEW(GENERATED_DIR "/player-v1/memory_layout.inc"), back, sizeof(back), &err), err.message);
}

UTEST(GenerateMemoryFile, PutsAmmoBeforeHpInV2)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(generate_memory_file(arena, PATH_VIEW(SCHEMAS "player-v2.mem"),
                                         PATH_VIEW(GENERATED_DIR "/player-v2"), &err), err.message);
    char back[4096] = {0};
    ASSERT_TRUE_MSG(ReadTestFile(PATH_VIEW(GENERATED_DIR "/player-v2/memory_layout.inc"), back, sizeof(back), &err), err.message);
    EXPECT_TRUE(strstr(back, "    FIELD(STORAGE_I32, Player, ammo, int32_t),\n"
                             "    FIELD(STORAGE_I32, Player, hp, int32_t),\n") != NULL);
}

UTEST(GenerateMemoryFile, RejectsAMissingSchema)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    EXPECT_FALSE(generate_memory_file(arena, PATH_VIEW(SCHEMAS "missing.mem"), PATH_VIEW(GENERATED_DIR "/missing"), &err));
    EXPECT_TRUE(strstr(err.message, "could not read schema") != NULL);
}

UTEST(GenerateMemoryFile, RejectsAnInvalidSchema)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    EXPECT_FALSE(generate_memory_file(arena, PATH_VIEW(SCHEMAS "player-invalid.mem"),
                                      PATH_VIEW(GENERATED_DIR "/player-invalid"), &err));
    EXPECT_TRUE(strstr(err.message, "invalid .mem schema") != NULL);
    /* Nothing is written for a schema that didn't parse. */
    PlatformFile file = {0};
    EXPECT_FALSE(open_file(PATH_VIEW(GENERATED_DIR "/player-invalid/memory.h"), &file, &err));
}

UTEST(GenerateMemoryFile, RejectsMoreThanOneStruct)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    EXPECT_FALSE(generate_memory_file(arena, PATH_VIEW(SCHEMAS "player-multi.mem"),
                                      PATH_VIEW(GENERATED_DIR "/player-multi"), &err));
    EXPECT_TRUE(strstr(err.message, "exactly one struct") != NULL);
}

UTEST(GenerateMemoryFile, RejectsNonScalarFields)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    EXPECT_FALSE(generate_memory_file(arena, PATH_VIEW(SCHEMAS "player-array.mem"),
                                      PATH_VIEW(GENERATED_DIR "/player-array"), &err));
    EXPECT_TRUE(strstr(err.message, "scalar fields") != NULL);
}
```

The paths are relative to the repository root, where `devenv` starts the test program. Every rejection test checks its message, so the stub's `false` can't pass for the right answer.

> [!failure] Red
> Run `out\memory_test.exe --filter=GenerateMemoryFile.*` (POSIX: `out/memory_test '--filter=GenerateMemoryFile.*'`). All six fail: the two `Writes…` tests at their `ASSERT_TRUE_MSG` with `Message : generate_memory_file: not implemented`, the four rejections at the message check.

> [!success] Green
> Replace the stub. Save, and check `GenerateMemoryFile.*` and the rest of the suite.

```c file:memory/generate_memory.c
#define SCHEMA_MAX_BYTES 4096
#define OUTPUT_TEXT_BYTES (64u * 1024u)
#define OUTPUT_PATH_BYTES 1024u
/* Relative to the repository root, where devenv runs the builder and the test program. */
#define TEMPLATE_DIR "memory/templates/"

bool generate_memory_file(Arena *arena, PathView schema_path, PathView output_dir, Error *err)
{
    /* A separate Error: SET_ERROR must not read the buffer it is writing. */
    Error cause = {0};
    String source = {0};
    /* + 1 so a file of exactly SCHEMA_MAX_BYTES doesn't fill the buffer. */
    if (!read_schema(schema_path, arena, SCHEMA_MAX_BYTES + 1, &source, &cause)) {
        /* %.200s: room for the prefix (Lesson 04 §6.3). */
        SET_ERROR(err, "could not read schema: %.200s", cause.message);
        return false;
    }
    /* Every Token is a span into source, and source lives in arena: both outlive the emitters. */
    Schema doc = {0};
    if (!parse_schema(source.data, source.length, arena, &doc)) {
        SET_ERROR(err, "invalid .mem schema: %.*s", (int)schema_path.length, schema_path.data);
        return false;
    }
    /* Only the scalar fixture has a migration format so far. */
    if (doc.struct_count != 1) {
        SET_ERROR(err, "layout generation requires exactly one struct");
        return false;
    }
    const StructDecl *decl = doc.first_struct;
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        if (field->form != FIELD_VALUE || field->type == SCHEMA_STRUCT) {
            SET_ERROR(err, "layout generation requires scalar fields");
            return false;
        }
    }

    /* Build all three files in memory before touching the disk. */
    Text header = {0};
    Text api = {0};
    Text layout = {0};
    if (!text_init(&header, arena, OUTPUT_TEXT_BYTES) ||
        !text_init(&api, arena, OUTPUT_TEXT_BYTES) ||
        !text_init(&layout, arena, OUTPUT_TEXT_BYTES)) {
        SET_ERROR(err, "generate_memory_file: the arena has no room for the output text");
        return false;
    }
    if (!emit_memory_header(&header, source.data, decl)) {
        SET_ERROR(err, "generate_memory_file: memory.h does not fit in the text");
        return false;
    }
    if (!copy_template(&api, arena, PATH_VIEW("memory/engine_api.h"), err)) {
        return false;
    }
    if (!emit_layout_file(&layout, arena, PATH_VIEW(TEMPLATE_DIR "memory_layout_prefix.inc"),
                          PATH_VIEW(TEMPLATE_DIR "memory_layout_suffix.inc"), source.data, decl, err)) {
        return false;
    }

    if (!create_directory(output_dir, err)) {
        return false;
    }
    const struct {
        const char *name;
        const Text *text;
    } outputs[] = {
        { .name = "memory.h", .text = &header },
        { .name = "engine_api.h", .text = &api },
        { .name = "memory_layout.inc", .text = &layout },
    };
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i) {
        /* A Text joins the path, so a path that doesn't fit is a false, not a cut-off name. */
        Text path = {0};
        if (!text_init(&path, arena, OUTPUT_PATH_BYTES) ||
            !text_append(&path, "%.*s/%s", (int)output_dir.length, output_dir.data, outputs[i].name)) {
            SET_ERROR(err, "generate_memory_file: output path too long: %.*s/%s",
                      (int)output_dir.length, output_dir.data, outputs[i].name);
            return false;
        }
        const PathView file_path = { .data = path.data, .length = path.length };
        if (!write_text_file(file_path, outputs[i].text, err)) {
            return false;
        }
    }
    return true;
}
```

Every call here is to a function with its own tests: `read_schema`, `parse_schema`, the emitters, `copy_template`, `emit_layout_file`, `text_append`, and `write_text_file`. What's left for the acceptance tests to prove is the wiring: the order of the calls, the output file names, and the template paths.

The memory all stays in `arena` when the function returns; nothing here frees or rewinds it. That's the caller's lifetime to manage: a test's arena is reset by the next test, and Lesson 17's `build.exe` starts each run with a fresh arena. `OUTPUT_TEXT_BYTES` is a per-file budget, not a field limit. If valid input fails with `does not fit`, raise it or give the generator a bigger arena.

Open `out/generated/player-v2/memory_layout.inc`. Expect the macros first, then `fields_Player` with `ammo` before `hp`, then `regions`, then the three exports from the suffix: `engine_api_version`, `engine_get_layout_size`, and `engine_get_layout`. Everything under `out/generated/` is disposable: the tests rewrite it on every run.

- `could not read schema: open_file: …memory_test/schemas/player-v1.mem…`: the fixture is missing or misnamed, or the test program didn't start in the repository root. `devenv` starts it there; a debugger may not, so set its working directory.
- `open_file: … memory/templates/memory_layout_prefix.inc`: the template is missing or misnamed. The message names the path it looked for.

**What §6 doesn't guarantee.** Building everything first means a bad schema or a missing template writes nothing. But if writing the second or third file fails, the first one is already on disk. After any failed run, don't compile what's in the output directory; regenerate it. Writing to temporary names and renaming at the end would fix that; add it with its own acceptance case when it matters.

### 6.6 Compile the generated declarations

§4.4's `emit_schema_types` produced text that looks like C. Now prove a C compiler agrees. Write the header with a test, then compile a small caller against it:

```c file:memory_test/generate_memory_test.c
// ... existing GenerateMemoryFile tests ...

UTEST(SchemaDocument, WritesTypeHeader)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    Schema doc = {0};
    ASSERT_TRUE(parse_schema(kTypesSchema, sizeof(kTypesSchema) - 1, arena, &doc));
    Text text = {0};
    ASSERT_TRUE(text_init(&text, arena, 1024));
    ASSERT_TRUE(emit_schema_types(&text, kTypesSchema, &doc));
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(GENERATED_DIR "/schema_types"), &err), err.message);
    EXPECT_TRUE_MSG(write_text_file(PATH_VIEW(GENERATED_DIR "/schema_types/schema_types_check.h"), &text, &err), err.message);
}
```

Create `memory_test/fixtures/schema_types_smoke.c`. Don't add it to `TEST_SOURCES`: it has its own `main`, and it needs a header that only exists after the tests run. Give the pointer a target only for the lifetime of this program: it is a check of the C type, not a persistent reference.

```c file:memory_test/fixtures/schema_types_smoke.c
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

Save so the test writes the header, then compile and run the caller from the repository root:

```bat
cl /nologo /std:c11 /W4 /I out\generated\schema_types /Fo:out\ /Fe:out\schema_types_smoke.exe memory_test\fixtures\schema_types_smoke.c
out\schema_types_smoke.exe
```

```sh
cc -std=c99 -Wall -Wextra -pedantic -I out/generated/schema_types -o out/schema_types_smoke memory_test/fixtures/schema_types_smoke.c
out/schema_types_smoke
```

Expect no warnings and then `37 30 17`. If the compiler can't find the header, check that the test wrote `out/generated/schema_types/schema_types_check.h` and that you're in the repository root. If it cannot name `Stats`, inspect the order of the typedefs in that header. If `scores[2]` isn't a valid access, inspect the generated member declaration: it should read `int32_t scores[3];`.

**Why a command and not a test.** A test could run the same compiler line through `run_process` and check the exit code. Then every save would start a second compiler and depend on `cl` or `cc` being on `PATH` inside the test program. The test program never runs a compiler, the same rule the host follows. Compiling generated code is the builder's job: Lesson 17 makes the builder generate the headers and compile them, every time. Until then, this check runs when you ask for it.

## 7. What the generator proved

The `GenerateMemoryFile` tests prove that the generator turns a scalar `.mem` schema into `engine_api.h`, `memory.h`, and `memory_layout.inc` under `out/generated/<fixture>/`, and rejects malformed or unsupported input before it writes anything. §6.6 separately compiles the C types from a multi-struct document. You haven't yet proved that the layout output compiles and means what you intended: [Lesson 14 §3.6](14-dll-migration-tutorial.md#3.6%20Compile%20the%20generated%20tables%20and%20capture%20them) compiles both fixtures and drives the Lesson 07 planner with them. [Lesson 17](17-builder-tutorial.md) makes the builder call `generate_memory_file` before it compiles the engine.

**Predict, then verify.** Lesson 12 distinguished an invalid byte from a word the grammar doesn't accept. Does `i23` fail during scanning or parsing? You already ran `GenerateMemoryFile.RejectsAnInvalidSchema` in §6.5: it checks for `invalid .mem schema`, which `generate_memory_file` reports when `parse_schema` fails, not when the lexer does. `i23` is a valid identifier token; only the parser knows it isn't a type.

`hp` keeps its name and storage kind but moves from offset `0` to `4`. This checkpoint uses the generated `EngineMemory` aggregate as its whole block, so `REGION` can measure placement with `offsetof`. When you wire it into the [byte-zero `Memory` index](08-memory-index-tutorial.md), keep the generated **field** tables but take each **region's block offset** from that DLL's index. An offset measured in the aggregate does not describe a region placed after the index.

Next for the scalar fixtures: [14 · One-shot DLL migration](14-dll-migration-tutorial.md). It teaches the arena to measure, builds the snapshot code the suffix calls, compiles this section's output, and then moves `hp` between two real DLLs. The richer declarations from §4.4 and §6.6 are not yet part of that migration ABI.

### 7.1 Next checkpoint: Convert a pointer to an offset during migration

Treat a persistent pointer as a **reference to fix up**, not as a scalar `CopyOp`. First validate that the source pointer names a supported target in the source block. Then convert it to a **byte offset from the source block base**. After placing the target object in the destination, map that source offset to the target's **destination block offset**. The offset of the pointer *field* tells you where to read or write the reference; it is not the offset of the object it points to.

For the first test, let `Player.target` point to a `Stats` at source byte `64` (`0x40`), and place that same logical `Stats` at destination byte `80` (`0x50`). Put a different `Stats` sentinel at destination byte `64`, so reusing the source offset would pick the wrong object. Expect the fixup to record `64 → 80`, and verify that the destination's `target` resolves to the `Stats` at byte `80`, not the sentinel. A change of block base alone needs rebasing; a change of target placement also needs this remap.

If the destination stores an offset reference, write `80` in its declared offset format. If the destination field is still declared `Stats *`, use the mapped offset to construct a destination pointer and write that pointer; don't write integer bytes into a pointer field. Handle null separately. For the first fixture, accept only known object starts, and reject unsupported external, interior, or unmapped targets before publishing the candidate. Don't subtract an arbitrary pointer from the block base to try to validate it. This fixup is a future migration test, not part of the generated-header smoke test above.
