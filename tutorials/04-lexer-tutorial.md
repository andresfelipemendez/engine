# 04 · Build a starter lexer for the memory-schema generator

> [!info] What you'll accomplish
> 🔍 **Scan** source bytes into tokens and record the spans the `.mem` generator will use to read field names.
>
> 🧪 **Check** end of input and progress after an invalid byte before using the scanner on schema files.

Open `memorymigration/memorymigration.slnx` from the repository root and use **Debug | x64** and the `memory_tests` project from [Step 00b](00b-google-test-tutorial.md). If you haven't seen why migration needs two descriptions, revisit [the copy-plan exercise](01a-copy-plan-tutorial.md) first. This checkpoint doesn't need the arena or the DLL loader.

## Where this fits in memory migration

In Step 01a, you wrote layout descriptions by hand. They let the host find `hp` at one offset in the source and a different offset in the destination. Without the destination description, the host could write `hp = 37` to the source offset and overwrite the new `ammo` field. The next question is: **how does each build get a description that matches its private C structs without maintaining a second table by hand?**

1. **Step 04 — Read the schema text.** This lesson builds the scanner that Step 05 will reuse. When it can read `struct Player { i32 hp }`, it will report tokens such as the word `hp`, with a span pointing to that spelling in the source. It won't know that `hp` belongs to `Player`, or where `hp` lives in memory.
2. **Step 05 — Generate C from the declarations.** The [build-time generator](05-c-codegen-tutorial.md) will use the scanner's tokens to parse `Player` and its fields. It emits both the private `memory.h` and `memory_layout.inc` from those same declarations. When the compiler builds V1 and V2, it evaluates `offsetof(Player, hp)` for each build. Adding `i32 ammo` before `hp` changes the measured field offset from `0` to `4` in the lesson's fixture.
3. **Step 06 — Use the descriptions at runtime.** Each [DLL](06-dll-migration-tutorial.md) will combine those field rows with its live region placement and copy the complete description into a host-owned arena. The host's existing planner compares the two snapshots and moves the value. **The host never scans `.mem` files during migration.**

![Build-time path: the lexer turns .mem bytes into tokens, the parser finds declarations, the emitter writes C, and the compiler measures the layout for the DLL.](diagrams/codegen-pipeline.svg)

Keep the two kinds of offsets separate: `hp` starts at **text byte 20** in `struct Player { i32 hp }`, but at **field offset 0** inside V1's `Player`. A `Token.start` points into the source file; it never tells the planner where to copy state.

## Set up the small fixture

Start with `int *count;` rather than a whole `.mem` struct so you can test word boundaries and punctuation before adding schema rules. The **lexer** reads a keyword, a star, a name, and a semicolon. A **parser** would decide that these tokens declare a pointer named `count`. This is a scanner exercise, not a plan to parse full C headers on the migration path. Step 05 will keep the scanner and add `struct`, `{`, and `}`.

Use `memorymigration/memory/lexer.h` and `lexer.c`, where the checkout already keeps the scanner. If starting with an earlier checkpoint, add the two files to the `memory` project. The Google Test executable calls the scanner through `memory.lib`; in Step 05 the schema generator compiles the **same** C source directly. The runtime migration path never calls it.

## 1. Decide what a token looks like (`lexer.h`)

For `extern int *count;`, the lexer should produce:

| Kind | Text | Byte span |
| --- | --- | --- |
| `TOK_KW_EXTERN` | `extern` | `[0, 6)` |
| `TOK_KW_INT` | `int` | `[7, 10)` |
| `TOK_STAR` | `*` | `[11, 12)` |
| `TOK_IDENTIFIER` | `count` | `[12, 17)` |
| `TOK_SEMICOLON` | `;` | `[17, 18)` |
| `TOK_EOF` | — | `[18, 18)` |

`[12, 17)` means start at byte 12 and stop **before** byte 17. You can store this as `start = 12`, `length = 5`. The token doesn't need its own copy of `count`; the original bytes are still in the source buffer.

Open `memorymigration/memory/lexer.h`. If the Visual Studio item template gave you a different include guard from the example, keep its spelling consistent and add the declarations inside it. If you're ahead of this checkpoint, keep any tokens your later tests use.

```c file:memorymigration/memory/lexer.h
#ifndef LEXER_H
#define LEXER_H

#include <stddef.h>

typedef enum {
    TOK_EOF, TOK_ERROR,
    TOK_IDENTIFIER, TOK_DECIMAL,
    TOK_KW_INT, TOK_KW_EXTERN,
    TOK_STAR, TOK_SEMICOLON, TOK_COMMA,
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACKET, TOK_RBRACKET
} TokenKind;

typedef struct {
    TokenKind kind;
    size_t start;
    size_t length;
} Token;

typedef struct {
    const char *source;
    size_t length;
    size_t pos;            /* Offset of the next byte to inspect. */
} Lexer;

Token lexer_next(Lexer *lex);

#endif /* LEXER_H */
```

`Lexer` is the reading state. `Token` is a description of what was just read. Passing `Lexer *` means every call to `lexer_next` advances the same cursor.

## 2. Write the small helpers (`lexer.c`)

Open `memorymigration/memory/lexer.c` beside `lexer.h`. If you're starting from a stub, add the helpers here and append `lexer_next` in section 3. If you're resuming, find the first failing `Lexer` case and keep any behavior that already passes.

Start with **peek**: look at a byte without advancing. Use `int` as the return type so `-1` can mean end of input, while all actual bytes are in `0..255`. Check the boundary *before* looking into the buffer. If the input has eight bytes and `pos` is six, two bytes remain. `ahead = 0` asks for byte six and `ahead = 1` asks for byte seven. `ahead = 2` would ask for byte eight, which is already outside the buffer. That is why the comparison uses `>=`, not `>`.

```c file:memorymigration/memory/lexer.c
#include "lexer.h"
#include <string.h>

static int peek(const Lexer *lex, size_t ahead)
{
    /* The scanner maintains pos <= length. */
    const size_t bytes_remaining = lex->length - lex->pos;
    if (ahead >= bytes_remaining) {
        return -1;
    }
    const size_t byte_offset = lex->pos + ahead;
    return (unsigned char)lex->source[byte_offset];
}

static int is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

static int is_name_start(int c)
{
    return c == '_' || (c >= 'a' && c <= 'z') ||
                       (c >= 'A' && c <= 'Z');
}

static Token token(const Lexer *lex, TokenKind kind, size_t start)
{
    Token t = {
        .kind = kind,
        .start = start,
        .length = lex->pos - start,
    };
    return t;
}

static TokenKind name_kind(const char *text, size_t length)
{
    /* Check the length first so a short token cannot cause an overread. */
    if (length == 3 && memcmp(text, "int", 3) == 0) {
        return TOK_KW_INT;
    }
    if (length == 6 && memcmp(text, "extern", 6) == 0) {
        return TOK_KW_EXTERN;
    }
    return TOK_IDENTIFIER;
}
```

The name classifier checks the **length and contents**. The characters in a token are not necessarily followed by `\0`, so use [`memcmp`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/memcmp-wmemcmp), which compares a fixed count of bytes, rather than `strcmp`, which expects terminated strings. Consume the whole identifier before classifying it: otherwise `integer` could incorrectly become `int` plus `eger`.

## 3. Recognize one star before scanning words

Verify that `memory` compiles `memorymigration/memory/lexer.c` as C (`/TC`) without a precompiled header. Keep the test project's existing reference to `memory` and its `$(ProjectDir)..\memory` include directory. Do not add `lexer.c` to the test project too. If `lexer_next` is missing, append this compiling stub to `lexer.c`:

```c file:memorymigration/memory/lexer.c
// ... (your existing name_kind helper)

Token lexer_next(Lexer *lex)
{
    return token(lex, TOK_EOF, lex->pos);
}
```

Use the existing lexer test file (`memorymigration/memory_test/lexter_test.cpp` in the checkout), or create `memorymigration/memory_test/lexer_test.cpp` in the Google Test project if you don't have one yet. In both cases keep `pch.h` first. The checkout's header declares a C function without a C++ linkage guard, so wrap its include as shown.

```c file:memorymigration/memory_test/lexer_test.cpp
#include "pch.h"
extern "C" {
#include "lexer.h"
}

TEST(Lexer, ConsumesOneStarThenStops)
{
    const char text[] = "*";
    Lexer lex = {.source = text, .length = sizeof(text) - 1, .pos = 0};
    Token star = lexer_next(&lex);
    EXPECT_EQ(TOK_STAR, star.kind);
    EXPECT_EQ(0u, star.start);
    EXPECT_EQ(1u, star.length);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}
```

> [!failure] Red
> Build and run `Lexer.ConsumesOneStarThenStops`. The first token is EOF, not a star.

> [!success] Green
> Replace only the stub body:

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    size_t start = lex->pos;
    if (peek(lex, 0) == '*') {
        ++lex->pos;
        return token(lex, TOK_STAR, start);
    }
    return token(lex, TOK_EOF, start);
}
```

Rerun the case; it passes. No loop was needed for a token that's always one byte.

## 4. Scan a word without consuming its delimiter

Append to `lexer_test.cpp`:

```c file:memorymigration/memory_test/lexer_test.cpp
// ... (your existing Lexer.ConsumesOneStarThenStops test)

TEST(Lexer, StopsAnIdentifierBeforeTheStar)
{
    const char text[] = "integer*";
    Lexer lex = {.source = text, .length = sizeof(text) - 1, .pos = 0};
    Token word = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, word.kind);
    EXPECT_EQ(7u, word.length);
    EXPECT_EQ(TOK_STAR, lexer_next(&lex).kind);
}
```

> [!failure] Red
> The star-only scanner reports EOF at byte zero.

> [!success] Green
> Insert this branch immediately after `size_t start = lex->pos;`. The loop is now needed because a word can contain more than one byte. Classify it after scanning the full word so `integer` is not mistaken for `int`.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    // ... (keep size_t start = lex->pos;)

    int c = peek(lex, 0);
    if (is_name_start(c)) {
        do {
            ++lex->pos;
            c = peek(lex, 0);
        } while (is_name_start(c) || is_digit(c));
        const char *word_start = lex->source + start;
        const size_t word_length = lex->pos - start;
        TokenKind kind = name_kind(word_start, word_length);
        return token(lex, kind, start);
    }

    // ... (keep the star branch and EOF return)
}
```

Run both cases; expect two passes. Add this regression for an unrecognized byte and a spaced numeric token:

```c file:memorymigration/memory_test/lexer_test.cpp
// ... (your existing Lexer.StopsAnIdentifierBeforeTheStar test)

TEST(Lexer, AdvancesPastAnUnknownByte)
{
    const char text[] = "@ 16;";
    Lexer lex = {.source = text, .length = sizeof(text) - 1, .pos = 0};
    EXPECT_EQ(TOK_ERROR, lexer_next(&lex).kind);
    Token number = lexer_next(&lex);
    EXPECT_EQ(TOK_DECIMAL, number.kind);
    EXPECT_EQ(2u, number.start);
    EXPECT_EQ(2u, number.length);
    EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}
```

> [!failure] Red
> The scanner can't consume `@` yet.

> [!success] Green, one change at a time
> First consume the unknown byte and return `TOK_ERROR` (keep the EOF guard so a read at the end doesn't advance). Then skip whitespace when starting the next token, read the digit run, and recognize `;`. Rerun after each change to watch the next assertion fail. The complete replacement for `lexer_next` is below. Other punctuation in the switch follows the same one-byte rule; add cases for each spelling before relying on them in a parser.

```c file:memorymigration/memory/lexer.c
// ... (keep peek, token, and name_kind; replace lexer_next below)

Token lexer_next(Lexer *lex)
{
    while (is_space(peek(lex, 0))) {
        lex->pos++;
    }

    size_t start = lex->pos;
    int c = peek(lex, 0);
    if (c == -1) {
        return token(lex, TOK_EOF, start);
    }

    if (is_name_start(c)) {
        do {
            lex->pos++;
            c = peek(lex, 0);
        } while (is_name_start(c) || is_digit(c));

        /* Classify after consuming the full word: integer is not int. */
        const char *word_start = lex->source + start;
        const size_t word_length = lex->pos - start;
        TokenKind kind = name_kind(word_start, word_length);
        return token(lex, kind, start);
    }

    if (is_digit(c)) {
        do {
            lex->pos++;
        } while (is_digit(peek(lex, 0)));
        return token(lex, TOK_DECIMAL, start);
    }

    /* Punctuation is one byte in this subset. Consume unknown bytes too. */
    lex->pos++;
    switch (c) {
    case '*': return token(lex, TOK_STAR, start);
    case ';': return token(lex, TOK_SEMICOLON, start);
    case ',': return token(lex, TOK_COMMA, start);
    case '(': return token(lex, TOK_LPAREN, start);
    case ')': return token(lex, TOK_RPAREN, start);
    case '[': return token(lex, TOK_LBRACKET, start);
    case ']': return token(lex, TOK_RBRACKET, start);
    default:  return token(lex, TOK_ERROR, start);
    }
}
```

Run the `Lexer` group in Test Explorer. Expect three passes. A successful non-EOF token, even an error token, advances the source cursor. Keep the source bytes alive as long as code uses those offsets.

## 5. Add comments without changing token boundaries

Append this case to `lexer_test.cpp` before adding comment support:

```c file:memorymigration/memory_test/lexer_test.cpp
// ... (your existing Lexer.AdvancesPastAnUnknownByte test)

TEST(Lexer, KeepsWordsSeparateAcrossAComment)
{
    const char text[] = "int/**/count;";
    Lexer lex = {.source = text, .length = sizeof(text) - 1, .pos = 0};
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
    Token name = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, name.kind);
    EXPECT_EQ(7u, name.start);
    EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
}
```

> [!failure] Red
> After `int`, `/` is an error.

> [!success] Green
> Skip the comment in place, without removing bytes from the source or changing downstream offsets. Add the helper and call below, then rerun all four tests.

Only try this after the starter lexer works. Add this helper **above** `lexer_next` in `lexer.c`:

```c file:memorymigration/memory/lexer.c
// ... (keep name_kind above this helper)

/* 1 means ready to scan the next token; 0 means an unterminated comment. */
static int skip_trivia(Lexer *lex, Token *error)
{
    for (;;) {
        while (is_space(peek(lex, 0))) {
            lex->pos++;
        }

        if (peek(lex, 0) != '/') {
            return 1;
        }

        if (peek(lex, 1) == '/') {
            lex->pos += 2;
            int c;
            while ((c = peek(lex, 0)) != -1 && c != '\r' && c != '\n') {
                lex->pos++;
            }
        } else if (peek(lex, 1) == '*') {
            size_t start = lex->pos;
            lex->pos += 2;
            while (peek(lex, 0) != -1 &&
                   !(peek(lex, 0) == '*' && peek(lex, 1) == '/')) {
                lex->pos++;
            }

            if (peek(lex, 0) == -1) {
                *error = token(lex, TOK_ERROR, start);
                return 0;
            }
            lex->pos += 2;
        } else {
            return 1;  /* Leave the slash for lexer_next to handle. */
        }
    }
}

// ... (keep lexer_next below this helper)
```

Replace the initial whitespace loop in `lexer_next` with:

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    Token error;
    if (!skip_trivia(lex, &error)) {
        return error;
    }

    // ... (keep size_t start = lex->pos; and the rest of the scanner)
}
```

Now `int/**/count;` produces two separate words. If the test still returns `TOK_ERROR` at the first slash, check that `lexer_next` actually calls `skip_trivia` instead of only skipping spaces. If the test stops making progress, trace where the helper consumes `*/` or returns on a slash that doesn't open a comment.

`// comment` at EOF succeeds, but `/* comment` at EOF returns an error spanning from the opening slash to the end. Test `/` by itself too: it takes the ordinary error-token path, without reading past the buffer. For future line-number diagnostics, count `\r\n` as one logical newline while keeping both bytes in your offset calculations.

## 6. See the boundary between the lexer and the parser

This optional C example previews what the `.mem` parser will do with tokens. It is not part of the schema generator. To try it, accept exactly one declaration using this rule:

```text
int_declaration = KW_INT IDENTIFIER SEMICOLON EOF
```

This is a **pattern over token kinds**, not characters. Here's a small example to try separately after the lexer tests pass. Put it in `parse-int-lab/parse_int_example.c` outside the repository. If you compile the sketch, use `memorymigration/memory/` as an include directory and link the same `lexer.c` from Step 04. Don't add this example to `memory_tests` or the generator.

```c file:parse-int-lab/parse_int_example.c
#include "lexer.h"

/* On success, store the identifier token in *name. On failure, stop. */
static int parse_int_declaration(Lexer *lex, Token *name)
{
    if (lexer_next(lex).kind != TOK_KW_INT) {
        return 0;
    }

    Token ident = lexer_next(lex);
    if (ident.kind != TOK_IDENTIFIER) {
        return 0;
    }

    if (lexer_next(lex).kind != TOK_SEMICOLON) {
        return 0;
    }
    if (lexer_next(lex).kind != TOK_EOF) {
        return 0;
    }

    *name = ident;
    return 1;
}
```

Call it with a **fresh** lexer for `int count;`. It succeeds and tells you where the name is in the source. `int ;` fails because the parser needs a name; `int count` fails because it needs a semicolon. Both inputs can be tokenized without errors. That difference is why lexing and parsing are separate steps.

Your next exercise: instead of returning only the name, define a declaration node that records the name token and the base type `int`. Then add one optional `*` before the name. At that point you'll want a parser that holds **one lookahead token** so it can check whether the star is present without losing the identifier when it isn't. Don't tackle nested C declarators, macros, or real system headers until this small example works. Raw `#include` and `#if` need preprocessing; skipping them isn't the same as knowing which declarations are active.

**Predict, then verify.** In the word-boundary test, temporarily replace `integer*` with `_x9*`. Before changing the assertions, predict the identifier's start and length and the star's start. Assert start `0` and length `3` for the word, and start `3` for the star. Run the `Lexer` group, then restore the original fixture. A green scanner group means you can tokenize the tested strings; it doesn't mean you can parse a struct yet.

Next on the main path: [05 · Build the `.mem` code generator](05-c-codegen-tutorial.md). Keep the scanner in `memorymigration/memory/`. Step 05 extends it there and builds the generator against it. The optional `parse_int_example.c` stays separate: Step 05 adds its own `.mem` grammar. For an optional C-header exercise, see [08 · Build a struct AST and compute field layouts](08-ast-layout-tutorial.md).
