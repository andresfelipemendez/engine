# 05 · Build a tiny memory-schema generator in C

> [!info] What you'll accomplish
> 🔍 **Parse** a `.mem` schema by test-driving each parser function on its own: `parser_init`, `take`, `spelling_is`, `parse_field`, `parse_struct`, `parse_schema`.
>
> 🧠 **Explain** why each one works: which token it looks at, what it consumes, and where it leaves the cursor. Every function has a diagram.
>
> 🛠️ **Generate** C declarations and layout metadata the compiler can measure.

Finish [03 · Arena allocation](03-arena-tutorial.md) and [04 · Lexer](04-lexer-tutorial.md). Use the x64 Native Tools Command Prompt for MSVC builds and the same Google Test solution for checkpoints. The build-tool source and templates live in `memorymigration/memory/` beside the existing lexer. The inputs for these tests, wrappers, and generated outputs live under `memorymigration/memory_test/`. Reuse `memorymigration/memorymigration.slnx`; the generator is a command-line build of the same source, not a new Visual Studio project.

**Where this fits in migration.** Step 04 can find `hp` in source text, and Step 01a can move `hp` using hand-written field rows. This build tool connects them: read a tiny `.mem` schema and emit both the declarations and the metadata expressions from it, so a reorder can't leave a separate table out of date. The C compiler measures the layout; the generator doesn't guess offsets, and the runtime host doesn't read `.mem`. Step 06 takes the generated field rows and combines them with each DLL's live placement.

![The same generator processes two schemas. The compiler measures hp at field offset 0 in V1 and 4 in V2, giving each DLL its own table.](diagrams/codegen-pipeline.svg)

Predict which stage first knows that `hp` moved by four **memory** bytes. Compare the two field rows in `GeneratedLayout.FileFixturesDriveTheSamePlanner`, which [Step 06 §3.6](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL) compiles from this lesson's output; the lexer and parser do not compute either offset.

> [!tip] If you transcribed an earlier version of this lesson
> Copy your current `generate_memory.c` somewhere outside the project (for example, your desktop) so you can compare later. §3.1 tells you what to reset. Every green step is a few lines, and rebuilding the parser function by function is the fastest way to understand the code you already typed.

**How every checkpoint works.** Every function with logic in it is public, so each one gets its own tests. For each function, you write a test, add a stub so it compiles, and see the test fail on an *assertion*: not a compile error, not a crash. Then you make it pass with a hard-coded answer and write the next test that the hard-coded answer can't pass. The function becomes general one test at a time. You start from the outside, with the interface the generator needs, and build inward. Nowhere in this lesson do you write a function and test it afterwards.

## 1. Create two input fixtures

From the repository root, open or create `memorymigration/memory_test/schemas/` and save this first fixture. The checkout has prototype `player-v1.m` and `player-v2.m` files; the commands below use the `.mem` names and the field order shown here. These are inputs read by `devenv --generate`, not files MSVC compiles.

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

This starter lesson accepts exactly one struct per file. [Step 05c](05c-schema-document-tutorial.md) picks up after §3.8 and replaces the fixed field array, changes the rule to `struct_definition+ EOF`, and adds earlier-defined types, pointers, and fixed arrays. Leave defaults and numeric field IDs out of the grammar too. The engine initializes its defaults. The host matches names within each struct, so for now renaming a field means removing the old field and adding a new one.

## 2. Teach the lexer just three new tokens

The parser in §3 needs to see `struct`, `{`, and `}` as their own token kinds. Prove that the lexer doesn't produce them yet before changing it.

In `memorymigration/memory/lexer.h`, ensure `TokenKind` contains `TOK_KW_STRUCT`, `TOK_LBRACE`, and `TOK_RBRACE`. Don't add duplicates if you kept them from the checkout. Adding enum names isn't behavior; it only lets the test below compile, so the failure you see is an assertion rather than an "undeclared identifier" error.

Then append this test to `memorymigration/memory_test/lexer_test.cpp` (the file renamed in Step 04), after the existing `Lexer` tests. If you kept working `struct` and brace recognition from the checkout, run the test as a baseline: it should already pass. To replay red, temporarily remove only the `struct` branch and brace cases, not the enum entries.

```c file:memorymigration/memory_test/lexter_test.cpp
// ... (your existing Lexer tests)

TEST(Lexer, ScansAStructHeaderAndBraces)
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
        EXPECT_EQ(expected[i], lexer_next(&lex).kind) << "token " << i;
    }
}
```

The `<< "token " << i` part is Google Test's way to attach a note to a failure, so the output tells you *which* token was wrong.

> [!failure] Red
> Build and run `Lexer.ScansAStructHeaderAndBraces`. Expect three failures: token 0 is `TOK_IDENTIFIER` instead of `TOK_KW_STRUCT`, and tokens 2 and 5 are `TOK_ERROR` instead of the brace kinds. Google Test prints enum values as numbers; compare them with the order in your `TokenKind`.

> [!success] Green (keyword)
> In `memorymigration/memory/lexer.c`, add the `struct` check to `name_kind` before its fallback. Rerun: token 0 now passes; tokens 2 and 5 still fail.

```c file:memorymigration/memory/lexer.c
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

**Why this works.** A keyword is an identifier with a reserved spelling, so it goes through the same word scanner and is only relabeled at the end by `name_kind`. A brace is a single byte, so it goes in the one-byte switch. Nothing else in the lexer changes.

Note what the lexer *still* can't tell you: `i32 hp` and `hp i32` produce the same two `TOK_IDENTIFIER` tokens. Telling a type from a name depends on **position**, and position is the parser's job.

## 3. Parse one struct in generate_memory.c

Every parser function in this section is **public**: declared in `generate_memory.h` and called directly from Google Test. A function you can call is a function you can test on its own, with the smallest input that exercises it. `take` can be tested on `"{ hp"` without a struct around it. Nothing here is engine runtime API: the generator is a build tool, so exposing its pieces costs nothing. Public C names share one global namespace; if one ever collides with another library, add a `schema_` prefix.

Each function is grown the same way:

1. Write a test that calls it and states the result you expect.
2. Add a stub so the test compiles, run it, and watch the assertion fail.
3. Make it pass with the dumbest code possible, usually a hard-coded value.
4. Write another test that the hard-coded value can't pass. Generalize just enough.
5. Repeat until the tests leave no room for a shortcut. Rerun every earlier test after each green.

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

### 3.1 Make the headers usable from C++ tests

`generate_memory.h` will declare types that contain `Token` and `Lexer`, so it includes `lexer.h`. [Step 04 §1](04-lexer-tutorial.md#1.%20Decide%20what%20a%20token%20looks%20like%20(%60lexer.h%60)) already gave `lexer.h` its own `extern "C"` block, which lets the C++ tests link to C functions. If your copy predates that, add the block now, after `#include <stddef.h>`, and drop the hand-written `extern "C" { }` around the include in your lexer test file.

The checkout already compiles `generate_memory.c` into `memory.lib`; it's the prototype with a public `schema_field_count` and private parser and emitter functions. It doesn't yet implement the `--generate` workflow. To work through this lesson's red–green sequence, save that source outside the checkout for comparison, then replace its contents as shown below. Remove both old `SchemaParser` tests from `test.cpp`, along with their `schema_field_count` calls; the new tests replace them. Keep `#include "generate_memory.h"` in `test.cpp` (or add it after `memory.h` if absent). Reset `memorymigration/memory/generate_memory.h`, including the old `schema_field_count` declaration, to this shell:

```c file:memorymigration/memory/generate_memory.h
#ifndef GENERATE_MEMORY_H
#define GENERATE_MEMORY_H

#include <stddef.h>
#include <stdio.h>
#include "lexer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Declarations go here, one step at a time. */

#ifdef __cplusplus
}
#endif

#endif
```

```c file:memorymigration/memory/generate_memory.c
#include "generate_memory.h"
#include <string.h>
```

Build `memory` and `memory_tests`; everything that passed before still passes.

### 3.2 Start from the outside: `parse_schema`

Start where the generator will use the parser: "give me text, get a `StructDecl` back". Writing this test first decides the types the rest of the section must fill. Add them and the declaration to `generate_memory.h`, inside the `extern "C"` block:

```c file:memorymigration/memory/generate_memory.h
#define SCHEMA_MAX_FIELDS 32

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
    FieldDecl fields[SCHEMA_MAX_FIELDS];
} StructDecl;

/* file = struct_definition EOF. Returns 1 and fills out for valid text, else 0. */
int parse_schema(const char *source, size_t length, StructDecl *out);
```

Add a stub to `generate_memory.c`:

```c file:memorymigration/memory/generate_memory.c
// ... (includes)

int parse_schema(const char *source, size_t length, StructDecl *out)
{
    (void)source;
    (void)length;
    (void)out;
    return 0;
}
```

Append the first test to `memorymigration/memory_test/test.cpp`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(ParseSchema, ParsesOneFieldStruct)
{
    const char text[] = "struct Player { i32 hp }";
    StructDecl decl = {};
    EXPECT_EQ(1, parse_schema(text, sizeof(text) - 1, &decl));
    EXPECT_EQ(1u, decl.field_count);
}
```

`sizeof(text) - 1` is the length without the terminating zero byte: the lexer works with a byte count, not a C string. `StructDecl decl = {};` zero-fills the struct. In C you'd write `= {0}`, but in C++ that `0` would land in `name.kind`, an enum, and C++ won't convert an `int` to an enum. Every test in this lesson uses `= {}` for that reason.

> [!failure] Red
> Build and run `ParseSchema.ParsesOneFieldStruct`. Both assertions fail: `parse_schema` returns `0` and `field_count` stays `0`.

> [!success] Green
> Fake it. Replace the stub's `(void)out;` and `return 0;`:

```c file:memorymigration/memory/generate_memory.c
int parse_schema(const char *source, size_t length, StructDecl *out)
{
    (void)source;
    (void)length;
    out->field_count = 1;
    return 1;
}
```

That's not a parser, and it doesn't need to be yet: the test only asked for `1` and `1`. Now write a test the fake can't pass:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseSchema test)

TEST(ParseSchema, RejectsAnUnknownType)
{
    /* i23 is a valid identifier token, so only the parser can reject it. */
    const char text[] = "struct Player { i23 hp }";
    StructDecl decl = {};
    EXPECT_EQ(0, parse_schema(text, sizeof(text) - 1, &decl));
}
```

> [!failure] Red
> Expected `0`, actual `1`.

**Park it and go one level in.** To pass this honestly, `parse_schema` has to step through tokens, check a type word, and understand fields. None of those pieces exists yet. Rename the test to `DISABLED_RejectsAnUnknownType`. Google Test skips tests whose name starts with `DISABLED_` and prints `YOU HAVE 1 DISABLED TEST` after every run ([Temporarily disabling tests](https://google.github.io/googletest/advanced.html#temporarily-disabling-tests)), so the outer goal stays visible. Now build the inner pieces, each with its own tests, and come back in §3.8.

### 3.3 `parser_init`: load the first token

![Before parser_init, current is a zeroed token that reads as TOK_EOF. After it, current is the struct token and the lexer position is 6.](diagrams/parser-init.svg)

**Predict:** a parser that skipped this step would see `TOK_EOF` before reading anything. Why? (Look at the "Before" row: a zeroed `Token` has kind `0`, the first enum value.)

Declare the parser state and the function in `generate_memory.h`, after `StructDecl`:

```c file:memorymigration/memory/generate_memory.h
typedef struct {
    Lexer lex;
    /* The first token nobody has consumed yet. */
    Token current;
} Parser;

void parser_init(Parser *p, const char *source, size_t length);
```

Add an empty stub in `generate_memory.c` that casts its three parameters to `void`. Then test it:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(ParserInit, LoadsTheFirstToken)
{
    const char text[] = "struct Player";
    Parser p = {};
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

```c file:memorymigration/memory/generate_memory.c
void parser_init(Parser *p, const char *source, size_t length)
{
    (void)source;
    (void)length;
    p->current = (Token){ .kind = TOK_KW_STRUCT, .start = 0, .length = 6 };
}
```

Break the fake with different text:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParserInit test)

TEST(ParserInit, SkipsLeadingSpaceLikeTheLexer)
{
    const char text[] = "  hp";
    Parser p = {};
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

```c file:memorymigration/memory/generate_memory.c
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

```c file:memorymigration/memory/generate_memory.h
/* If current has this kind: copy it to *out (unless out is NULL), advance, return 1. Else return 0. */
int take(Parser *p, TokenKind kind, Token *out);
```

Stub: cast the parameters to `void`, `return 0;`. Every `take` test parses the same two tokens, `{` then `hp`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(Take, AcceptsTheExpectedKind)
{
    const char text[] = "{ hp";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_EQ(1, take(&p, TOK_LBRACE, NULL));
}
```

> [!failure] Red
> Expected `1`, actual `0`.

> [!success] Green
> Fake it: replace `return 0;` with `return 1;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing Take tests)

TEST(Take, RefusesADifferentKind)
{
    const char text[] = "{ hp";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    EXPECT_EQ(0, take(&p, TOK_RBRACE, NULL));
}
```

> [!failure] Red
> Expected `0`, actual `1`.

> [!success] Green
> Compare the kinds. Rerun `Take.*`.

```c file:memorymigration/memory/generate_memory.c
int take(Parser *p, TokenKind kind, Token *out)
{
    (void)out;
    if (p->current.kind != kind) {
        return 0;
    }
    return 1;
}
```

`take` answers correctly but never moves. The next test catches that:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing Take tests)

TEST(Take, MovesToTheNextToken)
{
    const char text[] = "{ hp";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    ASSERT_EQ(1, take(&p, TOK_LBRACE, NULL));
    EXPECT_EQ(TOK_IDENTIFIER, p.current.kind);
    EXPECT_EQ(2u, p.current.start);
}
```

> [!failure] Red
> `current` is still `{` at byte 0.

> [!success] Green
> Load the next token before `return 1;`.

```c file:memorymigration/memory/generate_memory.c
int take(Parser *p, TokenKind kind, Token *out)
{
    (void)out;
    if (p->current.kind != kind) {
        return 0;
    }
    p->current = lexer_next(&p->lex);
    return 1;
}
```

Now pin the right panel of the diagram:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing Take tests)

TEST(Take, StaysOnTheTokenItRefused)
{
    const char text[] = "{ hp";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    ASSERT_EQ(0, take(&p, TOK_RBRACE, NULL));
    EXPECT_EQ(TOK_LBRACE, p.current.kind);
    EXPECT_EQ(0u, p.current.start);
}
```

It passes immediately, because the kind check already returns before advancing. A test that has never failed hasn't proved it can, so do a **mutation check**: add `p->current = lexer_next(&p->lex);` just before `return 0;`, rerun, and watch this test fail while `RefusesADifferentKind` still passes. That's why both tests exist: one checks the answer, the other checks that a refusal moves nothing. Remove the line.

Last, the token itself. `parse_struct` and `parse_field` will need the name tokens they take:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing Take tests)

TEST(Take, CopiesTheTokenItConsumed)
{
    const char text[] = "{ hp";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    Token got = {};
    ASSERT_EQ(1, take(&p, TOK_LBRACE, &got));
    EXPECT_EQ(TOK_LBRACE, got.kind);
    EXPECT_EQ(0u, got.start);
    EXPECT_EQ(1u, got.length);
}
```

> [!failure] Red
> `got` stays zeroed: kind `TOK_EOF`, length `0`.

> [!success] Green
> Copy `current` into `*out` after the kind check and before advancing. Rerun `Take.*`.

```c file:memorymigration/memory/generate_memory.c
int take(Parser *p, TokenKind kind, Token *out)
{
    if (p->current.kind != kind) {
        /* Leave the refused token current so an error can point at it. */
        return 0;
    }
    /* The four earlier tests pass NULL: callers that only need the kind skip the copy. */
    if (out != NULL) {
        *out = p->current;
    }
    p->current = lexer_next(&p->lex);
    return 1;
}
```

**Why this works.** Two details are forced by tests you already have:

- **The `NULL` check.** The first four tests pass `NULL`. Without the check they'd write through a null pointer and crash. That's the reason the `NULL` tests came first: they make the guard necessary rather than speculative.
- **Copy before advancing.** After `lexer_next`, `current` is `hp`. Mutation check: swap the copy and the advance; `CopiesTheTokenItConsumed` fails with `IDENTIFIER` at byte `2`. Swap them back.

### 3.5 `spelling_is`: compare a token with a word

![Byte grid of "u32 i32": the token spans offsets 4 to 6, lengths match, memcmp matches. Byte grid of "i320": length 4 differs from 3, so it returns 0 without reading bytes.](diagrams/spelling-is.svg)

**Predict:** why can't this use `strcmp`? (A token isn't zero-terminated: `source + 4` in `"u32 i32"` is followed by more text, or by nothing at all.)

Declare it after `take`:

```c file:memorymigration/memory/generate_memory.h
/* 1 if the bytes t covers in source are exactly word. */
int spelling_is(const char *source, Token t, const char *word);
```

Stub returns `0`. These tests build the `Token` by hand, with no lexer, so each one controls the span exactly:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(SpellingIs, MatchesTheSameWord)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 3 };
    EXPECT_EQ(1, spelling_is("i32", t, "i32"));
}
```

> [!failure] Red
> Expected `1`, actual `0`.

> [!success] Green
> Fake it: `return 1;` (keep the `(void)` casts).

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SpellingIs tests)

TEST(SpellingIs, RejectsADifferentWord)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 3 };
    EXPECT_EQ(0, spelling_is("i23", t, "i32"));
}
```

> [!failure] Red
> Expected `0`, actual `1`.

> [!success] Green
> Compare bytes. This version ignores where the token starts; the next test exposes that.

```c file:memorymigration/memory/generate_memory.c
int spelling_is(const char *source, Token t, const char *word)
{
    (void)t;
    return memcmp(source, word, strlen(word)) == 0;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SpellingIs tests)

TEST(SpellingIs, ReadsTheTokensOwnBytes)
{
    /* The token is the second word, so its bytes start at offset 4. */
    const Token t = { .kind = TOK_IDENTIFIER, .start = 4, .length = 3 };
    EXPECT_EQ(1, spelling_is("u32 i32", t, "i32"));
}
```

> [!failure] Red
> Expected `1`, actual `0`: it compared `u32`, the first three bytes of the source.

> [!success] Green
> Start the comparison at `source + t.start`, and remove `(void)t;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing SpellingIs tests)

TEST(SpellingIs, RejectsALongerTokenWithTheSamePrefix)
{
    const Token t = { .kind = TOK_IDENTIFIER, .start = 0, .length = 4 };
    EXPECT_EQ(0, spelling_is("i320", t, "i32"));
}
```

> [!failure] Red
> Expected `0`, actual `1`: the first three bytes of `i320` are `i32`.

> [!success] Green
> Compare lengths first. Rerun `SpellingIs.*`.

```c file:memorymigration/memory/generate_memory.c
int spelling_is(const char *source, Token t, const char *word)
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

```c file:memorymigration/memory/generate_memory.h
/* field = type_name name. On success current is the token after the name. */
int parse_field(Parser *p, FieldDecl *out);
```

Stub returns `0`. Every test starts the parser at the first token of a field:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(ParseField, ParsesAnI32Field)
{
    const char text[] = "i32 hp }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    EXPECT_EQ(1, parse_field(&p, &field));
    EXPECT_EQ(SCHEMA_I32, field.type);
    EXPECT_EQ(4u, field.name.start);
    EXPECT_EQ(2u, field.name.length);
}
```

`FieldDecl field = {};` zero-fills the struct, like `StructDecl` in §3.2.

> [!failure] Red
> Expected `1`, actual `0`; the name span is `0`, `0`.

> [!success] Green
> Fake the whole field:

```c file:memorymigration/memory/generate_memory.c
int parse_field(Parser *p, FieldDecl *out)
{
    (void)p;
    out->type = SCHEMA_I32;
    out->name = (Token){ .kind = TOK_IDENTIFIER, .start = 4, .length = 2 };
    return 1;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseField tests)

TEST(ParseField, TakesTheNameAndStopsAfterIt)
{
    const char text[] = "i32 ammo }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    ASSERT_EQ(1, parse_field(&p, &field));
    EXPECT_EQ(4u, field.name.length);
    /* Leave the cursor on the token after the field, ready for the caller. */
    EXPECT_EQ(TOK_RBRACE, p.current.kind);
}
```

> [!failure] Red
> The name length is `2` (the hard-coded `hp`) and `current` is still `i32`.

> [!success] Green
> Use `take` for both words. The type is still hard-coded.

```c file:memorymigration/memory/generate_memory.c
int parse_field(Parser *p, FieldDecl *out)
{
    out->type = SCHEMA_I32;
    take(p, TOK_IDENTIFIER, NULL);
    return take(p, TOK_IDENTIFIER, &out->name);
}
```

This version accepts *any* word as a type. Prove it:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseField tests)

TEST(ParseField, RejectsAnUnknownType)
{
    const char text[] = "i23 hp }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    EXPECT_EQ(0, parse_field(&p, &field));
}
```

> [!failure] Red
> Expected `0`, actual `1`.

> [!success] Green
> Check the spelling before consuming anything. Rerun `ParseField.*`.

```c file:memorymigration/memory/generate_memory.c
int parse_field(Parser *p, FieldDecl *out)
{
    /* Look without consuming: on an unknown type, current must still point at it. */
    if (spelling_is(p->lex.source, p->current, "i32")) {
        out->type = SCHEMA_I32;
    } else {
        return 0;
    }
    /* The spelling matched, so current is an identifier and this take cannot fail. */
    take(p, TOK_IDENTIFIER, NULL);
    return take(p, TOK_IDENTIFIER, &out->name);
}
```

Pin the failure path from the diagram:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseField tests)

TEST(ParseField, LeavesAnUnknownTypeUnderTheCursor)
{
    const char text[] = "i23 hp }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    ASSERT_EQ(0, parse_field(&p, &field));
    EXPECT_EQ(0u, p.current.start);
}
```

It passes. Mutation check: move the first `take` above the `if`; this test fails (and so does `ParsesAnI32Field`, because the parser now checks `hp` as the type). Move it back.

Now a second type. Add `SCHEMA_U32` to `SchemaType` in the header first, so the test compiles:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseField tests)

TEST(ParseField, ParsesAU32Field)
{
    const char text[] = "u32 score }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    ASSERT_EQ(1, parse_field(&p, &field));
    EXPECT_EQ(SCHEMA_U32, field.type);
}
```

> [!failure] Red
> Expected `1`, actual `0`: `u32` isn't a known spelling.

> [!success] Green
> Add a branch between the `i32` check and the `else`. Rerun `ParseField.*`.

```c file:memorymigration/memory/generate_memory.c
    if (spelling_is(p->lex.source, p->current, "i32")) {
        out->type = SCHEMA_I32;
    } else if (spelling_is(p->lex.source, p->current, "u32")) {
        out->type = SCHEMA_U32;
    } else {
        return 0;
    }
```

Last, a field with no name:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseField tests)

TEST(ParseField, RejectsAFieldWithoutAName)
{
    const char text[] = "i32 }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    FieldDecl field = {};
    EXPECT_EQ(0, parse_field(&p, &field));
}
```

It passes immediately: the second `take` refuses `}`. The code got this right as a side effect of using `take` for the name in the second test. Mutation check: replace `return take(p, TOK_IDENTIFIER, &out->name);` with `take(p, TOK_IDENTIFIER, &out->name); return 1;` and watch it fail. Restore it.

**Why this works.** A type and a name are both identifiers. Only their **position** tells them apart: the first word of a field is a type, the second is a name. `parse_field` encodes that order. It decides by looking at `current` (no consumption), then consumes exactly two tokens, and its return value comes from the last `take`. If your transcribed version also checks `p->current.kind != TOK_IDENTIFIER` first, that check can never change the result: anything spelled `i32` is an identifier.

### 3.7 `parse_struct`: header, loop, close

![parse_struct on "struct Player { i32 ammo i32 hp }": three header takes, a loop calling parse_field while current is not the closing brace, then take of the brace. The StructDecl holds only spans.](diagrams/parse-struct.svg)

**Predict:** the loop never counts fields in advance. What does it look at to decide whether another field follows?

Declare it after `parse_field`:

```c file:memorymigration/memory/generate_memory.h
/* struct_definition = "struct" name "{" field+ "}" */
int parse_struct(Parser *p, StructDecl *out);
```

Stub returns `0`. Tests start the parser at `struct`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests)

TEST(ParseStruct, ParsesOneFieldStruct)
{
    const char text[] = "struct Player { i32 hp }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    StructDecl decl = {};
    EXPECT_EQ(1, parse_struct(&p, &decl));
    EXPECT_EQ(7u, decl.name.start);
    EXPECT_EQ(6u, decl.name.length);
    EXPECT_EQ(1u, decl.field_count);
}
```

> [!failure] Red
> Expected `1`, actual `0`; name and count are zero.

> [!success] Green
> Fake it:

```c file:memorymigration/memory/generate_memory.c
int parse_struct(Parser *p, StructDecl *out)
{
    (void)p;
    out->name = (Token){ .kind = TOK_IDENTIFIER, .start = 7, .length = 6 };
    out->field_count = 1;
    return 1;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, StoresTheNameAndTheField)
{
    const char text[] = "struct Enemy { i32 hp }";
    Parser p = {};
    parser_init(&p, text, sizeof(text) - 1);
    StructDecl decl = {};
    ASSERT_EQ(1, parse_struct(&p, &decl));
    EXPECT_EQ(5u, decl.name.length);
    EXPECT_EQ(19u, decl.fields[0].name.start);
}
```

> [!failure] Red
> Name length `6` instead of `5`; field start `0` instead of `19`.

> [!success] Green
> Walk the grammar in order with the tested pieces. **Ignore every result for now**: no test has asked for a rejection yet.

```c file:memorymigration/memory/generate_memory.c
int parse_struct(Parser *p, StructDecl *out)
{
    take(p, TOK_KW_STRUCT, NULL);
    take(p, TOK_IDENTIFIER, &out->name);
    take(p, TOK_LBRACE, NULL);
    parse_field(p, &out->fields[0]);
    take(p, TOK_RBRACE, NULL);
    out->field_count = 1;
    return 1;
}
```

Each of the next five tests breaks one ignored result. Each fails with `1` against this code, and each green step adds exactly one check. Append each test, see it fail, then make its change and rerun `ParseStruct.*`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

/* Parses text as a struct and returns parse_struct's result. */
static int ParseStructText(const char *text, StructDecl *decl)
{
    Parser p = {};
    parser_init(&p, text, strlen(text));
    return parse_struct(&p, decl);
}

TEST(ParseStruct, RejectsAMissingStructKeyword)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("Player { i32 hp }", &decl));
}
```

`strlen` needs `<string.h>`; add `#include <string.h>` near the top of `test.cpp`.

> [!failure] Red
> `ParseStruct.RejectsAMissingStructKeyword` gets `1`: the first `take` fails, but the function ignores it.

> [!success] Green
> Replace the first line, `take(p, TOK_KW_STRUCT, NULL);`, with:

```c file:memorymigration/memory/generate_memory.c
    if (!take(p, TOK_KW_STRUCT, NULL)) {
        return 0;
    }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, RejectsAMissingName)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("struct { i32 hp }", &decl));
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingName` gets `1`: the name `take` finds `{`, not an identifier.

> [!success] Green
> Wrap `take(p, TOK_IDENTIFIER, &out->name);` in `if (!take(...)) { return 0; }` using the same arguments.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, RejectsAMissingOpeningBrace)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("struct Player i32 hp }", &decl));
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingOpeningBrace` gets `1`: the brace `take` finds `i32` and leaves it for the field parser.

> [!success] Green
> Check `take(p, TOK_LBRACE, NULL)` the same way.

**Refactor with the suite green.** Three `if` blocks that each return `0` say "these must all succeed, in order". Merge them into one condition and rerun `ParseStruct.*`:

```c file:memorymigration/memory/generate_memory.c
    /* || stops at the first failed take, so the checks run in grammar order. */
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return 0;
    }
```

`||` evaluates left to right and stops at the first operand that is true ([C99 §6.5.14](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). Each `!take(...)` is true only on failure, so the chain stops at the first wrong token and consumes nothing after it.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, RejectsABadField)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("struct Player { i23 hp }", &decl));
}
```

> [!failure] Red
> `ParseStruct.RejectsABadField` gets `1`: the header is valid and the failed field parse is ignored.

> [!success] Green
> Replace `parse_field(p, &out->fields[0]);` with a checked call:

```c file:memorymigration/memory/generate_memory.c
    if (!parse_field(p, &out->fields[0])) {
        return 0;
    }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, RejectsAMissingClosingBrace)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("struct Player { i32 hp", &decl));
}
```

> [!failure] Red
> `ParseStruct.RejectsAMissingClosingBrace` gets `1`: the final `take` sees EOF but its result is ignored.

> [!success] Green
> Move `out->field_count = 1;` above the brace, and return the brace's result:

```c file:memorymigration/memory/generate_memory.c
    out->field_count = 1;
    return take(p, TOK_RBRACE, NULL);
}
```

Now the one-field assumption. A second field is the test that breaks it:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, ParsesEveryField)
{
    const char text[] = "struct Player { i32 ammo i32 hp }";
    StructDecl decl = {};
    ASSERT_EQ(1, ParseStructText(text, &decl));
    ASSERT_EQ(2u, decl.field_count);
    EXPECT_EQ(20u, decl.fields[0].name.start);
    EXPECT_EQ(29u, decl.fields[1].name.start);
}
```

> [!failure] Red
> Expected `1`, actual `0`. After `ammo`, the code demands `}` but finds the second `i32`.

> [!success] Green
> Replace everything after the header check (the single `parse_field` call through the final `return`) with a loop. Set `field_count` to `0` as the function's first line. Rerun `ParseStruct.*` and every earlier suite.

```c file:memorymigration/memory/generate_memory.c
int parse_struct(Parser *p, StructDecl *out)
{
    out->field_count = 0;
    // ... (keep the header check joined by ||)

    /* field+ : keep parsing fields until the next token is the closing brace. */
    while (p->current.kind != TOK_RBRACE) {
        /* Without this check, field 33 would be written past the end of fields[]. */
        if (out->field_count == SCHEMA_MAX_FIELDS) {
            return 0;
        }
        if (!parse_field(p, &out->fields[out->field_count])) {
            return 0;
        }
        ++out->field_count;
    }
    return take(p, TOK_RBRACE, NULL);
}
```

The capacity check comes before its test on purpose: for 33 fields, the failing result without it would be a write past the end of `fields[]`. That's undefined behavior, not an assertion. The limit tests below pin it safely.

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

**Why the loop always ends.** Each pass either returns `0` or runs a successful `parse_field`, which consumes exactly two tokens. The lexer always moves forward and eventually returns `TOK_EOF`. EOF isn't `}`, so the loop doesn't stop there by itself. But EOF isn't spelled `i32` either, so `parse_field` fails and the loop returns `0`. No separate EOF check is needed.

**What about lexer errors?** For `struct Player { i32 hp @ }`, the lexer returns `TOK_ERROR` for `@`. `TOK_ERROR` never matches a kind `take` expects or a type spelling, so the parser rejects it with no special case.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

TEST(ParseStruct, RejectsAnEmptyStruct)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseStructText("struct Player { }", &decl));
}
```

> [!failure] Red
> Expected `0`, actual `1`. `current` is `}` on the first `while` test, so the loop never runs and the parse "succeeds" with zero fields.

The grammar says `field+`, one or more, and C agrees: a struct needs at least one member ([C99 §6.7.2.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf), *struct-declaration-list*). An empty `typedef struct { } Player;` wouldn't compile in MSVC.

> [!success] Green
> Add this check between the loop and the final `take`. Rerun `ParseStruct.*`.

```c file:memorymigration/memory/generate_memory.c
    // ... (keep the while loop above)
    /* field+ means at least one field; C rejects an empty struct anyway. */
    if (out->field_count == 0) {
        return 0;
    }
    return take(p, TOK_RBRACE, NULL);
```

Finally, pin the field limit:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseStruct tests)

/* Builds "struct Big { i32 f0 i32 f1 ... }"; 33 fields need about 280 bytes. */
static int ParseGeneratedFields(int count, StructDecl *decl)
{
    char text[512];
    int used = snprintf(text, sizeof(text), "struct Big {");
    for (int i = 0; i < count; ++i) {
        used += snprintf(text + used, sizeof(text) - used, " i32 f%d", i);
    }
    used += snprintf(text + used, sizeof(text) - used, " }");
    return ParseStructText(text, decl);
}

TEST(ParseStruct, AcceptsTheFieldLimit)
{
    StructDecl decl = {};
    ASSERT_EQ(1, ParseGeneratedFields(SCHEMA_MAX_FIELDS, &decl));
    EXPECT_EQ((size_t)SCHEMA_MAX_FIELDS, decl.field_count);
}

TEST(ParseStruct, RejectsOneFieldOverTheLimit)
{
    StructDecl decl = {};
    EXPECT_EQ(0, ParseGeneratedFields(SCHEMA_MAX_FIELDS + 1, &decl));
}
```

Both should pass. Compare your completed `parse_struct` against this listing before moving on; this is a recap, not a second definition to append.

```c file:memorymigration/memory/generate_memory.c
int parse_struct(Parser *p, StructDecl *out)
{
    out->field_count = 0;
    /* Take the header in grammar order; stop at the first mismatch. */
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return 0;
    }
    while (p->current.kind != TOK_RBRACE) {
        /* Check capacity before asking parse_field to write the next row. */
        if (out->field_count == SCHEMA_MAX_FIELDS) {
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
}
```

Mutation check: change the guard to `SCHEMA_MAX_FIELDS - 1` and watch `AcceptsTheFieldLimit` fail. Restore it. Don't mutate it the other way: removing the guard brings back the out-of-bounds write. `snprintf` needs `<stdio.h>`, which `generate_memory.h` already includes.

### 3.8 Back outside: finish `parse_schema`

![parse_schema: in valid text, current is EOF after parse_struct, so it returns 1. With an extra closing brace, parse_struct still succeeds but current is the extra brace, so it returns 0.](diagrams/parse-schema.svg)

Remove `DISABLED_` from `RejectsAnUnknownType`.

> [!failure] Red
> Run `ParseSchema.*`: the fake still returns `1`.

> [!success] Green
> Replace the fake with the pieces you built. Rerun everything.

```c file:memorymigration/memory/generate_memory.c
int parse_schema(const char *source, size_t length, StructDecl *out)
{
    Parser p;
    parser_init(&p, source, length);
    return parse_struct(&p, out);
}
```

One rule of the grammar is still missing, the `EOF` in `file = struct_definition EOF`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseSchema tests)

TEST(ParseSchema, RejectsTextAfterTheStruct)
{
    const char text[] = "struct Player { i32 hp } }";
    StructDecl decl = {};
    EXPECT_EQ(0, parse_schema(text, sizeof(text) - 1, &decl));
}
```

> [!failure] Red
> Expected `0`, actual `1`: the text *starts* with a valid struct, a **valid prefix**.

> [!success] Green
> Require EOF after the struct. Rerun every suite.

```c file:memorymigration/memory/generate_memory.c
    /* && skips the EOF check when the struct already failed. */
    return parse_struct(&p, out) && p.current.kind == TOK_EOF;
```

**Why this works.** By the invariant, when `parse_struct` succeeds, `current` is the first token after the struct. In a valid file that can only be `TOK_EOF`.

### 3.9 Predict, then check

Answer each question before opening the answers, then add the case as a `ParseSchema` test and run it.

1. `struct Player { hp i32 }`
2. `struct Player { i32 struct }`
3. `struct Player{i32 hp}` (no spaces)
4. `struct Player { i32 hp } // trailing comment`

> [!question]- Answers
> 1. `0`. `parse_field` looks at `hp`, which isn't a type spelling. Position decides meaning.
> 2. `0`. `struct` lexes as `TOK_KW_STRUCT`, so the name `take` in `parse_field` refuses it. Keywords can't be field names.
> 3. `1`. The lexer splits words at punctuation, so the tokens are the same as with spaces.
> 4. `1`. The lexer skips comments, so the token after `}` is `TOK_EOF`.

**Your turn: duplicate names.** `struct Player { i32 hp i32 hp }` parses as two fields today, but the C compiler would reject the generated struct ("redefinition"). Write `ParseStruct.RejectsDuplicateFieldNames`, see it fail with `1`, and make it pass. You'll need to compare two token spans; decide whether that deserves its own function with its own tests (say, `same_spelling(source, a, b)`), and whether the check belongs inside the loop or after it.

**What §3 proved.** Each function does its one job, and the tests list every input it handles. The spans these functions store are checked by the emitter tests in §4.

## 4. Emit memory.h one line at a time

The emitter turns a `StructDecl` back into C. Its target for the V2 fixture:

```c file:memorymigration/memory_test/build/v2/memory.h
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

Each emitter is public and takes an already-parsed `StructDecl`, so its tests are only about text.

### 4.1 Test helpers that capture emitted text

Emitters write to a `FILE *`, the same type a real output file uses. Add these helpers to `test.cpp`, above the first emitter test. They use a scratch file in the test's working directory, not `tmpfile()`: the Microsoft C runtime [creates `tmpfile` files in the drive's root directory](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/tmpfile), which can fail without administrator rights.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing parser tests)

static const char *const kScratchPath = "generate_memory_test.out";

/* Binary mode so "\n" stays one byte on Windows. */
static FILE *OpenScratch(void)
{
    return fopen(kScratchPath, "w+b");
}

/* Reads back everything written to file, then closes and deletes it. */
static void ReadBack(FILE *file, char *text, size_t capacity)
{
    /* A read after a write on the same stream must be separated by a seek. */
    rewind(file);
    size_t n = fread(text, 1, capacity - 1, file);
    text[n] = '\0';
    fclose(file);
    remove(kScratchPath);
}

typedef void (*EmitFn)(FILE *out, const char *source, const StructDecl *decl);

/* Parses schema, runs one emitter on it, and copies the output into text. */
static void EmitText(EmitFn emit, const char *schema, char *text, size_t capacity)
{
    StructDecl decl = {};
    ASSERT_EQ(1, parse_schema(schema, strlen(schema), &decl)) << schema;
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    emit(out, schema, &decl);
    ReadBack(out, text, capacity);
}
```

A fatal `ASSERT_*` inside a helper only leaves the helper, so each test zero-fills its `text` buffer: a failed setup then shows up as an empty-string mismatch, not garbage.

### 4.2 `emit_struct`

Declare it in `generate_memory.h`, after the parser functions:

```c file:memorymigration/memory/generate_memory.h
void emit_struct(FILE *out, const char *source, const StructDecl *decl);
```

Add a stub that casts its three parameters to `void` and writes nothing. The expected text uses four spaces of indentation; whatever you choose, the test defines it.

```c file:memorymigration/memory_test/test.cpp
// ... (your EmitText helper)

TEST(EmitStruct, EmitsOneFieldStruct)
{
    char text[256] = {0};
    EmitText(emit_struct, "struct Player { i32 hp }", text, sizeof(text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Player;\n\n", text);
}
```

C joins adjacent string literals into one, so the expected text can be laid out like the output.

> [!failure] Red
> The output is an empty string.

> [!success] Green
> Fake it with one `fputs` of the exact text:

```c file:memorymigration/memory/generate_memory.c
void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    (void)source;
    (void)decl;
    fputs("typedef struct {\n    int32_t hp;\n} Player;\n\n", out);
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitStruct tests)

TEST(EmitStruct, UsesTheParsedStructName)
{
    char text[256] = {0};
    EmitText(emit_struct, "struct Enemy { i32 hp }", text, sizeof(text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t hp;\n"
                 "} Enemy;\n\n", text);
}
```

> [!failure] Red
> The text ends with `} Player;`.

> [!success] Green
> Print the name from its span. The member line stays hard-coded.

```c file:memorymigration/memory/generate_memory.c
void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    fputs("typedef struct {\n", out);
    fputs("    int32_t hp;\n", out);
    /* %.*s prints exactly `length` bytes: the span is not NUL-terminated. */
    fprintf(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
```

**Why `%.*s`.** The name is `{start 7, length 5}` inside `"struct Enemy { i32 hp }"`. A plain `%s` would print until the next zero byte: `Enemy { i32 hp }`. The `.*` precision takes an extra `int` argument and prints at most that many bytes ([C99 §7.19.6.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). The argument must be an `int`, hence the cast; §6 caps schema files at 4096 bytes, so no span overflows it.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitStruct tests)

TEST(EmitStruct, EmitsEveryFieldName)
{
    char text[256] = {0};
    EmitText(emit_struct, "struct Player { i32 ammo i32 hp }", text, sizeof(text));
    EXPECT_STREQ("typedef struct {\n"
                 "    int32_t ammo;\n"
                 "    int32_t hp;\n"
                 "} Player;\n\n", text);
}
```

> [!failure] Red
> Only one member line, `hp`.

> [!success] Green
> Loop over the fields; the type is still hard-coded. Rerun `EmitStruct.*`.

```c file:memorymigration/memory/generate_memory.c
void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    fputs("typedef struct {\n", out);
    /* Declaration order is layout order: the compiler places members in this sequence. */
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        fprintf(out, "    int32_t %.*s;\n",
                (int)field->name.length, source + field->name.start);
    }
    // ... (keep the closing fprintf)
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitStruct tests)

TEST(EmitStruct, MapsU32ToUint32)
{
    char text[256] = {0};
    EmitText(emit_struct, "struct Player { u32 score }", text, sizeof(text));
    EXPECT_STREQ("typedef struct {\n"
                 "    uint32_t score;\n"
                 "} Player;\n\n", text);
}
```

> [!failure] Red
> The member line says `int32_t score;`.

> [!success] Green
> Add a table indexed by `SchemaType` above `emit_struct` and print from it. Rerun `EmitStruct.*`.

```c file:memorymigration/memory/generate_memory.c
/* Indexed by SchemaType; the designators keep each row next to its enum value. */
static const struct {
    const char *c_type;
} schema_types[] = {
    [SCHEMA_I32] = { .c_type = "int32_t" },
    [SCHEMA_U32] = { .c_type = "uint32_t" },
};

void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    fputs("typedef struct {\n", out);
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        fprintf(out, "    %s %.*s;\n", schema_types[field->type].c_type,
                (int)field->name.length, source + field->name.start);
    }
    // ... (keep the closing fprintf)
}
```

`schema_types` is data, not a function, so it stays `static`. `[SCHEMA_U32] = …` is a C99 designated initializer ([§6.7.8](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)): it puts the row at that index even if someone reorders the lines. §5 adds a second column, so every fact about `u32` lives in one row.

### 4.3 `emit_memory_header`

Declare it next to `emit_struct`, add a stub that writes nothing, and test the whole file for one schema:

```c file:memorymigration/memory/generate_memory.h
void emit_memory_header(FILE *out, const char *source, const StructDecl *decl);
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitStruct tests)

TEST(EmitMemoryHeader, WrapsPlayerInAGuardedHeader)
{
    char text[512] = {0};
    EmitText(emit_memory_header, "struct Player { i32 hp }", text, sizeof(text));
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
                 "#endif\n", text);
}
```

> [!failure] Red
> An empty string.

> [!success] Green
> Fake the wrapper, but reuse `emit_struct` for the part it already does:

```c file:memorymigration/memory/generate_memory.c
void emit_memory_header(FILE *out, const char *source, const StructDecl *decl)
{
    fputs("#ifndef GENERATED_MEMORY_H\n#define GENERATED_MEMORY_H\n\n"
          "#include <stdint.h>\n\n", out);
    emit_struct(out, source, decl);
    fputs("typedef struct {\n    Player region_Player;\n} EngineMemory;\n\n#endif\n", out);
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitMemoryHeader test)

TEST(EmitMemoryHeader, NamesTheRegionAfterTheStruct)
{
    char text[512] = {0};
    EmitText(emit_memory_header, "struct Enemy { i32 hp }", text, sizeof(text));
    EXPECT_NE(nullptr, strstr(text, "    Enemy region_Enemy;\n"));
}
```

> [!failure] Red
> `strstr` returns `nullptr`: the region line still says `Player`.

> [!success] Green
> Print the region line from the name span. Rerun `EmitMemoryHeader.*`.

```c file:memorymigration/memory/generate_memory.c
void emit_memory_header(FILE *out, const char *source, const StructDecl *decl)
{
    const int length = (int)decl->name.length;
    const char *name = source + decl->name.start;
    fputs("#ifndef GENERATED_MEMORY_H\n#define GENERATED_MEMORY_H\n\n"
          "#include <stdint.h>\n\n", out);
    emit_struct(out, source, decl);
    fputs("typedef struct {\n", out);
    /* §5's REGION rows refer to this member, so both emitters must spell it region_<Struct>. */
    fprintf(out, "    %.*s region_%.*s;\n", length, name, length, name);
    fputs("} EngineMemory;\n\n#endif\n", out);
}
```

Each `%.*s` consumes **two** arguments, a length and a pointer, which is why `length, name` appears twice. `EngineMemory` is the whole block in this lesson: one member per region. §7 explains why its offsets are only valid until you add the Step 02 index.

**What §4 proved.** The fixture text is right for these one-struct schemas with `i32` and `u32` fields. The parser doesn't check all C reserved names or duplicate member names, so use distinct field names and non-reserved C identifiers in these exercises. The text tests don't prove even the fixtures compile; Step 06 §3.6 compiles them.

## 5. Emit the tables and shared API

Generate expressions such as `offsetof(Player, hp)` rather than calculating padding in the generator. The compiler that builds each DLL then measures the layout it actually uses; [`offsetof` returns the member's byte offset](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.17). This is why you can reorder the fixture and see the metadata follow the declaration.

This field table is the other required output of the DSL. `memory.h` lets engine code use fields normally; `memory_layout.inc` lets the host inspect the layout using data rather than C member names baked into the host. That's **generated reflection metadata**: the compiler checks and measures the declared fields, and the DLL exposes a table you can inspect at runtime. It is not built-in C reflection and describes only the types in your schema.

### Task 1: Emit the field table and the region table

Declare `emit_layout_tables` next to the other emitters and add a stub that writes nothing:

```c file:memorymigration/memory/generate_memory.h
void emit_layout_tables(FILE *out, const char *source, const StructDecl *decl);
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing emitter tests)

TEST(EmitLayoutTables, EmitsOneRowPerField)
{
    char text[512] = {0};
    EmitText(emit_layout_tables, "struct Player { i32 hp }", text, sizeof(text));
    EXPECT_STREQ("static const FieldLayout fields_Player[] = {\n"
                 "    FIELD(STORAGE_I32, Player, hp, int32_t),\n"
                 "};\n"
                 "\n"
                 "static const RegionLayout regions[] = {\n"
                 "    REGION(\"Player\", region_Player, Player, fields_Player),\n"
                 "};\n"
                 "\n", text);
}
```

> [!failure] Red
> An empty string.

> [!success] Green
> Fake it: one `fputs` of the expected text. (Write it out; `\"` inside the C string becomes `"` in the output.)

Break the fake with a different name, two fields, and a second type:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing EmitLayoutTables test)

TEST(EmitLayoutTables, UsesNamesAndStorageKindsFromTheDecl)
{
    char text[512] = {0};
    EmitText(emit_layout_tables, "struct Enemy { i32 ammo u32 hp }", text, sizeof(text));
    EXPECT_STREQ("static const FieldLayout fields_Enemy[] = {\n"
                 "    FIELD(STORAGE_I32, Enemy, ammo, int32_t),\n"
                 "    FIELD(STORAGE_U32, Enemy, hp, uint32_t),\n"
                 "};\n"
                 "\n"
                 "static const RegionLayout regions[] = {\n"
                 "    REGION(\"Enemy\", region_Enemy, Enemy, fields_Enemy),\n"
                 "};\n"
                 "\n", text);
}
```

> [!failure] Red
> The fake prints `Player` and one `hp` row.

> [!success] Green
> Add a `storage_kind` column to `schema_types`, then replace the fake. Rerun every `Emit*` suite.

This green step is larger than most because every piece is a pattern you already drove out in §4: a loop over fields, `%.*s` for spans, a table lookup. If it fails, compare the field table first.

```c file:memorymigration/memory/generate_memory.c
static const struct {
    const char *c_type;
    const char *storage_kind;
} schema_types[] = {
    [SCHEMA_I32] = { .c_type = "int32_t", .storage_kind = "STORAGE_I32" },
    [SCHEMA_U32] = { .c_type = "uint32_t", .storage_kind = "STORAGE_U32" },
};

// ... (your existing emitters)

void emit_layout_tables(FILE *out, const char *source, const StructDecl *decl)
{
    const int length = (int)decl->name.length;
    const char *name = source + decl->name.start;

    fprintf(out, "static const FieldLayout fields_%.*s[] = {\n", length, name);
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        /* One row per field, in declaration order, from the same type row as memory.h. */
        fprintf(out, "    FIELD(%s, %.*s, %.*s, %s),\n",
                schema_types[field->type].storage_kind,
                length, name,
                (int)field->name.length, source + field->name.start,
                schema_types[field->type].c_type);
    }
    fputs("};\n\n", out);

    fputs("static const RegionLayout regions[] = {\n", out);
    /* region_<Struct> must match the EngineMemory member from emit_memory_header. */
    fprintf(out, "    REGION(\"%.*s\", region_%.*s, %.*s, fields_%.*s),\n",
            length, name, length, name, length, name, length, name);
    fputs("};\n\n", out);
}
```

**What each row becomes.** `FIELD(STORAGE_I32, Player, hp, int32_t)` is a macro from the template you'll add in Task 2. It expands to a row with `.name = "hp"`, `.kind = STORAGE_I32`, `.offset = offsetof(Player, hp)`, `.size = sizeof(int32_t)`, and `.alignment = _Alignof(int32_t)`. `_Alignof` is C11, not C99; this MSVC build compiles with `/std:c11`. A C99 compiler would need a substitute such as `offsetof(struct { char c; int32_t x; }, x)`. `offsetof(Player, hp)` is relative to the start of `Player`; `offsetof(EngineMemory, region_Player)` in `REGION` is relative to the start of the block. **The generator prints expressions; the compiler supplies the actual numbers.**

### Task 2: Assemble a complete `memory_layout.inc`

The rest of `memory_layout.inc` is fixed text: macros before the tables and the layout functions after them. Fixed text has no logic to test-drive here. Step 06 compiles it, and test-drives the functions it calls.

Create `memorymigration/memory/templates/` and the two files below. They're generator inputs, not Visual Studio source items. The prefix defines the `FIELD` and `REGION` macros the generated rows use. `offsetof` measures a member relative to its enclosing type ([C99 §7.17](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), and `COUNT` divides an array's byte size by one element's, so use it only on arrays, never pointers. `_Alignof` is C11; generated files are compiled with `/std:c11`.

```c file:memorymigration/memory/templates/memory_layout_prefix.inc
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

The suffix gives every generated layout the three exports the host calls. Each is a thin wrapper: the real work, copying the private tables into a host arena, is `snapshot_size` and `snapshot_layout` from `layout_snapshot.h`, which you build and test in [Step 06 §3](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL). `block` and `block_size` are ignored for now; Step 06 first refuses them, then uses them.

```c file:memorymigration/memory/templates/memory_layout_suffix.inc
#include "layout_snapshot.h"

#ifndef ENGINE_LAYOUT_EXPORT
#define ENGINE_LAYOUT_EXPORT __declspec(dllexport)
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

Keep `memorymigration/memory/engine_api.h` from [Step 01a](01a-copy-plan-tutorial.md) as the authoritative ABI header. The generator copies it unchanged into each fixture output directory. [Step 03](03-arena-tutorial.md) already put `arena.h` next to it. Only the `Arena` **type** crosses this ABI; each DLL compiles its own copy of the arena and snapshot code (Step 06 §4).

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

The generator only copies the suffix text, so §6 works before `layout_snapshot.h` exists. Nothing compiles a generated `memory_layout.inc` until Step 06.

End each template with a newline. **Do not copy either sample table** into the templates: `emit_layout_tables` writes those. The ABI header is shared unchanged: editing a `.mem` field must not change the host-side types.

## 6. Wire the steps together

Two more functions do real work with files: `read_schema` and `copy_template`. Both get unit tests. The tests create their own small input files in the working directory, so no fixture path depends on where Test Explorer runs. After that, `generate_memory_file` only calls tested pieces, and a command-line run checks the result end to end.

Add a helper to `test.cpp` for writing those input files:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing emitter tests)

static void WriteTestFile(const char *path, const char *bytes)
{
    FILE *file = fopen(path, "wb");
    ASSERT_NE(nullptr, file);
    fputs(bytes, file);
    fclose(file);
}
```

### 6.1 `read_schema`

![read_schema with capacity 5: a 4-byte file gives n = 4, less than capacity, so it fit; a 6-byte file fills all 5 bytes, so it may be larger and is rejected.](diagrams/read-schema.svg)

**Predict:** if the buffer held exactly 4096 bytes, how would you tell a 4096-byte file from a 5000-byte one? (The diagram's bottom row is the answer: you can't, unless you ask for one byte more than you'll accept.)

```c file:memorymigration/memory/generate_memory.h
/* Reads the whole file into buffer. Fails if it is missing or has capacity bytes or more. */
int read_schema(const char *path, char *buffer, size_t capacity, size_t *length);
```

Stub returns `0`.

```c file:memorymigration/memory_test/test.cpp
// ... (your WriteTestFile helper)

TEST(ReadSchema, ReportsTheFileLength)
{
    WriteTestFile("read_schema_test.mem", "struct A { i32 x }");
    char buffer[64];
    size_t length = 0;
    EXPECT_EQ(1, read_schema("read_schema_test.mem", buffer, sizeof(buffer), &length));
    EXPECT_EQ(18u, length);
    remove("read_schema_test.mem");
}
```

> [!failure] Red
> Expected `1`, actual `0`; `length` stays `0`.

> [!success] Green
> Fake it: set `*length = 18;` and `return 1;` (cast the other parameters to `void`).

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ReadSchema tests)

TEST(ReadSchema, RejectsAMissingFile)
{
    char buffer[64];
    size_t length = 0;
    EXPECT_EQ(0, read_schema("no_such_file.mem", buffer, sizeof(buffer), &length));
}
```

> [!failure] Red
> Expected `0`, actual `1`.

> [!success] Green
> Open the file for real; keep the fake length.

```c file:memorymigration/memory/generate_memory.c
int read_schema(const char *path, char *buffer, size_t capacity, size_t *length)
{
    (void)buffer;
    (void)capacity;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    fclose(file);
    *length = 18;
    return 1;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ReadSchema tests)

TEST(ReadSchema, CopiesTheFileBytes)
{
    WriteTestFile("read_schema_test.mem", "abc");
    char buffer[64];
    size_t length = 0;
    ASSERT_EQ(1, read_schema("read_schema_test.mem", buffer, sizeof(buffer), &length));
    ASSERT_EQ(3u, length);
    EXPECT_EQ(0, memcmp("abc", buffer, 3));
    remove("read_schema_test.mem");
}
```

> [!failure] Red
> `length` is `18`, not `3`.

> [!success] Green
> Read the bytes. `fread` returns how many bytes it actually read ([`fread` reference](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/fread)).

```c file:memorymigration/memory/generate_memory.c
int read_schema(const char *path, char *buffer, size_t capacity, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    size_t n = fread(buffer, 1, capacity, file);
    fclose(file);
    *length = n;
    return 1;
}
```

Now the bottom row of the diagram:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ReadSchema tests)

TEST(ReadSchema, RejectsAFileThatFillsTheBuffer)
{
    WriteTestFile("read_schema_test.mem", "abcdef");
    char buffer[5];
    size_t length = 0;
    EXPECT_EQ(0, read_schema("read_schema_test.mem", buffer, sizeof(buffer), &length));
    remove("read_schema_test.mem");
}

TEST(ReadSchema, AcceptsAFileOneByteSmallerThanTheBuffer)
{
    WriteTestFile("read_schema_test.mem", "abcd");
    char buffer[5];
    size_t length = 0;
    ASSERT_EQ(1, read_schema("read_schema_test.mem", buffer, sizeof(buffer), &length));
    EXPECT_EQ(4u, length);
    remove("read_schema_test.mem");
}
```

> [!failure] Red
> `RejectsAFileThatFillsTheBuffer` expected `0`, actual `1`. `AcceptsAFileOneByteSmallerThanTheBuffer` already passes.

> [!success] Green
> Accept only a short read, and check the stream for errors. Rerun `ReadSchema.*`.

```c file:memorymigration/memory/generate_memory.c
int read_schema(const char *path, char *buffer, size_t capacity, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    size_t n = fread(buffer, 1, capacity, file);
    /* n == capacity means the buffer filled up: more bytes may follow. */
    int ok = !ferror(file) && n < capacity;
    if (fclose(file) != 0) {
        ok = 0;
    }
    if (ok) {
        *length = n;
    }
    return ok;
}
```

Mutation check: change `n < capacity` to `n < capacity - 1`; `AcceptsAFileOneByteSmallerThanTheBuffer` fails. Restore it. The `ferror` and `fclose` checks aren't driven by a test, because forcing a read error needs a failing disk. They're there because `fread` returns a short count both at end of file and on error, and only `ferror` tells the two apart.

### 6.2 `copy_template`

![copy_template on a 3000-byte file with a 1024-byte buffer: reads of 1024, 1024 and 952 bytes, each written immediately; the fourth fread returns 0.](diagrams/copy-template.svg)

```c file:memorymigration/memory/generate_memory.h
/* Appends the bytes of the file at path to out. */
int copy_template(FILE *out, const char *path);
```

Stub returns `0`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ReadSchema tests)

TEST(CopyTemplate, CopiesASmallFile)
{
    WriteTestFile("template_test.txt", "abc\n");
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    int ok = copy_template(out, "template_test.txt");
    char text[64] = {0};
    ReadBack(out, text, sizeof(text));
    EXPECT_EQ(1, ok);
    EXPECT_STREQ("abc\n", text);
    remove("template_test.txt");
}
```

> [!failure] Red
> `ok` is `0` and the text is empty.

> [!success] Green
> Fake it: `fputs("abc\n", out); return 1;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyTemplate tests)

TEST(CopyTemplate, RejectsAMissingFile)
{
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    int ok = copy_template(out, "no_such_template.txt");
    char text[64] = {0};
    ReadBack(out, text, sizeof(text));
    EXPECT_EQ(0, ok);
    EXPECT_STREQ("", text);
}
```

> [!failure] Red
> `ok` is `1`, and `abc` was written.

> [!success] Green
> Open the input first; keep the fake write after it.

```c file:memorymigration/memory/generate_memory.c
int copy_template(FILE *out, const char *path)
{
    FILE *in = fopen(path, "rb");
    if (in == NULL) {
        perror(path);
        return 0;
    }
    fputs("abc\n", out);
    fclose(in);
    return 1;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyTemplate tests)

TEST(CopyTemplate, CopiesTheFilesOwnBytes)
{
    WriteTestFile("template_test.txt", "xyz");
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    int ok = copy_template(out, "template_test.txt");
    char text[64] = {0};
    ReadBack(out, text, sizeof(text));
    EXPECT_EQ(1, ok);
    EXPECT_STREQ("xyz", text);
    remove("template_test.txt");
}
```

> [!failure] Red
> The text is `abc\n`.

> [!success] Green
> Replace the fake `fputs` with one buffer-sized read and write:

```c file:memorymigration/memory/generate_memory.c
    unsigned char buffer[1024];
    size_t n = fread(buffer, 1, sizeof(buffer), in);
    fwrite(buffer, 1, n, out);
```

One read only copies the first 1024 bytes. The diagram's file is bigger:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyTemplate tests)

TEST(CopyTemplate, CopiesAFileLargerThanItsBuffer)
{
    /* 3000 bytes needs three 1024-byte reads; a varying pattern catches reordered chunks. */
    static char big[3001];
    for (int i = 0; i < 3000; ++i) {
        big[i] = (char)('a' + i % 26);
    }
    WriteTestFile("template_test.txt", big);
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    int ok = copy_template(out, "template_test.txt");
    static char text[4096];
    ReadBack(out, text, sizeof(text));
    EXPECT_EQ(1, ok);
    EXPECT_EQ(3000u, strlen(text));
    EXPECT_EQ(0, memcmp(big, text, 3000));
    remove("template_test.txt");
}
```

> [!failure] Red
> `strlen(text)` is `1024`.

> [!success] Green
> Turn the single read into a loop, and check for write and read errors. Rerun `CopyTemplate.*`.

```c file:memorymigration/memory/generate_memory.c
int copy_template(FILE *out, const char *path)
{
    FILE *in = fopen(path, "rb");
    if (in == NULL) {
        perror(path);
        return 0;
    }
    unsigned char buffer[1024];
    size_t n;
    int ok = 1;
    /* fread returns how many bytes it got; the last pass copies the short remainder. */
    while ((n = fread(buffer, 1, sizeof(buffer), in)) != 0) {
        if (fwrite(buffer, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    /* fread returns 0 both at end of file and on error; ferror tells them apart. */
    if (ferror(in)) {
        ok = 0;
    }
    if (fclose(in) != 0) {
        ok = 0;
    }
    return ok;
}
```

As with `read_schema`, the error branches aren't test-driven: you can't make a scratch file fail on demand. They keep a failed write from being reported as success.

### 6.3 `generate_memory_file`: write the acceptance checks first

`generate_memory_file` reads a schema, parses it, and writes three files. The command line checks that the host, parser, emitters, and filesystem work together. After building the stub below, run the four commands from `memorymigration\memory_test` in the x64 Native Tools Command Prompt. After each command, type `echo %ERRORLEVEL%` on its own line to see its exit status.

| Command | Expected exit status | Expected result |
| --- | --- | --- |
| `build\devenv.exe --generate schemas\player-v1.mem build\v1` | `0` | `build\v1` contains `memory.h`, `engine_api.h`, `memory_layout.inc` |
| `build\devenv.exe --generate schemas\player-v2.mem build\v2` | `0` | same three files in `build\v2` |
| `build\devenv.exe --generate schemas\missing.mem build\v1` | `1` | prints `could not read schema (limit: 4096 bytes)` |
| `build\devenv.exe --generate schemas\player-invalid.mem build\invalid` | `1` | prints `invalid .mem schema`; `build\invalid` stays empty |

Create `schemas\player-invalid.mem` by copying V1 and changing `i32` to `i23`. Create the output directories once (skip any that exist):

```cmd
mkdir build
mkdir build\v1
mkdir build\v2
mkdir build\invalid
```

Declare the entry point in `generate_memory.h` and add a stub that returns `0`:

```c file:memorymigration/memory/generate_memory.h
/* Returns 1 on success. The caller creates output_dir first. */
int generate_memory_file(const char *schema_path, const char *output_dir);
```

Wire it into the existing development host, `devenv.c` at the repository root. Add `<string.h>` and the public header to its includes. In the existing `main`, accept `argc` and `argv` and put the `--generate` branch **before** `load_env()`. That early return lets you exercise the host-to-library call without running the checkout's prototype build and loading code. Later, the normal host build path can call the same function before compiling a candidate DLL; the migration planner never calls it.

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
        /* The library returns 1/0; the host turns that into a process exit status. */
        return generate_memory_file(argv[2], argv[3]) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    load_env();
    // ... (keep the rest of the existing main)
```

Build from `memorymigration\memory_test`. The first two lines compile the codegen sources into a small static library; the third links it into the host. Rerun these three lines after every change.

```cmd
cl /nologo /W4 /TC /std:c11 /c /Fobuild\ ..\memory\lexer.c ..\memory\generate_memory.c
lib /nologo /OUT:build\codegen.lib build\lexer.obj build\generate_memory.obj
cl /nologo /TC /std:c11 /Fobuild\ /Fe:build\devenv.exe ..\..\devenv.c /link build\codegen.lib
```

> [!failure] Red
> Every acceptance command exits `1` and prints nothing.

> [!success] Green
> Replace the stub. Rebuild and rerun all four commands; expect the table.

```c file:memorymigration/memory/generate_memory.c
#define SCHEMA_MAX_BYTES 4096

/* Writes the path into the caller's buffer, then opens it; NULL (with a message) on failure. */
static FILE *open_output(char *path, size_t capacity, const char *dir, const char *name)
{
    int written = snprintf(path, capacity, "%s/%s", dir, name);
    /* snprintf returns the length it wanted, excluding the zero byte. */
    if (written < 0 || (size_t)written >= capacity) {
        fprintf(stderr, "output path too long: %s/%s\n", dir, name);
        return NULL;
    }
    FILE *out = fopen(path, "wb");
    if (out == NULL) {
        perror(path);
    }
    return out;
}

static int finish_output(FILE *out, int ok, const char *path)
{
    /* Buffered bytes are written during fclose, so a full disk can fail here. */
    if (fclose(out) != 0) {
        ok = 0;
    }
    if (!ok) {
        fprintf(stderr, "could not finish %s\n", path);
    }
    return ok;
}

/* Template paths are relative to memory_test, the directory the commands run from. */
static int write_layout_file(FILE *out, const char *source, const StructDecl *decl)
{
    if (!copy_template(out, "../memory/templates/memory_layout_prefix.inc")) {
        return 0;
    }
    emit_layout_tables(out, source, decl);
    if (!copy_template(out, "../memory/templates/memory_layout_suffix.inc")) {
        return 0;
    }
    return !ferror(out);
}

int generate_memory_file(const char *schema_path, const char *output_dir)
{
    /* The source must outlive emission: every Token is a span into it. */
    char source[SCHEMA_MAX_BYTES + 1];
    size_t length = 0;
    StructDecl decl;
    if (!read_schema(schema_path, source, sizeof(source), &length)) {
        fputs("could not read schema (limit: 4096 bytes)\n", stderr);
        return 0;
    }
    /* Validate before opening any output, so a bad schema writes no files. */
    if (!parse_schema(source, length, &decl)) {
        fputs("invalid .mem schema\n", stderr);
        return 0;
    }

    char path[1024];
    FILE *out = open_output(path, sizeof(path), output_dir, "memory.h");
    if (out == NULL) {
        return 0;
    }
    emit_memory_header(out, source, &decl);
    if (!finish_output(out, !ferror(out), path)) {
        return 0;
    }

    out = open_output(path, sizeof(path), output_dir, "engine_api.h");
    if (out == NULL) {
        return 0;
    }
    if (!finish_output(out, copy_template(out, "../memory/engine_api.h"), path)) {
        return 0;
    }

    out = open_output(path, sizeof(path), output_dir, "memory_layout.inc");
    if (out == NULL) {
        return 0;
    }
    if (!finish_output(out, write_layout_file(out, source, &decl), path)) {
        return 0;
    }
    return 1;
}
```

`open_output`, `finish_output`, and `write_layout_file` stay `static`. They only sequence calls to `fopen`, `fclose`, and functions you already tested; the acceptance commands run all three. If one ever grows a decision of its own, move it to the header and give it tests like the others.

Open `build\v2\memory_layout.inc`. Expect the macros first, then `fields_Player` with `ammo` before `hp`, then `regions`, then `engine_get_layout_size` and `engine_get_layout`. If a template can't open, `perror` prints which one; check that you ran from `memorymigration\memory_test`. Everything under `memory_test\build\` is disposable.

**What §6 doesn't guarantee.** If the second or third file fails, the first one is already on disk. After any failed run, don't compile what's in the output directory; regenerate it. Writing to temporary names and renaming at the end would fix that; add it with its own acceptance case when it matters.

## 7. What the generator proved

When the four acceptance commands meet their expected results, you've proved that the host can turn a `.mem` schema into `engine_api.h`, `memory.h`, and `memory_layout.inc`, and reject malformed input before emission. You haven't yet proved that the output compiles and means what you intended: [Step 06 §3.6](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL) compiles both fixtures into the test executable and drives the Step 01a planner with them.

**Predict, then verify.** Step 04 distinguished an invalid byte from a word the grammar doesn't accept. Does `i23` fail during scanning or parsing? You already ran the `player-invalid.mem` acceptance case in §6.3: it printed `invalid .mem schema`, which `generate_memory_file` prints when `parse_schema` fails, not when the lexer does. `i23` is a valid identifier token; only the parser knows it isn't a type.

`hp` keeps its name and storage kind but moves from offset `0` to `4`. This checkpoint uses the generated `EngineMemory` aggregate as its whole block, so `REGION` can measure placement with `offsetof`. When you wire it into the [byte-zero `Memory` index](02-memory-index-tutorial.md), keep the generated **field** tables but take each **region's block offset** from that DLL's index. An offset measured in the aggregate does not describe a region placed after the index.

Next for the scalar fixtures: [06 · One-shot DLL migration](06-dll-migration-tutorial.md). It teaches the arena to measure, builds the snapshot code the suffix calls, compiles this lesson's output, and then moves `hp` between two real DLLs. To grow the language instead, continue with [05c · Parse an arena-backed `.mem` document](05c-schema-document-tutorial.md). That exercise emits C types without changing the migration ABI.
