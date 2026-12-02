# 12 · Build a starter lexer for the memory-schema generator

> [!info] What you'll accomplish
> 🔍 **Scan** source bytes into tokens whose spans the `.mem` generator will use to read names.
>
> 🧪 **Grow** each scanner function from a failing test: `peek`, `token`, the byte classes, `name_kind`, `skip_trivia`, and `lexer_next` itself.
>
> 🛡️ **Guarantee** progress: end of input is reported, never read past, and an invalid byte can't stall the scanner.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md): `build.exe` (or `./build`) compiles and runs the C99 utest program, and `memorymigration/memory/builder.c` holds the `TEST_SOURCES` and `TEST_HEADERS` lists. If you haven't seen why migration needs two descriptions, revisit [the copy-plan exercise](07-copy-plan-tutorial.md) first. Run every command from the repository root: in the **x64 Native Tools Command Prompt for VS** on Windows, or any terminal with `cc` on macOS or Linux. Start `build watch` in a second terminal if you like; every red and green below then appears as you save.

This lesson needs neither the shared test arena nor the DLL loader. The lexer allocates nothing, and every fixture is a string literal, so no test calls `test_arena_reset()`.

> [!tip]- Porting from the Google Test version
> If you finished this lesson under Google Test, you already have `lexer.c`, `lexer.h`, and `lexer_test.cpp`. Port them rather than starting over:
>
> 1. **`lexer.h`:** delete the `#ifdef __cplusplus` / `extern "C" {` lines at the top and the matching `}` block at the bottom. Tests are C now. Keep your `bool` return types (see the tip in §1) and Lesson 13's `TOK_KW_STRUCT`, `TOK_LBRACE`, and `TOK_RBRACE`.
> 2. **`lexer.c`, line 128:** `default: token(lex, TOK_ERROR, start);` has no `return`. Change it to `default: return token(lex, TOK_ERROR, start);`. §9 explains why that's undefined behavior. Observed on your code: MSVC warns C4715 and the tests still pass by luck; clang warns `-Wreturn-type` and `Lexer.AdvancesPastUnknownByte` fails with garbage in all three fields.
> 3. **Rename the test file:** `git mv memorymigration/memory_test/lexer_test.cpp memorymigration/memory_test/lexer_test.c`. Then replace `#include "pch.h"` with `#include "utest.h"`, every `TEST(` with `UTEST(`, and the seven `Token error = {};` with `Token error = {0};` (`{}` is C++, and C only from C23). The `EXPECT_*` names are the same in utest. Add `#include <stdio.h>` above it if you take the `_MSG` change in §7.
> 4. **Fix two suite names.** `IsNameStart.RejectsItsAsciiNeighborsAndEndOfInput` calls `is_digit`, so make it `UTEST(IsDigit, ...)`. `IsNameStart.RejectsVisibleBytesAndEndOfInput` calls `is_space`, so make it `UTEST(IsSpace, ...)`. Until you do, `--filter=IsNameStart.*` runs 4 tests and `IsDigit.*` and `IsSpace.*` run 1 each.
> 5. **Add the three tests you don't have:** `Peek.ReturnsMinusOneForALookPastTheEnd` (§3), `TokenSpan.IsEmptyWhenTheCursorHasNotMoved` (§4), and `Lexer.KeepsReturningEofAtTheEnd` (§4). Your finished code passes them on the first run, so do each one's mutation check to see it fail.
> 6. **`Peek.LooksAheadWithoutMoving`:** write `EXPECT_EQ(0u, lex.pos)`, not `0`. Google Test warned about comparing a signed `0` with the `size_t` field. utest doesn't: it silences `-Wsign-compare` under clang, and MSVC `/W4` prints nothing for this line either (both checked). Write `0u` now because no compiler will remind you.
> 7. **Keep `Lexer.ScansAStructHeaderAndBraces`.** It belongs to Lesson 13 and passes with your `struct` and brace support. The `SchemaParser` tests in `test.cpp` stay uncompiled until Lesson 13 ports them. The typos `ScansADecimalNumer` and `SkipsAlineComment` are harmless; fix them if you like.
> 8. **Add the files to the build** as in §1 (`lexer_test.c` and `lexer.c` to `TEST_SOURCES`, `lexer.h` to `TEST_HEADERS`), then run `build.bat` or `./build.sh` once.
>
> Verify with the per-suite loop in [the §9 checkpoint](#Run%20the%20whole%20lexer%20from%20the%20command%20line). Expect `Lexer` 16 (this lesson's 15 plus the struct test), `Peek` 5, `TokenSpan` 2, `IsNameStart` 2, `IsDigit` 2, `NameKind` 4, `IsSpace` 2, `SkipTrivia` 7: 40 in all.

## Where this fits in memory migration

In Lesson 07, you wrote layout descriptions by hand. They let the host find `hp` at one offset in the source and a different offset in the destination. Without the destination description, the host could write `hp = 37` to the source offset and overwrite the new `ammo` field. The next question is: **how does each build get a description that matches its private C structs without maintaining a second table by hand?**

1. **Lesson 12: read the schema text.** This lesson builds the scanner that Lesson 13 reuses. Given `struct Player { i32 hp }`, it reports tokens such as the word `hp`, with a span pointing at that spelling in the source. It doesn't know that `hp` belongs to `Player`, or where `hp` lives in memory.
2. **Lesson 13: generate C from the declarations.** The [build-time generator](13-c-codegen-tutorial.md) parses the tokens into `Player` and its fields, then emits the private `memory.h` and `memory_layout.inc`. The compiler evaluates `offsetof(Player, hp)` for each build.
3. **Lesson 14: use the descriptions at runtime.** Each [DLL](14-dll-migration-tutorial.md) copies its description into a host-owned arena, and the host's planner moves the value. **The host never scans `.mem` files during migration.**

![Build-time path for V1 and V2: the lexer records text spans; the parser and emitter generate C; the compiler measures two layouts for Lesson 14.](diagrams/codegen-pipeline.svg)

Keep the two kinds of offsets separate: `hp` starts at **text byte 20** in `struct Player { i32 hp }`, but at **field offset 0** inside V1's `Player`. A `Token.start` points into the source file; it never tells the planner where to copy state.

**How every checkpoint works.** Every function with logic in it is public and gets its own tests. You write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code (often a hard-coded value), then write the next test that breaks the shortcut. Work goes **outside in**: `lexer_next` is the function Lesson 13 calls, so its tests come first. Each helper appears at the moment `lexer_next` needs it, and is test-driven on its own before `lexer_next` uses it.

> [!tip] If you transcribed an earlier version of this lesson
> Your `lexer.c` has the same functions, but they're `static`. This version makes them public so each can be tested directly, and drops the untested parser sketch: Lesson 13 §3 teaches parsing test by test. If your `lexer.h` already has `TOK_KW_STRUCT`, `TOK_LBRACE`, and `TOK_RBRACE` from Lesson 13, keep them.

## 1. Decide what a token looks like (`lexer.h`)

Start with C-like input rather than a whole `.mem` struct, so you can test word boundaries and punctuation before adding schema rules. For `extern int *count;`, the lexer should produce:

| Kind | Text | Byte span |
| --- | --- | --- |
| `TOK_KW_EXTERN` | `extern` | `[0, 6)` |
| `TOK_KW_INT` | `int` | `[7, 10)` |
| `TOK_STAR` | `*` | `[11, 12)` |
| `TOK_IDENTIFIER` | `count` | `[12, 17)` |
| `TOK_SEMICOLON` | `;` | `[17, 18)` |
| `TOK_EOF` | — | `[18, 18)` |

`[12, 17)` means "start at byte 12 and stop **before** byte 17": `start = 12`, `length = 5`. The token doesn't copy `count`; the bytes are still in the source buffer. The **lexer** only finds these pieces. Deciding that they declare a pointer named `count` is a **parser**'s job.

Open `memorymigration/memory/lexer.h` and make it hold just the types for now. Tests are C now, so the header needs no `#ifdef __cplusplus` / `extern "C"` block: the test file and `lexer.c` are compiled by the same C compiler and link by plain C names.

```c file:memorymigration/memory/lexer.h
#ifndef LEXER_H
#define LEXER_H

#include <stddef.h>

typedef enum {
    TOK_EOF,
    TOK_ERROR,
    TOK_IDENTIFIER,
    TOK_DECIMAL,
    TOK_KW_INT,
    TOK_KW_EXTERN,
    TOK_STAR,
    TOK_SEMICOLON,
    TOK_COMMA,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACKET,
    TOK_RBRACKET,
} TokenKind;

typedef struct {
    TokenKind kind;
    size_t start;
    size_t length;
} Token;

typedef struct {
    const char *source;
    size_t length;
    /* Offset of the next byte to inspect; never greater than length. */
    size_t pos;
} Lexer;

/* Declarations go here, one step at a time. */

#endif /* LEXER_H */
```

`Lexer` is the reading state. `Token` describes what was just read. Every function takes `Lexer *`, so each call advances the same cursor. `TOK_EOF` is first on purpose: a zero-filled `Token` reads as end of input, which some tests below rely on.

> [!tip] Comparing with your own `lexer.h`
> - **`bool` is fine.** If your predicates and `skip_trivia` return `bool` from `<stdbool.h>` (C99) instead of `int`, keep it. The tests still pass: in C, `true` is the integer constant `1`, so `EXPECT_EQ(1, skip_trivia(&lex, &error))` compares `1 == 1`.
> - **No `extern "C"` block.** If your header still has `#ifdef __cplusplus` / `extern "C" {` lines from the Google Test days, delete them and their closing `}` block. Tests are C now; nothing compiles this header as C++.
> - **Keep the `pos` comment.** §3 relies on `pos <= length` to make `length - pos` safe. Write that rule on `Lexer.pos`, as in the snippet above, so the next reader of `peek` can find it.

Start `lexer.c` with just its includes:

```c file:memorymigration/memory/lexer.c
#include "lexer.h"
#include <string.h>
```

Create the test file. `LEXER_OVER` builds a lexer over a string literal, and `sizeof(text) - 1` drops the terminator. If you have a Google Test `lexer_test.cpp`, follow the porting callout at the top instead.

```c file:memorymigration/memory_test/lexer_test.c
/* snprintf, for the failure messages in §7. */
#include <stdio.h>

#include "utest.h"
#include "lexer.h"

/* Starts a lexer at byte 0 of a string literal; sizeof - 1 drops the terminator. */
#define LEXER_OVER(text) { .source = (text), .length = sizeof(text) - 1, .pos = 0 }
```

Now add both `.c` files and the header to the lists in `builder.c`, which you moved there in [Lesson 04](04-test-watch-tutorial.md). Put the sources before `PLATFORM_SOURCE`, which stays last:

```c file:memorymigration/memory/builder.c
#define TEST_SOURCES                \
    /* ... existing entries, from test_main.c on ... */ \
    LIBRARY "builder.c",            \
    TESTS "lexer_test.c",           \
    LIBRARY "lexer.c",              \
    PLATFORM_SOURCE

// ... existing test_compile_command ...

#define TEST_HEADERS                \
    TESTS "utest.h",                \
    /* ... existing entries ... */ \
    LIBRARY "builder.h",            \
    LIBRARY "lexer.h",              \
    "platform.h",                   \
    "error.h",                      \
    "engine_string.h"
```

The `/* ... existing ... */` lines stand for your own entries; keep those. `build.exe` carries its own compiled copy of these lists, so after changing them run the bootstrap script once: `build.bat` on Windows, `./build.sh` on POSIX. If `build watch` is running, stop it with Ctrl+C first and start it again afterwards.

> [!success] Checkpoint
> The build compiles `lexer.c` and `lexer_test.c` and prints the same `[  PASSED  ] N tests.` as before: no lexer tests exist yet. `Watch.EveryWatchedFileExists` now also checks `lexer.h`.

**Common failure:** `cannot open source file` (MSVC `C1083`) or `no such file or directory` names one of the new paths. Check the spelling in the list against the file on disk, then rerun the bootstrap script.

`build.exe` runs every test in the program. To run one test, or one suite, call the test program with utest's `--filter`: `out\memory_test.exe --filter=Lexer.ScansAStar` on Windows, `out/memory_test '--filter=Lexer.*'` on POSIX. Quote the filter on POSIX: zsh, the macOS default shell, otherwise treats `*` as a file pattern and stops with `no matches found`.

## 2. Start from the outside: `lexer_next`

Declare the function Lesson 13 will call:

```c file:memorymigration/memory/lexer.h
Token lexer_next(Lexer *lex);
```

Add a stub to `lexer.c` that returns a zero-filled token (`Token t = {0}; return t;`, with `(void)lex;`). Then the first test:

```c file:memorymigration/memory_test/lexer_test.c
// ... (LEXER_OVER)

UTEST(Lexer, ScansAStar)
{
    Lexer lex = LEXER_OVER("*");
    Token star = lexer_next(&lex);
    EXPECT_EQ(TOK_STAR, star.kind);
    EXPECT_EQ(0u, star.start);
    EXPECT_EQ(1u, star.length);
}
```

> [!failure] Red
> Run `build.exe` (or `./build`). The token is `TOK_EOF` (kind `0`) with length `0`. Under clang:
>
> ```text
> [ RUN      ] Lexer.ScansAStar
> memorymigration/memory_test/lexer_test.c:16: Failure
>   Expected : (TOK_STAR) == (star.kind)
>     Actual : 6 vs 0
> memorymigration/memory_test/lexer_test.c:18: Failure
>   Expected : (1u) == (star.length)
>     Actual : 1 vs 0
> [  FAILED  ] Lexer.ScansAStar (…ns)
> ```
>
> Your line numbers depend on your file. `6` is `TOK_STAR`'s position in the enum. MSVC prints only `memorymigration\memory_test\lexer_test.c:16: Failure (Expected == Actual)` for each line, without the values ([Lesson 00](00-bootstrap-tutorial.md) §2 explains why). The red and green results below describe the values; on MSVC, read the line number and look at the assertion.

> [!success] Green
> Fake it.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    (void)lex;
    Token t = { .kind = TOK_STAR, .start = 0, .length = 1 };
    return t;
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ReturnsEofAfterTheLastToken)
{
    Lexer lex = LEXER_OVER("*");
    lexer_next(&lex);
    Token end = lexer_next(&lex);
    EXPECT_EQ(TOK_EOF, end.kind);
    EXPECT_EQ(1u, end.start);
    EXPECT_EQ(0u, end.length);
}
```

> [!failure] Red
> The second call returns another star at byte 0.

To pass this honestly, `lexer_next` needs two things it doesn't have: a safe way to look at the byte under the cursor, and a way to build a token from where it started to where the cursor is now. Build those first, each with its own tests, then come back.

## 3. `peek`: look without moving

![A lexer over "ab" with pos 0: peek at 0 and 1 returns the bytes; peek at 2 is past the end and returns -1. Casting to unsigned char keeps byte 0xFF from looking like -1.](diagrams/lexer-peek.svg)

**Predict:** `peek` returns `int`, not `char`. What would go wrong if it returned `char`? (The bottom box answers it.)

```c file:memorymigration/memory/lexer.h
/* The byte `ahead` places past pos, as 0..255, or -1 past the end of the input. */
int peek(const Lexer *lex, size_t ahead);
```

Stub: return `-1`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Peek, ReadsTheByteAtTheCursor)
{
    Lexer lex = LEXER_OVER("ab");
    EXPECT_EQ('a', peek(&lex, 0));
}
```

> [!failure] Red
> `Actual : 97 vs -1`. In C a character constant such as `'a'` is an `int` ([C99 §6.4.4.4p10](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), so utest prints it as the number `97`.

> [!success] Green
> Fake it: `return 'a';` (cast both parameters to `void`).

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Peek tests)

UTEST(Peek, LooksAheadWithoutMoving)
{
    Lexer lex = LEXER_OVER("ab");
    EXPECT_EQ('b', peek(&lex, 1));
    EXPECT_EQ(0u, lex.pos);
}
```

> [!failure] Red
> `97` instead of `98`.

> [!success] Green
> Read the byte at `pos + ahead`. No bounds check yet; the next test asks for one.

```c file:memorymigration/memory/lexer.c
int peek(const Lexer *lex, size_t ahead)
{
    return lex->source[lex->pos + ahead];
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Peek tests)

UTEST(Peek, ReturnsMinusOneAtTheEnd)
{
    Lexer lex = LEXER_OVER("ab");
    lex.pos = 2;
    EXPECT_EQ(-1, peek(&lex, 0));
}
```

> [!failure] Red
> `0` instead of `-1`: `peek` read `source[2]`. The lexer's input is 2 bytes, but the string literal `"ab"` is 3 bytes long, so it read the literal's terminator. That's why this red is a safe assertion and not a crash. With a buffer that really ended at byte 2, it would be a read past the end.

> [!success] Green
> Check the bound before touching the buffer.

```c file:memorymigration/memory/lexer.c
int peek(const Lexer *lex, size_t ahead)
{
    const size_t bytes_remaining = lex->length - lex->pos;
    /* ahead == bytes_remaining is already one past the last byte. */
    if (ahead >= bytes_remaining) {
        return -1;
    }
    return lex->source[lex->pos + ahead];
}
```

`lex->length - lex->pos` can't wrap below zero because `pos <= length` always holds; the comment on `Lexer.pos` in the header records that rule.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Peek tests)

UTEST(Peek, ReturnsMinusOneForALookPastTheEnd)
{
    Lexer lex = LEXER_OVER("ab");
    EXPECT_EQ(-1, peek(&lex, 2));
}
```

It passes. Mutation check: change `>=` to `>` and watch it fail with `0` (the terminator again). Restore it. This is the off-by-one the diagram's third row is about.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Peek tests)

UTEST(Peek, ReturnsHighBytesAsPositiveValues)
{
    Lexer lex = LEXER_OVER("\xFF");
    EXPECT_EQ(255, peek(&lex, 0));
}
```

> [!failure] Red
> `-1` instead of `255`. On MSVC, `char` is signed, so the byte `0xFF` is the `char` value `-1`, exactly the value that means "end of input". If this test passes immediately, plain `char` is unsigned on your target (for example GCC on ARM Linux, or MSVC with [`/J`](https://learn.microsoft.com/en-us/cpp/build/reference/j-default-char-type-is-unsigned)); add the cast anyway, so the code is right on both kinds of target.

> [!success] Green
> Convert through `unsigned char` before widening to `int`. Rerun `Peek.*`.

```c file:memorymigration/memory/lexer.c
    // ... (keep the bounds check)
    const size_t byte_offset = lex->pos + ahead;
    /* char may be signed: byte 0xFF would come back as -1 and look like end of input. */
    return (unsigned char)lex->source[byte_offset];
}
```

Whether plain `char` is signed is up to the implementation ([C99 §6.2.5p15](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)); MSVC makes it signed by default. A `.mem` file is ASCII, but a stray UTF-8 byte or a corrupt file must still never look like end of input.

## 4. `token`: a span from `start` to the cursor

```c file:memorymigration/memory/lexer.h
/* A token of this kind covering [start, lex->pos). */
Token token(const Lexer *lex, TokenKind kind, size_t start);
```

Stub: return a zero-filled token. These tests set `pos` by hand, so `token` is checked without any scanning.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Peek tests)

UTEST(TokenSpan, CoversStartUpToTheCursor)
{
    Lexer lex = LEXER_OVER("hello");
    lex.pos = 4;
    Token t = token(&lex, TOK_IDENTIFIER, 1);
    EXPECT_EQ(TOK_IDENTIFIER, t.kind);
    EXPECT_EQ(1u, t.start);
    EXPECT_EQ(3u, t.length);
}
```

> [!failure] Red
> All three fields are zero.

> [!success] Green
> Fake it: return `{ .kind = TOK_IDENTIFIER, .start = 1, .length = 3 }`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing TokenSpan test)

UTEST(TokenSpan, IsEmptyWhenTheCursorHasNotMoved)
{
    Lexer lex = LEXER_OVER("hello");
    lex.pos = 2;
    Token t = token(&lex, TOK_EOF, 2);
    EXPECT_EQ(TOK_EOF, t.kind);
    EXPECT_EQ(2u, t.start);
    EXPECT_EQ(0u, t.length);
}
```

> [!failure] Red
> The fake's kind, start and length are all wrong for this call.

> [!success] Green
> Rerun `TokenSpan.*`.

```c file:memorymigration/memory/lexer.c
Token token(const Lexer *lex, TokenKind kind, size_t start)
{
    Token t = {
        .kind = kind,
        .start = start,
        .length = lex->pos - start,
    };
    return t;
}
```

**Why a helper for one line?** Every token `lexer_next` returns is "from where I started to where the cursor is now". Computing `pos - start` in one place means no branch can get the length wrong. An empty span (`length = 0`) is exactly what `TOK_EOF` needs.

### Back to `lexer_next`

> [!success] Green (`Lexer.ReturnsEofAfterTheLastToken`)
> Replace the fake with a real look at the cursor.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    const size_t start = lex->pos;
    if (peek(lex, 0) == '*') {
        lex->pos++;
        return token(lex, TOK_STAR, start);
    }
    return token(lex, TOK_EOF, start);
}
```

Rerun `Lexer.*`. Now pin the behavior a parser depends on: asking again at the end gives EOF again, and the cursor doesn't move.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, KeepsReturningEofAtTheEnd)
{
    Lexer lex = LEXER_OVER("*");
    lexer_next(&lex);
    lexer_next(&lex);
    /* ASSERT, not EXPECT: if EOF moved pos past length, stop before the next call reads past the input. */
    ASSERT_EQ(1u, lex.pos);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
    EXPECT_EQ(1u, lex.pos);
}
```

It passes: the EOF branch never touches `pos`. Mutation check: add `lex->pos++;` before the final `return`, watch `ASSERT_EQ` fail with `2` instead of `1`, and remove it. A failed `ASSERT_*` returns from the test immediately (see the assertion macros in the [`utest.h` README](https://github.com/sheredom/utest.h)), which matters here: with `pos = 2` and `length = 1`, `length - pos` in `peek` wraps to a huge number, so a third call would read `source[2]`, one byte past the 2-byte literal `"*"`. Lesson 13's parser loops until it sees `TOK_EOF`; if EOF moved the cursor, the next call would read past the input in the same way.

## 5. Scan a whole word

![lexer_next on "integer*": start is 0; the loop advances pos while the byte can continue a name and stops at 7 on the star without consuming it. The token spans 0 to 7. name_kind sees length 7, so it's an identifier, not the int keyword.](diagrams/lexer-word.svg)

**Predict:** after the word, why is `pos` 7 and not 8? (The loop *looks* at `*` with `peek`, decides it can't continue the word, and stops before consuming it.)

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ScansAWholeWord)
{
    Lexer lex = LEXER_OVER("count");
    Token word = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, word.kind);
    EXPECT_EQ(0u, word.start);
    EXPECT_EQ(5u, word.length);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}
```

> [!failure] Red
> `c` isn't `*`, so `lexer_next` returns EOF at byte 0.

`lexer_next` needs to know which bytes can start a name. That's its own small function:

```c file:memorymigration/memory/lexer.h
int is_name_start(int c);
```

Stub: return `0`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(IsNameStart, AcceptsLettersAndUnderscore)
{
    EXPECT_TRUE(is_name_start('a'));
    EXPECT_TRUE(is_name_start('z'));
    EXPECT_TRUE(is_name_start('A'));
    EXPECT_TRUE(is_name_start('Z'));
    EXPECT_TRUE(is_name_start('_'));
}
```

> [!failure] Red
> All five are rejected.

> [!success] Green
> Fake it: `return 1;`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing IsNameStart test)

UTEST(IsNameStart, RejectsDigitsPunctuationAndEndOfInput)
{
    EXPECT_FALSE(is_name_start('0'));
    EXPECT_FALSE(is_name_start('*'));
    EXPECT_FALSE(is_name_start(' '));
    /* peek returns -1 at the end; it must not count as a letter. */
    EXPECT_FALSE(is_name_start(-1));
}
```

> [!failure] Red
> All four are accepted.

> [!success] Green
> Rerun `IsNameStart.*`.

```c file:memorymigration/memory/lexer.c
int is_name_start(int c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
```

`-1` falls outside every range, so end of input is never a letter. The standard `isalpha` would also work, but it's locale-dependent and undefined for negative values other than `EOF` ([C99 §7.4p1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)); spelling the ranges out keeps the rule exact.

> [!success] Green (`Lexer.ScansAWholeWord`)
> Insert a word branch after `const size_t start = lex->pos;`. Read `c` once, then keep the star branch as `if (c == '*')`.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    const size_t start = lex->pos;
    int c = peek(lex, 0);
    if (is_name_start(c)) {
        /* The first byte already matched, so do-while consumes at least one. */
        do {
            lex->pos++;
            c = peek(lex, 0);
        } while (is_name_start(c));
        return token(lex, TOK_IDENTIFIER, start);
    }
    // ... (keep the star branch, now testing c == '*', and the EOF return)
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, StopsAWordBeforePunctuation)
{
    Lexer lex = LEXER_OVER("integer*");
    Token word = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, word.kind);
    EXPECT_EQ(7u, word.length);
    Token star = lexer_next(&lex);
    EXPECT_EQ(TOK_STAR, star.kind);
    EXPECT_EQ(7u, star.start);
}
```

It passes: `peek` saw `*`, `is_name_start` said no, and the loop stopped with `pos` on the star. That's the diagram, as a test.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, KeepsDigitsInsideAWord)
{
    Lexer lex = LEXER_OVER("_x9*");
    Token word = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, word.kind);
    EXPECT_EQ(3u, word.length);
    EXPECT_EQ(TOK_STAR, lexer_next(&lex).kind);
}
```

> [!failure] Red
> The word stops at `9`: length `2` instead of `3`.

A digit can't *start* a name, but it can continue one. Another small function:

```c file:memorymigration/memory/lexer.h
int is_digit(int c);
```

Stub: return `0`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(IsDigit, AcceptsZeroThroughNine)
{
    EXPECT_TRUE(is_digit('0'));
    EXPECT_TRUE(is_digit('5'));
    EXPECT_TRUE(is_digit('9'));
}
```

> [!failure] Red
> All three are rejected.

> [!success] Green
> Fake it: `return 1;`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing IsDigit test)

UTEST(IsDigit, RejectsItsAsciiNeighborsAndEndOfInput)
{
    /* '/' and ':' sit just below '0' and just above '9' in ASCII. */
    EXPECT_FALSE(is_digit('/'));
    EXPECT_FALSE(is_digit(':'));
    EXPECT_FALSE(is_digit('a'));
    EXPECT_FALSE(is_digit(-1));
}
```

> [!failure] Red
> All four are accepted.

> [!success] Green
> `return c >= '0' && c <= '9';`. C guarantees the digits are contiguous and in order in every character set ([C99 §5.2.1p3](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), so the range test is portable. Rerun `IsDigit.*`.

> [!success] Green (`Lexer.KeepsDigitsInsideAWord`)
> Change the loop condition to `while (is_name_start(c) || is_digit(c))`. Rerun `Lexer.*`.

## 6. Tell keywords from names

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, RecognizesTheIntKeyword)
{
    Lexer lex = LEXER_OVER("int");
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
}
```

> [!failure] Red
> `TOK_IDENTIFIER` instead of `TOK_KW_INT`.

A keyword is a word with a reserved spelling, so the scanner reads it like any word and then asks what it is:

```c file:memorymigration/memory/lexer.h
/* The keyword kind for a whole word, or TOK_IDENTIFIER. */
TokenKind name_kind(const char *text, size_t length);
```

Stub: return `TOK_IDENTIFIER`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(NameKind, RecognizesInt)
{
    EXPECT_EQ(TOK_KW_INT, name_kind("int", 3));
}
```

> [!failure] Red
> `TOK_IDENTIFIER`.

> [!success] Green
> Fake it: `return TOK_KW_INT;`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing NameKind tests)

UTEST(NameKind, TreatsOtherWordsAsIdentifiers)
{
    EXPECT_EQ(TOK_IDENTIFIER, name_kind("count", 5));
}
```

> [!failure] Red
> `count` is reported as `int`.

> [!success] Green
> Compare the spelling. The word isn't NUL-terminated (it's a span inside the source), so use [`memcmp`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/memcmp-wmemcmp), which compares a fixed number of bytes, not `strcmp`.

```c file:memorymigration/memory/lexer.c
TokenKind name_kind(const char *text, size_t length)
{
    (void)length;
    if (memcmp(text, "int", 3) == 0) {
        return TOK_KW_INT;
    }
    return TOK_IDENTIFIER;
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing NameKind tests)

UTEST(NameKind, MatchesOnlyTheWholeWord)
{
    EXPECT_EQ(TOK_IDENTIFIER, name_kind("integer", 7));
}
```

> [!failure] Red
> `integer` starts with `int`, so a three-byte comparison matches.

> [!success] Green
> Require the length too, and check it first: `if (length == 3 && memcmp(text, "int", 3) == 0)`. Remove `(void)length;`. Checking the length first also guarantees `memcmp` never reads past a word shorter than 3 bytes.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing NameKind tests)

UTEST(NameKind, RecognizesExtern)
{
    EXPECT_EQ(TOK_KW_EXTERN, name_kind("extern", 6));
}
```

> [!failure] Red
> `TOK_IDENTIFIER`.

> [!success] Green
> Add the second keyword the same way, before the final `return`. Rerun `NameKind.*`.

```c file:memorymigration/memory/lexer.c
    if (length == 6 && memcmp(text, "extern", 6) == 0) {
        return TOK_KW_EXTERN;
    }
```

> [!success] Green (`Lexer.RecognizesTheIntKeyword`)
> In `lexer_next`, classify the word instead of always returning `TOK_IDENTIFIER`:

```c file:memorymigration/memory/lexer.c
        // ... (keep the do-while)
        /* Classify only after the whole word is consumed: "integer" is not "int" + "eger". */
        return token(lex, name_kind(lex->source + start, lex->pos - start), start);
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ScansAWordThatStartsWithAKeyword)
{
    Lexer lex = LEXER_OVER("integer");
    Token word = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, word.kind);
    EXPECT_EQ(7u, word.length);
}
```

It passes, because classification happens after the loop. Mutation check: imagine checking for `int` *inside* the loop and returning as soon as three bytes match. This test is the one that would catch it.

## 7. Numbers, spaces, and every other byte

![lexer_next's decision chain: skip trivia (error token for an unterminated comment); at end of input return EOF without moving; a name start scans and classifies a word; a digit scans a decimal; anything else consumes one byte and maps it to a punctuation kind or an error token.](diagrams/lexer-next-flow.svg)

The diagram is where `lexer_next` ends up. The next tests build it one branch at a time.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ScansADecimalNumber)
{
    Lexer lex = LEXER_OVER("16;");
    Token number = lexer_next(&lex);
    EXPECT_EQ(TOK_DECIMAL, number.kind);
    EXPECT_EQ(2u, number.length);
}
```

> [!failure] Red
> `1` is neither a name start nor `*`, so the result is EOF.

> [!success] Green
> Add a digit branch after the word branch. `is_digit` is already tested.

```c file:memorymigration/memory/lexer.c
    // ... (keep the word branch)
    if (is_digit(c)) {
        do {
            lex->pos++;
        } while (is_digit(peek(lex, 0)));
        return token(lex, TOK_DECIMAL, start);
    }
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, SkipsSpacesBetweenTokens)
{
    Lexer lex = LEXER_OVER(" int\tcount\n");
    Token keyword = lexer_next(&lex);
    EXPECT_EQ(TOK_KW_INT, keyword.kind);
    EXPECT_EQ(1u, keyword.start);
    Token name = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, name.kind);
    EXPECT_EQ(5u, name.start);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}
```

> [!failure] Red
> The leading space isn't a name, digit or star, so the first call returns EOF at byte 0.

Spaces need a predicate too:

```c file:memorymigration/memory/lexer.h
int is_space(int c);
```

Stub: return `0`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(IsSpace, AcceptsSpaceTabAndLineBreaks)
{
    EXPECT_TRUE(is_space(' '));
    EXPECT_TRUE(is_space('\t'));
    EXPECT_TRUE(is_space('\r'));
    EXPECT_TRUE(is_space('\n'));
}
```

> [!failure] Red
> All four are rejected.

> [!success] Green
> Fake it: `return 1;`.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing IsSpace test)

UTEST(IsSpace, RejectsVisibleBytesAndEndOfInput)
{
    EXPECT_FALSE(is_space('a'));
    EXPECT_FALSE(is_space('*'));
    EXPECT_FALSE(is_space(-1));
}
```

> [!failure] Red
> All three are accepted.

> [!success] Green
> `return c == ' ' || c == '\t' || c == '\r' || c == '\n';`. Rerun `IsSpace.*`. `\r` is listed so Windows line endings (`\r\n`) are skipped as two spaces.

> [!success] Green (`Lexer.SkipsSpacesBetweenTokens`)
> Skip spaces at the very top of `lexer_next`, **before** `start` is recorded, so a token's span never includes the spaces in front of it.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    while (is_space(peek(lex, 0))) {
        lex->pos++;
    }
    const size_t start = lex->pos;
    // ... (keep the rest)
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, AdvancesPastAnUnknownByte)
{
    Lexer lex = LEXER_OVER("@int");
    Token bad = lexer_next(&lex);
    EXPECT_EQ(TOK_ERROR, bad.kind);
    EXPECT_EQ(0u, bad.start);
    EXPECT_EQ(1u, bad.length);
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
}
```

> [!failure] Red
> `@` falls through to the EOF return, at byte 0, and the cursor never moves. A parser looping "until EOF" would stop early here. Worse, any code that loops "until something other than EOF" would never advance.

> [!success] Green
> Replace the star branch and the final EOF return with the shape every byte-level scanner ends with. Return EOF only when there really is no byte left. Otherwise **always consume one byte** and decide what it was.

Insert the EOF check directly below the `int c = peek(lex, 0);` line you already have from §5. Don't declare `c` a second time.

```c file:memorymigration/memory/lexer.c
    // ... (keep the space loop, start, and the existing int c = peek(lex, 0);)
    /* At the end, report EOF without moving, so every later call reports it too. */
    if (c == -1) {
        return token(lex, TOK_EOF, start);
    }
    // ... (keep the word and digit branches)
    /* Every remaining token is one byte, and so is an unknown byte: always make progress. */
    lex->pos++;
    switch (c) {
    case '*': return token(lex, TOK_STAR, start);
    default:  return token(lex, TOK_ERROR, start);
    }
}
```

An error token is still a token: it has a span, so a later error message can point at the exact byte.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, ScansEveryOneBytePunctuation)
{
    Lexer lex = LEXER_OVER("*;,()[]");
    const TokenKind expected[] = {
        TOK_STAR, TOK_SEMICOLON, TOK_COMMA,
        TOK_LPAREN, TOK_RPAREN, TOK_LBRACKET, TOK_RBRACKET, TOK_EOF,
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        /* Name the failing token; MSVC prints this message even though it can't print values. */
        char which[32];
        snprintf(which, sizeof(which), "token %zu", i);
        EXPECT_EQ_MSG(expected[i], lexer_next(&lex).kind, which);
    }
}
```

utest has no `<<` streaming. `EXPECT_EQ_MSG` takes a ready-made string instead, so the loop formats the index into `which` with `snprintf` (the reason for `<stdio.h>` at the top of the file). `%zu` is C99's conversion for `size_t`.

> [!failure] Red
> Every byte after the star is `TOK_ERROR` (kind `1`). Under clang, six failures, one per token, each ending in its message:
>
> ```text
> memorymigration/memory_test/lexer_test.c:304: Failure
>   Expected : (expected[i]) == (lexer_next(&lex).kind)
>     Actual : 7 vs 1
>    Message : token 1
> ```
>
> The last one reads `token 6`. `token 0` (the star) and `token 7` (EOF) pass. Under MSVC, each line is `Failure (Expected == Actual) Message : token 1`, and so on: the message is how you tell the failures apart there.

> [!success] Green
> Add one `case` per byte. This is one rule (one byte, one kind) applied six times, so one green step covers it. Rerun `Lexer.*`.

```c file:memorymigration/memory/lexer.c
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
```

## 8. Comments: `skip_trivia`

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, SkipsALineComment)
{
    Lexer lex = LEXER_OVER("int // note\ncount");
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
    Token name = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, name.kind);
    EXPECT_EQ(12u, name.start);
}
```

> [!failure] Red
> The first `/` is `TOK_ERROR`.

Spaces and comments are both **trivia**: bytes that separate tokens but aren't tokens. Skipping them moves into one function with its own tests. It returns `1` when the cursor is on real input (or the end), and `0` for the one thing it can't skip: a block comment that never closes.

![Two line comments separated by newlines are skipped in two passes of the loop, stopping at x at offset 10. An unterminated block comment from offset 2 produces an error token of length 15.](diagrams/skip-trivia.svg)

**Predict:** after skipping `// a`, the cursor is on a newline. Why doesn't the comment branch consume that newline itself? (The next pass of the loop skips it as an ordinary space, so a comment that ends at end of input needs no special case.)

```c file:memorymigration/memory/lexer.h
/* Skips spaces and comments. Returns 0 and sets *error for an unterminated block comment. */
int skip_trivia(Lexer *lex, Token *error);
```

Stub: cast both parameters to `void` and return `1`. These tests start from `Token error = {0};`: the `0` initializes `kind`, which C accepts for an enum, and every other member is zero-filled ([C99 §6.7.8p21](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). The zero-filled token reads as `TOK_EOF` with length `0`, which is what the unterminated-comment red below shows.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(SkipTrivia, SkipsSpaces)
{
    Lexer lex = LEXER_OVER("  x");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(2u, lex.pos);
}
```

> [!failure] Red
> `pos` stays `0`.

> [!success] Green
> Move the space loop here. (`lexer_next` keeps its own copy until the wiring step.)

```c file:memorymigration/memory/lexer.c
int skip_trivia(Lexer *lex, Token *error)
{
    (void)error;
    while (is_space(peek(lex, 0))) {
        lex->pos++;
    }
    return 1;
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing SkipTrivia tests)

UTEST(SkipTrivia, SkipsALineCommentAndItsNewline)
{
    Lexer lex = LEXER_OVER("// hi\nx");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(6u, lex.pos);
}
```

> [!failure] Red
> `pos` stays `0`: a slash isn't a space.

> [!success] Green
> After the spaces, skip `//` up to (not including) the line break, then skip spaces again to eat it.

```c file:memorymigration/memory/lexer.c
int skip_trivia(Lexer *lex, Token *error)
{
    (void)error;
    while (is_space(peek(lex, 0))) {
        lex->pos++;
    }
    if (peek(lex, 0) == '/' && peek(lex, 1) == '/') {
        lex->pos += 2;
        int c;
        while ((c = peek(lex, 0)) != -1 && c != '\r' && c != '\n') {
            lex->pos++;
        }
    }
    while (is_space(peek(lex, 0))) {
        lex->pos++;
    }
    return 1;
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing SkipTrivia tests)

UTEST(SkipTrivia, SkipsCommentAfterComment)
{
    Lexer lex = LEXER_OVER("// a\n// b\nx");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(10u, lex.pos);
}
```

> [!failure] Red
> `pos` stops at `5`, on the second comment: the code handles exactly one.

> [!success] Green
> Turn the sequence into a loop: spaces, then a comment, then around again, until neither applies.

```c file:memorymigration/memory/lexer.c
int skip_trivia(Lexer *lex, Token *error)
{
    (void)error;
    /* Repeat: a comment can be followed by spaces, and those by another comment. */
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
            /* Stop before the newline; the next pass skips it as a space. */
            while ((c = peek(lex, 0)) != -1 && c != '\r' && c != '\n') {
                lex->pos++;
            }
        } else {
            /* A lone slash isn't trivia: leave it for lexer_next. */
            return 1;
        }
    }
}
```

The `else` arrives with the loop on purpose. Without it, a lone `/` would neither return nor move, and `for (;;)` would spin forever: a hang, not a failed assertion. Pin it:

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing SkipTrivia tests)

UTEST(SkipTrivia, LeavesALoneSlash)
{
    Lexer lex = LEXER_OVER("/x");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(0u, lex.pos);
}

UTEST(SkipTrivia, StopsALineCommentAtTheEndOfInput)
{
    Lexer lex = LEXER_OVER("// end");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(6u, lex.pos);
}
```

Both pass. The second shows why the inner loop tests `c != -1`: a comment on the last line has no newline to stop at.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing SkipTrivia tests)

UTEST(SkipTrivia, SkipsABlockComment)
{
    Lexer lex = LEXER_OVER("/* a */x");
    Token error = {0};
    EXPECT_EQ(1, skip_trivia(&lex, &error));
    EXPECT_EQ(7u, lex.pos);
}
```

> [!failure] Red
> `/*` takes the lone-slash path, and `pos` stays `0`.

> [!success] Green
> Add a block-comment branch before the `else`. It scans for `*/`, then steps past those two bytes. The end-of-input check comes before that step, and returns `0`.

```c file:memorymigration/memory/lexer.c
        } else if (peek(lex, 1) == '*') {
            const size_t start = lex->pos;
            lex->pos += 2;
            /* Stop on the closing star-slash or at the end of input, whichever comes first. */
            for (;;) {
                const int at_end = peek(lex, 0) == -1;
                const int at_close = peek(lex, 0) == '*' && peek(lex, 1) == '/';
                if (at_end || at_close) {
                    break;
                }
                lex->pos++;
            }
            /* Checked before skipping the closing two bytes, so pos never passes length. */
            if (peek(lex, 0) == -1) {
                (void)start;
                return 0;
            }
            lex->pos += 2;
        } else {
```

The end check comes before its own test because the failing run would be worse than a failed assertion. Without it, `pos += 2` at the end of input pushes `pos` past `length`, and `length - pos` in `peek` wraps around to a huge number, so `peek` would read far outside the buffer. The next test pins the check.

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing SkipTrivia tests)

UTEST(SkipTrivia, ReportsAnUnterminatedBlockComment)
{
    Lexer lex = LEXER_OVER("x /* never closed");
    lex.pos = 2;
    Token error = {0};
    EXPECT_EQ(0, skip_trivia(&lex, &error));
    EXPECT_EQ(TOK_ERROR, error.kind);
    EXPECT_EQ(2u, error.start);
    EXPECT_EQ(15u, error.length);
    EXPECT_EQ(17u, lex.pos);
}
```

> [!failure] Red
> It returns `0`, but `error` is still the zero-filled token (`TOK_EOF`, length `0`).

> [!success] Green
> Replace `(void)start;` with `*error = token(lex, TOK_ERROR, start);`, and remove `(void)error;` at the top. Rerun `SkipTrivia.*`. The span runs from the opening `/` to the end of input, so a message can point at where the comment began.

> [!success] Green (`Lexer.SkipsALineComment`)
> In `lexer_next`, replace the space loop with a call to `skip_trivia`. For now, ignore its result.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    Token error;
    skip_trivia(lex, &error);
    const size_t start = lex->pos;
    // ... (keep the rest)
}
```

```c file:memorymigration/memory_test/lexer_test.c
// ... (your existing Lexer tests)

UTEST(Lexer, KeepsWordsSeparateAcrossABlockComment)
{
    Lexer lex = LEXER_OVER("int/**/count;");
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
    Token name = lexer_next(&lex);
    EXPECT_EQ(TOK_IDENTIFIER, name.kind);
    EXPECT_EQ(7u, name.start);
    EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
}

UTEST(Lexer, ReportsAnUnterminatedComment)
{
    Lexer lex = LEXER_OVER("int /* oops");
    EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
    Token bad = lexer_next(&lex);
    EXPECT_EQ(TOK_ERROR, bad.kind);
    EXPECT_EQ(4u, bad.start);
    EXPECT_EQ(7u, bad.length);
    EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}
```

> [!failure] Red
> `KeepsWordsSeparateAcrossABlockComment` passes: `/**/` is skipped in place, so `count` still starts at byte 7. `ReportsAnUnterminatedComment` fails: the second call returns EOF instead of the error.

> [!success] Green
> Return the error when `skip_trivia` reports one. Rerun **every** suite in this lesson.

```c file:memorymigration/memory/lexer.c
Token lexer_next(Lexer *lex)
{
    Token error;
    if (!skip_trivia(lex, &error)) {
        return error;
    }
    // ... (keep the rest)
}
```

After the error, `pos` is at the end of input, so the third call returns EOF. A caller always reaches EOF.

## 9. The finished scanner

Compare your `lexer.c` with this listing. It is this lesson's baseline; if your file still handles `struct` and braces, keep those cases. Run `build.exe` (or `./build`). If a helper test doesn't link (MSVC `LNK2019 unresolved external symbol`, or clang `Undefined symbols`), check that the definition in `lexer.c` is no longer `static` and that `lexer.c` is in `TEST_SOURCES`.

```c file:memorymigration/memory/lexer.c
#include "lexer.h"
#include <string.h>

int peek(const Lexer *lex, size_t ahead)
{
    const size_t bytes_remaining = lex->length - lex->pos;
    /* ahead == bytes_remaining is already one past the last byte. */
    if (ahead >= bytes_remaining) {
        return -1;
    }
    const size_t byte_offset = lex->pos + ahead;
    /* char may be signed: byte 0xFF would come back as -1 and look like end of input. */
    return (unsigned char)lex->source[byte_offset];
}

Token token(const Lexer *lex, TokenKind kind, size_t start)
{
    Token t = {
        .kind = kind,
        .start = start,
        .length = lex->pos - start,
    };
    return t;
}

int is_name_start(int c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

TokenKind name_kind(const char *text, size_t length)
{
    /* Compare the length first: the word isn't NUL-terminated, and "integer" starts with "int". */
    if (length == 3 && memcmp(text, "int", 3) == 0) {
        return TOK_KW_INT;
    }
    if (length == 6 && memcmp(text, "extern", 6) == 0) {
        return TOK_KW_EXTERN;
    }
    return TOK_IDENTIFIER;
}

int is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int skip_trivia(Lexer *lex, Token *error)
{
    /* Repeat: a comment can be followed by spaces, and those by another comment. */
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
            /* Stop before the newline; the next pass skips it as a space. */
            while ((c = peek(lex, 0)) != -1 && c != '\r' && c != '\n') {
                lex->pos++;
            }
        } else if (peek(lex, 1) == '*') {
            const size_t start = lex->pos;
            lex->pos += 2;
            /* Stop on the closing star-slash or at the end of input, whichever comes first. */
            for (;;) {
                const int at_end = peek(lex, 0) == -1;
                const int at_close = peek(lex, 0) == '*' && peek(lex, 1) == '/';
                if (at_end || at_close) {
                    break;
                }
                lex->pos++;
            }
            /* Checked before skipping the closing two bytes, so pos never passes length. */
            if (peek(lex, 0) == -1) {
                *error = token(lex, TOK_ERROR, start);
                return 0;
            }
            lex->pos += 2;
        } else {
            /* A lone slash isn't trivia: leave it for lexer_next. */
            return 1;
        }
    }
}

Token lexer_next(Lexer *lex)
{
    Token error;
    if (!skip_trivia(lex, &error)) {
        return error;
    }
    const size_t start = lex->pos;
    int c = peek(lex, 0);
    /* At the end, report EOF without moving, so every later call reports it too. */
    if (c == -1) {
        return token(lex, TOK_EOF, start);
    }
    if (is_name_start(c)) {
        /* The first byte already matched, so do-while consumes at least one. */
        do {
            lex->pos++;
            c = peek(lex, 0);
        } while (is_name_start(c) || is_digit(c));
        /* Classify only after the whole word is consumed: "integer" is not "int" + "eger". */
        return token(lex, name_kind(lex->source + start, lex->pos - start), start);
    }
    if (is_digit(c)) {
        do {
            lex->pos++;
        } while (is_digit(peek(lex, 0)));
        return token(lex, TOK_DECIMAL, start);
    }
    /* Every remaining token is one byte, and so is an unknown byte: always make progress. */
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

Every `case` returns, and so must `default`. Writing `default: token(lex, TOK_ERROR, start);` without `return` still compiles: control falls out of the `switch` and off the end of `lexer_next`, and using that missing return value is undefined behavior ([C99 §6.9.1p12](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). MSVC only warns ([C4715](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-1-c4715), "not all control paths return a value"); clang warns with `-Wreturn-type`. A test may even pass by luck, with whatever bytes happen to be in the returned `Token`. That really happens: with the `return` missing, `Lexer.AdvancesPastAnUnknownByte` passed under MSVC `/Od` in this lesson's verification and failed under clang with garbage in all three fields.

`build` prints warnings but still exits `0`, so read the compiler output, not just the last test line. To make the build refuse this mistake, add one flag to each branch of `test_compile_command` in `builder.c`: `"/we4715"` after `"/W4"` (the [`/we`](https://learn.microsoft.com/en-us/cpp/build/reference/compiler-option-warning-level) option turns one warning into an error), and `"-Werror=return-type"` after `"-pedantic"`. Then run the bootstrap script. With the `return` deleted, compiling stops at `lexer.c` with `error C4715` or `error: non-void function does not return a value in all control paths`, and `build` prints `build: compiling the tests failed`. This step is optional, and later lessons don't depend on it.

### Run the whole lexer from the command line

`build.exe` runs every test, so its last line counts this lesson's tests together with every earlier lesson's. To check the lexer suite by suite, call the test program once per suite. utest's `--filter` takes a single pattern, where `*` matches any run of characters; it has no Google Test-style list such as `Lexer.*:Peek.*`. A loop runs the eight filters in one command.

On POSIX:

```sh
for s in Lexer Peek TokenSpan IsNameStart IsDigit NameKind IsSpace SkipTrivia; do printf '%s: ' "$s"; out/memory_test "--filter=$s.*" | tail -n 1; done
```

In the Windows command prompt:

```bat
for %s in (Lexer Peek TokenSpan IsNameStart IsDigit NameKind IsSpace SkipTrivia) do @(echo %s: & out\memory_test.exe --filter=%s.* | findstr /c:PASSED /c:FAILED)
```

In a `.bat` file, write `%%s` instead of `%s`. Expected, with exactly this lesson's tests (observed on macOS and on Windows; Windows puts each count on the line after the suite name):

```text
Lexer: [  PASSED  ] 15 tests.
Peek: [  PASSED  ] 5 tests.
TokenSpan: [  PASSED  ] 2 tests.
IsNameStart: [  PASSED  ] 2 tests.
IsDigit: [  PASSED  ] 2 tests.
NameKind: [  PASSED  ] 4 tests.
IsSpace: [  PASSED  ] 2 tests.
SkipTrivia: [  PASSED  ] 7 tests.
```

That's 39 tests, and the full `build.exe` total should be 39 higher than before you started this lesson. If you already added Lesson 13's `Lexer` cases (such as `Lexer.ScansAStructHeaderAndBraces`), `Lexer` is higher by that many. A failing suite also shows its `[  FAILED  ]` lines (on POSIX, only the last one); rerun just that suite, for example `out\memory_test.exe --filter=Peek.*`, to see the failure output. `out\memory_test.exe --list-tests` prints every registered name, one per line, if you want to see which suite a test landed in.

Common failures:

- **A suite has the wrong count.** A test filed under the wrong suite name, such as an `is_digit` test written as `UTEST(IsNameStart, ...)`, still runs, but `--filter=IsDigit.*` skips it without a word, and the full-run total can hide the mistake. Rename the suite in the `UTEST(...)` line to match the function the test calls.
- **`lexer_next` returns garbage for an unknown byte, or warning C4715 or `-Wreturn-type` appears.** Check that `default:` says `return token(lex, TOK_ERROR, start);`, as described above.
- **POSIX prints `no matches found`.** You typed the filter without quotes in zsh. The loop above quotes `"--filter=$s.*"`; keep the quotes when you run one suite by hand too.

**Why the scanner can't get stuck.** Look at the diagram in §7 again. A call that returns anything other than EOF consumes at least one byte. A call that returns EOF may first advance over trailing trivia, but once `pos == length`, further calls return EOF without moving. A loop that calls `lexer_next` on this finite input can therefore stop on EOF (or reject an error token earlier), as the Lesson 13 parser does.

## 10. Predict, then check

Answer each question before opening the answers, then add it as a test and run it.

1. `"_x9*"`: the identifier's start and length, and the star's start.
2. `"int*count"`: how many tokens, including EOF?
3. `"a/b"`: what does the `/` become?
4. `"/* a */ /* b"`: what does the first call to `lexer_next` return?

> [!question]- Answers
> 1. Identifier `[0, 3)`, star at `3`. Digits continue a name but can't start one.
> 2. Four: `TOK_KW_INT`, `TOK_STAR`, `TOK_IDENTIFIER`, `TOK_EOF`. Punctuation ends a word without spaces.
> 3. `TOK_ERROR` with length 1. `skip_trivia` leaves a lone slash alone, and the switch has no case for it.
> 4. `TOK_ERROR` starting at byte 8: the first comment is skipped, then the loop meets the unterminated one.

**What this lesson proved, and what it didn't.** The tests pin the byte spans, error tokens, progress before EOF, and stable cursor at the end. It doesn't know any grammar: `int ;` and `; int` tokenize equally well. Deciding which token sequences are valid is the parser's job.

Next on the main path: [13 · Build the `.mem` code generator](13-c-codegen-tutorial.md). It adds `struct`, `{`, and `}` to this scanner (one keyword, two `case`s) and builds a parser on top of `lexer_next`, test by test. For an optional C-header exercise, see [16 · Build a struct AST and compute field layouts](16-ast-layout-tutorial.md).
