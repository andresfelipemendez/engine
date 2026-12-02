# 05 · Build a tiny memory-schema generator in C

> [!info] What you'll accomplish
> 🔍 **Parse** a `.mem` schema by test-driving each parser function on its own: `parser_init`, `take`, `spelling_is`, `parse_field`, `parse_struct`, `parse_schema`.
>
> 🧠 **Explain** why each one works: which token it looks at, what it consumes, and where it leaves the cursor. Every function has a diagram.
>
> 🛠️ **Generate** C declarations and layout metadata the compiler can measure.
>
> 📚 **Extend** the parser to handle multiple structs, earlier-defined types, pointers, and fixed arrays.

Finish [03 · Arena allocation](03-arena-tutorial.md) and [04 · Lexer](04-lexer-tutorial.md). Use the x64 Native Tools Command Prompt for MSVC builds and the same Google Test solution for checkpoints. The build-tool source and templates live in `memorymigration/memory/` beside the existing lexer. The inputs for these tests, wrappers, and generated outputs live under `memorymigration/memory_test/`. Reuse `memorymigration/memorymigration.slnx`; the generator is a command-line build of the same source, not a new Visual Studio project.

**Pick your checkpoint.** If your `parse_struct` already handles multiple fields with `SCHEMA_MAX_FIELDS`, start at [the capacity check in §3.7](#Grow%20the%20field%20array%20at%20the%20capacity%20check). When the arena-backed version is green, [§3.9](#3.9%20Parse%20multiple%20structs%20in%20one%20string) adds `SchemaDocument.KeepsTwoDefinitionsInOrder`. §§3.10–3.11 add earlier-defined types, pointers, and arrays before you emit C in §4. The layout generator in §§5–6 still targets the scalar DLL fixtures.

**Where this fits in migration.** Step 04 can find `hp` in source text, and Step 01a can move `hp` using hand-written field rows. This build tool connects them: read a tiny `.mem` schema and emit both the declarations and the metadata expressions from it, so a reorder can't leave a separate table out of date. The C compiler measures the layout; the generator doesn't guess offsets, and the runtime host doesn't read `.mem`. Step 06 takes the generated field rows and combines them with each DLL's live placement.

![The same generator processes two schemas. The compiler measures hp at field offset 0 in V1 and 4 in V2, giving each DLL its own table.](diagrams/codegen-pipeline.svg)

Predict which stage first knows that `hp` moved by four **memory** bytes. Compare the two field rows in `GeneratedLayout.FileFixturesDriveTheSamePlanner`, which [Step 06 §3.6](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL) compiles from this lesson's output; the lexer and parser do not compute either offset.

> [!tip] If you transcribed an earlier version of this lesson
> If you want to replay the starter parser checkpoints, copy your current `generate_memory.c` outside the project for comparison before following the reset in §3.1. If those checkpoints already pass, keep your implementation and resume at the capacity check above.

**How the checkpoints work.** Test each starter parser function directly. Start with a compiling stub so the first failure is an *assertion*, not a compile error or a crash. Make the smallest change that passes, then add a case that breaks the shortcut.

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

Start with exactly one definition per file. In §3.7, arena allocation replaces the fixed field cap; then §3.9 changes the file rule to `struct_definition+ EOF`. Leave defaults and numeric field IDs out of the grammar too. The engine initializes its defaults. The host matches names within each struct, so for now renaming a field means removing the old field and adding a new one.

## 2. Teach the lexer just three new tokens

The parser in §3 needs to see `struct`, `{`, and `}` as their own token kinds. Prove that the lexer doesn't produce them yet before changing it. Later, the parser will also reuse the existing `*`, `[`, `]`, and decimal tokens; those don't need new lexer rules.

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

## 3. Parse a schema in generate_memory.c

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

Keep this temporary guard until the growth checkpoint below. Without it, a test for field 33 would write past the end of `fields[]` instead of failing at an assertion.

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

**What about lexer errors?** For `struct Player { i32 hp @ }`, the lexer returns `TOK_ERROR` for `@`. `TOK_ERROR` never matches a kind `take` expects or a type spelling, so the parser rejects it with no special case. If MSVC reports `C4715` for `lexer_next`, check that its `default` **returns** `token(lex, TOK_ERROR, start)` rather than just calling it.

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

#### Grow the field array at the capacity check

`if (out->field_count == SCHEMA_MAX_FIELDS)` prevented an out-of-bounds write, but it rejects a valid 33rd field. Don't remove the guard and keep writing into `fields[32]`. Replace the fixed array with an arena-backed array, and make **that same full-array check** grow it before the next write. The fields stay contiguous and in declaration order, so the tests and emitters can still use `fields[i]`.

In `memorymigration/memory_test/test.cpp`, add the test below after `ParseStruct.RejectsAnEmptyStruct`. If your checkout has `ParseGeneratedFields` and tests for the old fixed limit, replace them with this case. The known 33 short declarations fit in `text`; keep that array alive while checking the name spans. `ParseStructText` may be named `ParsesStructText` in your copy.

```c file:memorymigration/memory_test/test.cpp
// ... (keep the earlier ParseStruct tests)
TEST(ParseStruct, GrowsPastThePreviousFieldLimit)
{
    char text[512];
    int used = snprintf(text, sizeof(text), "struct Big {");
    for (int i = 0; i < 33; ++i) {
        used += snprintf(text + used, sizeof(text) - used, " i32 f%d", i);
    }
    used += snprintf(text + used, sizeof(text) - used, " }");

    StructDecl decl = {};
    ASSERT_TRUE(ParseStructText(text, &decl));
    ASSERT_EQ(33u, decl.field_count);
    EXPECT_TRUE(spelling_is(text, decl.fields[0].name, "f0"));
    EXPECT_TRUE(spelling_is(text, decl.fields[32].name, "f32"));
}
```

> [!failure] Red
> Run `ParseStruct.GrowsPastThePreviousFieldLimit`. The parse assertion fails safely: the guard rejects the next write when `field_count` reaches 32.

> [!success] Green
> Replace the fixed field array and the guard together. Rerun the growth test and earlier parser tests. The count should be 33, with `f0` and `f32` still at the ends.

1. In `memorymigration/memory/generate_memory.h`, include `<stdbool.h>` and `arena.h` with the other includes. Remove `SCHEMA_MAX_FIELDS` and replace the `fields` member of `StructDecl` with `FieldDecl *fields;`. Change the existing parser signatures in the header and source to `bool parse_struct(Parser *p, Arena *arena, StructDecl *out)` and `bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)`. If `parse_schema` is still a stub, cast its new argument to `void`; if you've already wired it, pass `arena` to `parse_struct`.
2. In `generate_memory.c`, include `<stdint.h>` for `SIZE_MAX` and keep `<string.h>` for `memcpy`. Replace `parse_struct` with the version below. Use **ISO C11** for the `memory` project on MSVC: `_Alignof` is C11. On a C99 toolchain use its alignment primitive, for example `__alignof__(FieldDecl)` on GCC.
3. In `test.cpp`, add `Arena *arena` to `ParseStructText` before the `StructDecl *` output, and pass it to `parse_struct`. Each direct parser test, including the 33-field test, declares `unsigned char bytes[8192]; Arena arena;`, then calls `arena_init(&arena, bytes, sizeof(bytes));` before parsing. Pass `&arena` just before `&decl` in calls to `ParseStructText`, `parse_struct`, and `parse_schema`. The direct `parse_field` tests need no edits. Keep the backing bytes in the test, not inside `ParseStructText`, so `decl.fields` remains readable after the helper returns.

```c file:memorymigration/memory/generate_memory.c
bool parse_struct(Parser *p, Arena *arena, StructDecl *out)
{
    if (!take(p, TOK_KW_STRUCT, NULL) ||
        !take(p, TOK_IDENTIFIER, &out->name) ||
        !take(p, TOK_LBRACE, NULL)) {
        return false;
    }
    out->field_count = 0;
    out->fields = NULL;
    size_t field_capacity = 0;
    const size_t max_fields_in_size_t = SIZE_MAX / sizeof(FieldDecl);

    while (p->current.kind != TOK_RBRACE) {
        /* This is where the fixed SCHEMA_MAX_FIELDS guard used to return. */
        if (out->field_count == field_capacity) {
            size_t next_capacity = 4; /* Initial reservation, not a field limit. */
            if (field_capacity != 0) {
                if (field_capacity > max_fields_in_size_t / 2) {
                    return false;
                }
                next_capacity = field_capacity * 2;
            }
            if (next_capacity > max_fields_in_size_t) {
                return false;
            }
            const size_t bytes = next_capacity * sizeof(FieldDecl);
            FieldDecl *grown = arena_alloc(arena, bytes, _Alignof(FieldDecl));
            if (grown == NULL) {
                return false;
            }
            /* Bump allocation leaves the previous array in place while we copy it. */
            if (out->field_count != 0) {
                memcpy(grown, out->fields, out->field_count * sizeof(FieldDecl));
            }
            out->fields = grown;
            field_capacity = next_capacity;
        }
        if (!parse_field(p, &out->fields[out->field_count])) {
            return false;
        }
        ++out->field_count;
    }
    if (out->field_count == 0) {
        return false;
    }
    return take(p, TOK_RBRACE, NULL);
}
```

Capacity is a count of slots; the allocator takes bytes. Four slots fit four fields exactly; the fifth needs an eight-slot allocation. At 33 fields this version has reserved arrays of 4, 8, 16, 32, and 64 slots, which remain in the linear arena until reset. Don't retain a pointer into an earlier array while the parser is growing it. The byte budget is now the caller's choice, not a grammar limit. On a direct `parse_struct` failure, discard the partial result and reset the arena mark; §3.9 makes the document parser do that for its callers.

If you've already reached the generator in §6, thread an arena into those calls too; the updated §6.3 shows both backing buffers and their lifetimes.

### 3.8 Back outside: finish `parse_schema`

![parse_schema: in valid text, current is EOF after parse_struct, so it returns 1. With an extra closing brace, parse_struct still succeeds but current is the extra brace, so it returns 0.](diagrams/parse-schema.svg)

Remove `DISABLED_` from `RejectsAnUnknownType`.

> [!failure] Red
> Run `ParseSchema.*`: the fake still returns `1`.

> [!success] Green
> Replace the fake with the pieces you built. Rerun everything.

```c file:memorymigration/memory/generate_memory.c
bool parse_schema(const char *source, size_t length, Arena *arena, StructDecl *out)
{
    Parser p;
    parser_init(&p, source, length);
    return parse_struct(&p, arena, out);
}
```

One rule of the grammar is still missing, the `EOF` in `file = struct_definition EOF`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ParseSchema tests)

TEST(ParseSchema, RejectsTextAfterTheStruct)
{
    const char text[] = "struct Player { i32 hp } }";
    unsigned char bytes[1024];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    StructDecl decl = {};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, &arena, &decl));
}
```

> [!failure] Red
> Expected `0`, actual `1`: the text *starts* with a valid struct, a **valid prefix**.

> [!success] Green
> Require EOF after the struct. Rerun every suite.

```c file:memorymigration/memory/generate_memory.c
    /* && skips the EOF check when the struct already failed. */
    return parse_struct(&p, arena, out) && p.current.kind == TOK_EOF;
```

**Why this works.** By the invariant, when `parse_struct` succeeds, `current` is the first token after the struct. In a valid file that can only be `TOK_EOF`.

### 3.9 Parse multiple structs in one string

The EOF check from §3.8 works for one definition, but now `struct Stats { i32 hp } struct Player { i32 ammo }` should succeed too. Change the file rule to `file = struct_definition+ EOF`. Keep `parse_struct` responsible for just one definition. Its caller, `parse_schema`, will append each completed definition to a `Schema`. Allocate the struct nodes in the same arena as their field arrays; their addresses won't change when another definition is added.

In `generate_memory.h`, tag the existing `StructDecl` (`typedef struct StructDecl { ... } StructDecl;`) and add `struct StructDecl *next;` at its end. Put the `Schema` typedef after it and replace the existing `parse_schema` declaration. In `test.cpp`, change `parse_schema` callers to pass `&doc` for a `Schema doc = {};`. Where the test inspects the old `decl`, assert success and a non-null `doc.first_struct`, then inspect that node (`doc.first_struct->field_count`, for example). `ParseStruct` tests still use `StructDecl` directly. If you already have an emitter helper, [§4.1](#4.1%20Test%20helpers%20that%20capture%20emitted%20text) shows the updated call.

```c file:memorymigration/memory/generate_memory.h
// ... (after StructDecl)
typedef struct {
    StructDecl *first_struct;
    size_t struct_count;
} Schema;

// ... (keep Parser and the other declarations)
bool parse_schema(const char *source, size_t length, Arena *arena, Schema *out);
```

Append to `memorymigration/memory_test/test.cpp` after the parser tests. Different names reveal a list accidentally built in reverse order. The exhaustion test reserves 64 bytes *before* parsing. On this x64 fixture the remaining bytes can hold one struct node and the first four-slot field array, with a little room for alignment, but not the second definition.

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
    const size_t reserved_bytes = 64;
    const size_t first_struct_bytes = sizeof(StructDecl) + 4 * sizeof(FieldDecl);
    alignas(StructDecl) alignas(FieldDecl)
    unsigned char bytes[reserved_bytes + first_struct_bytes + 16];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    ASSERT_NE(nullptr, arena_alloc(&arena, reserved_bytes, 1));
    const size_t before = arena.used;
    Schema doc = {.first_struct = nullptr, .struct_count = 99};
    EXPECT_FALSE(parse_schema(text, sizeof(text) - 1, &arena, &doc));
    EXPECT_EQ(before, arena.used);
    EXPECT_EQ(nullptr, doc.first_struct);
    EXPECT_EQ(99u, doc.struct_count);
}
```

In `generate_memory.c`, replace the one-struct `parse_schema` definition with the loop below. For the first run, preserve the old one-struct rule by adding this temporary guard as the **first statement inside the `while`**: `if (doc.struct_count == 1) { arena->used = mark; return false; }`. Single-definition tests can still pass with the new API.

> [!failure] Red
> Run `SchemaDocument.KeepsTwoDefinitionsInOrder` in Test Explorer. It fails at `ASSERT_TRUE` because the first definition filled the only slot the temporary rule allows.

> [!success] Green
> Remove the temporary guard. Now every valid definition is appended until EOF. Run `SchemaDocument.*` and the earlier parser suites.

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

### 3.11 Recognize a pointer or a fixed array

The base type answers “what kind of value?” The **field form** answers “one value, one pointer, or a fixed array of values?” This subset deliberately avoids full C declarator syntax. Accept these forms and reject combinations like `Stats *targets[3]`:

```text
field = type_name name | type_name "*" name | type_name name "[" DECIMAL "]"
```

Add `FieldForm` with `FIELD_VALUE`, `FIELD_POINTER`, and `FIELD_ARRAY` to `generate_memory.h` before `FieldDecl`. Add `FieldForm form;` and `size_t element_count;` to `FieldDecl` after `record_type`; keep the count `0` unless the form is an array. For each case below, start in `test.cpp` by using the same setup as `ResolvesAnEarlierType`, but inspect the first field of the second definition only after parse success. Keep these as separate tests:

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

### 3.12 Predict, then check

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
    unsigned char bytes[8192];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    Schema doc = {};
    ASSERT_TRUE(parse_schema(schema, strlen(schema), &arena, &doc)) << schema;
    ASSERT_EQ(1u, doc.struct_count);
    ASSERT_NE(nullptr, doc.first_struct);
    FILE *out = OpenScratch();
    ASSERT_NE(nullptr, out);
    emit(out, schema, doc.first_struct);
    ReadBack(out, text, capacity);
}
```

A fatal `ASSERT_*` inside a helper only leaves the helper, so each test zero-fills its `text` buffer: a failed setup then shows up as an empty-string mismatch, not garbage.

### 4.2 `emit_struct`

Declare it in `generate_memory.h`, after the parser functions:

```c file:memorymigration/memory/generate_memory.h
void emit_struct(FILE *out, const char *source, const StructDecl *decl);
```

If `generate_memory.c` already defines `static void emit_struct`, remove `static` and keep that one definition; don't append a second body. To replay the red test, temporarily replace the body with a stub that casts its three parameters to `void` and writes nothing. The test expects four spaces of indentation, not a tab.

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

### 4.4 Emit a multi-struct C header and compile a caller

This checkpoint produces **type declarations only**, not the migration tables. The dependency order you enforced in §3.10 is already the order the C compiler needs: a `Stats` definition before a by-value `Stats` member in `Player`. See [C99 §6.7.2.1 and §6.7.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) for member types and pointer/array declarators. Use distinct, non-reserved C names in this fixture; checking every C identifier collision or whether an array fits the target's maximum object size is outside this lesson.

In `generate_memory.c`, replace the existing `emit_struct` definition with the one below. The field loop still indexes the arena-backed `fields` array from §3.7. For a built-in, index `schema_types`; for a struct, print its resolved declaration name instead. Add `emit_schema_types` **after** `emit_struct`, and declare it inside the C linkage guards in `generate_memory.h`. With a parsed `Schema`, it writes all typedefs in order to a caller-owned file. The layout generator in §6.3 checks that its input is still a single scalar-only definition before opening any outputs. The fixture keeps names short enough for the `int` precision in `%.*s`.

```c file:memorymigration/memory/generate_memory.c
void emit_struct(FILE *out, const char *source, const StructDecl *decl)
{
    fputs("typedef struct {\n", out);
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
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
    fprintf(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}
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

`generate_memory_file` reads a schema and parses it into an arena. The layout metadata still describes one scalar-only struct, so this command must reject a valid document it cannot describe. Use §4.4 to emit only C declarations for a richer document. After building the stub below, run these commands from `memorymigration\memory_test` in the x64 Native Tools Command Prompt. After each command, type `echo %ERRORLEVEL%` on its own line.

| Command | Expected exit status | Expected result |
| --- | --- | --- |
| `build\devenv.exe --generate schemas\player-v1.mem build\v1` | `0` | `build\v1` contains `memory.h`, `engine_api.h`, `memory_layout.inc` |
| `build\devenv.exe --generate schemas\player-v2.mem build\v2` | `0` | same three files in `build\v2` |
| `build\devenv.exe --generate schemas\missing.mem build\v1` | `1` | prints `could not read schema (limit: 4096 bytes)` |
| `build\devenv.exe --generate schemas\player-invalid.mem build\invalid` | `1` | prints `invalid .mem schema`; `build\invalid` stays empty |
| `build\devenv.exe --generate schemas\player-multi.mem build\invalid` | `1` | prints `layout generation requires exactly one struct`; no files written |
| `build\devenv.exe --generate schemas\player-array.mem build\invalid` | `1` | prints `layout generation requires scalar fields`; no files written |

Create `schemas\player-invalid.mem` by copying V1 and changing `i32` to `i23`. For `schemas\player-multi.mem`, use §3.9's `Stats` and `Player` fixture. For `schemas\player-array.mem`, use `struct Player { i32 scores[3] }`. The latter two should parse successfully; they isolate the layout emitter's restriction from syntax errors. Create the output directories once (skip any that exist and make sure `build\invalid` starts empty):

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
cl /nologo /W4 /TC /std:c11 /c /Fobuild\ ..\memory\lexer.c ..\memory\generate_memory.c ..\memory\arena.c
lib /nologo /OUT:build\codegen.lib build\lexer.obj build\generate_memory.obj build\arena.obj
cl /nologo /TC /std:c11 /Fobuild\ /Fe:build\devenv.exe ..\..\devenv.c /link build\codegen.lib
```

> [!failure] Red
> Every acceptance command exits `1` and prints nothing.

> [!success] Green
> Replace the stub. Rebuild and rerun the commands; expect the table.

```c file:memorymigration/memory/generate_memory.c
#define SCHEMA_MAX_BYTES 4096
#define SCHEMA_ARENA_BYTES (256u * 1024u)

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
    if (!read_schema(schema_path, source, sizeof(source), &length)) {
        fputs("could not read schema (limit: 4096 bytes)\n", stderr);
        return 0;
    }
    /* The arena and source both outlive all the emitters below. */
    unsigned char tree_bytes[SCHEMA_ARENA_BYTES];
    Arena arena;
    arena_init(&arena, tree_bytes, sizeof(tree_bytes));
    Schema doc = {0};
    if (!parse_schema(source, length, &arena, &doc)) {
        fputs("invalid .mem schema\n", stderr);
        return 0;
    }
    /* Only the scalar fixture has a migration format so far. */
    if (doc.struct_count != 1) {
        fputs("layout generation requires exactly one struct\n", stderr);
        return 0;
    }
    const StructDecl *decl = doc.first_struct;
    for (size_t i = 0; i < decl->field_count; ++i) {
        const FieldDecl *field = &decl->fields[i];
        if (field->form != FIELD_VALUE || field->type == SCHEMA_STRUCT) {
            fputs("layout generation requires scalar fields\n", stderr);
            return 0;
        }
    }

    char path[1024];
    FILE *out = open_output(path, sizeof(path), output_dir, "memory.h");
    if (out == NULL) {
        return 0;
    }
    emit_memory_header(out, source, decl);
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
    if (!finish_output(out, write_layout_file(out, source, decl), path)) {
        return 0;
    }
    return 1;
}
```

`open_output`, `finish_output`, and `write_layout_file` stay `static`. They only sequence calls to `fopen`, `fclose`, and functions you already tested; the acceptance commands run all three. If one ever grows a decision of its own, move it to the header and give it tests like the others.

`SCHEMA_ARENA_BYTES` is a backing-storage budget, not a field limit. If valid input fails to parse, check `arena_alloc` for exhaustion as well as checking the syntax. The rejection code here doesn't yet distinguish those errors.

Open `build\v2\memory_layout.inc`. Expect the macros first, then `fields_Player` with `ammo` before `hp`, then `regions`, then `engine_get_layout_size` and `engine_get_layout`. If a template can't open, `perror` prints which one; check that you ran from `memorymigration\memory_test`. Everything under `memory_test\build\` is disposable.

**What §6 doesn't guarantee.** If the second or third file fails, the first one is already on disk. After any failed run, don't compile what's in the output directory; regenerate it. Writing to temporary names and renaming at the end would fix that; add it with its own acceptance case when it matters.

## 7. What the generator proved

The acceptance commands prove that the host can turn a scalar `.mem` schema into `engine_api.h`, `memory.h`, and `memory_layout.inc`, and reject malformed or unsupported input before layout emission. §4.4 separately compiles C types from a multi-struct document. You haven't yet proved that the output compiles and means what you intended: [Step 06 §3.6](06-dll-migration-tutorial.md#3.%20Return%20a%20layout%20from%20inside%20the%20DLL) compiles both fixtures into the test executable and drives the Step 01a planner with them.

**Predict, then verify.** Step 04 distinguished an invalid byte from a word the grammar doesn't accept. Does `i23` fail during scanning or parsing? You already ran the `player-invalid.mem` acceptance case in §6.3: it printed `invalid .mem schema`, which `generate_memory_file` prints when `parse_schema` fails, not when the lexer does. `i23` is a valid identifier token; only the parser knows it isn't a type.

`hp` keeps its name and storage kind but moves from offset `0` to `4`. This checkpoint uses the generated `EngineMemory` aggregate as its whole block, so `REGION` can measure placement with `offsetof`. When you wire it into the [byte-zero `Memory` index](02-memory-index-tutorial.md), keep the generated **field** tables but take each **region's block offset** from that DLL's index. An offset measured in the aggregate does not describe a region placed after the index.

Next for the scalar fixtures: [06 · One-shot DLL migration](06-dll-migration-tutorial.md). It teaches the arena to measure, builds the snapshot code the suffix calls, compiles this section's output, and then moves `hp` between two real DLLs. The richer declarations from §4.4 are not yet part of that migration ABI.

### 7.1 Next checkpoint: Convert a pointer to an offset during migration

Treat a persistent pointer as a **reference to fix up**, not as a scalar `CopyOp`. First validate that the source pointer names a supported target in the source block. Then convert it to a **byte offset from the source block base**. After placing the target object in the destination, map that source offset to the target's **destination block offset**. The offset of the pointer *field* tells you where to read or write the reference; it is not the offset of the object it points to.

For the first test, let `Player.target` point to a `Stats` at source byte `64` (`0x40`), and place that same logical `Stats` at destination byte `80` (`0x50`). Put a different `Stats` sentinel at destination byte `64`, so reusing the source offset would pick the wrong object. Expect the fixup to record `64 → 80`, and verify that the destination's `target` resolves to the `Stats` at byte `80`, not the sentinel. A change of block base alone needs rebasing; a change of target placement also needs this remap.

If the destination stores an offset reference, write `80` in its declared offset format. If the destination field is still declared `Stats *`, use the mapped offset to construct a destination pointer and write that pointer; don't write integer bytes into a pointer field. Handle null separately. For the first fixture, accept only known object starts, and reject unsupported external, interior, or unmapped targets before publishing the candidate. Don't subtract an arbitrary pointer from the block base to try to validate it. This fixup is a future migration test, not part of the generated-header smoke test above.
