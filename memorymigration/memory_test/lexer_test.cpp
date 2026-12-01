#include "pch.h"
#include "lexer.h"

#define LEX(text) { .source = (text), .length = sizeof(text) - 1, .pos = 0 }

TEST(Lexer, ScansAStar) {
	Lexer lex = LEX("*");
	Token star = lexer_next(&lex);
	EXPECT_EQ(TOK_STAR, star.kind);
	EXPECT_EQ(0u, star.start);
	EXPECT_EQ(1u, star.length);
}

TEST(Lexer, ReturnsEofAfterTheLastToken) {
	Lexer lex = LEX("*");
	lexer_next(&lex);
	Token end = lexer_next(&lex);
	EXPECT_EQ(TOK_EOF, end.kind);
	EXPECT_EQ(1u, end.start);
	EXPECT_EQ(0u, end.length);
}

TEST(Lexer, ScansAWholeWord)
{
	Lexer lex = LEX("count");
	Token word = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
	EXPECT_EQ(0u, word.start);
	EXPECT_EQ(5u, word.length);
	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}

TEST(Lexer, StopsAWordBeforePunctuation)
{
	Lexer lex = LEX("integer*");
	Token word = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
	EXPECT_EQ(7u, word.length);
	Token star = lexer_next(&lex);
	EXPECT_EQ(TOK_STAR, star.kind);
	EXPECT_EQ(7u, star.start);
}

TEST(Lexer, KeepsDigitsInsideAWord)
{
	Lexer lex = LEX("_x9*");
	Token word = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
	EXPECT_EQ(3u, word.length);
	EXPECT_EQ(TOK_STAR, lexer_next(&lex).kind);
}

TEST(Lexer, RecognizesTheIntKeyword)
{
	Lexer lex = LEX("int");
	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
}

TEST(Lexer, ScansAWordThatStartsWithAKeyword)
{
	Lexer lex = LEX("integer");
	Token word = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
	EXPECT_EQ(7u, word.length);
}

TEST(Lexer, ScansADecimalNumer) {
	Lexer lex = LEX("16;");
	Token number = lexer_next(&lex);
	EXPECT_EQ(TOK_DECIMAL, number.kind);
	EXPECT_EQ(2u, number.length);
}

TEST(Lexer, SkipsSpacesBetweenTokens) {
	Lexer lex = LEX(" int\tcount\n");
	Token kewyword = lexer_next(&lex);
	EXPECT_EQ(TOK_KW_INT, kewyword.kind);
	EXPECT_EQ(1u, kewyword.start);
	Token name = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, name.kind);
	EXPECT_EQ(5u, name.start);
	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}

TEST(Lexer, AdvancesPastUnknownByte) {
	Lexer lex = LEX("@int");
	Token bad = lexer_next(&lex);
	EXPECT_EQ(TOK_ERROR, bad.kind);
	EXPECT_EQ(0u, bad.start);
	EXPECT_EQ(1u, bad.length);
	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
}

TEST(Lexer, ScansEveryOneBytePunctuation) {
	Lexer lex = LEX("*;,()[]{}");
	const TokenKind expected[] = {
		TOK_STAR,
		TOK_SEMICOLON,
		TOK_COMMA,
		TOK_LPAREN,
		TOK_RPAREN,
		TOK_LBRACKET,
		TOK_RBRACKET,
		TOK_LBRACE,
		TOK_RBRACE,
		TOK_EOF
	};
	for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
		EXPECT_EQ(expected[i], lexer_next(&lex).kind);
	}
}

TEST(Lexer, SkipsAlineComment) {
	Lexer lex = LEX("int // note\ncount");
	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
	Token name = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, name.kind);
	EXPECT_EQ(12u, name.start);
}

TEST(Lexer, KeepsWordsSeparatedAcrossABlockComment) {
	Lexer lex = LEX("int/**/count;");
	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
	Token name = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, name.kind);
	EXPECT_EQ(7u, name.start);
	EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
}

TEST(Lexer, ReportsAnUnterminatedComment) {
	Lexer lex = LEX("int /* oops");
	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
	Token bad = lexer_next(&lex);
	EXPECT_EQ(TOK_ERROR, bad.kind);
	EXPECT_EQ(4u, bad.start);
	EXPECT_EQ(7u, bad.length);
	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}

TEST(NameKind, RecognizesInt) {
	EXPECT_EQ(TOK_KW_INT, name_kind("int", 3));
}


TEST(NameKind, MatchesOnlyTheWholeWord) {
	EXPECT_EQ(TOK_IDENTIFIER, name_kind("integer", 7));
}

TEST(NameKind, TreatsOtherWordsAsIdentifiers) {
	EXPECT_EQ(TOK_IDENTIFIER, name_kind("count", 5));
}

TEST(NameKind, RecognizesExtern) {
	EXPECT_EQ(TOK_KW_EXTERN, name_kind("extern", 6));
}

TEST(Peek, ReadsTheByteAtTheCursor) {
	Lexer lex = LEX("ab");
	EXPECT_EQ('a', peek(&lex, 0));
}

TEST(Peek, LooksAheadWithoutMoving) {
	Lexer lex = LEX("ab");
	EXPECT_EQ('b', peek(&lex, 1));
	EXPECT_EQ(0, lex.pos);
}

TEST(Peek, ReturnMinusOneAtTheEnd) {
	Lexer lex = LEX("ab");
	lex.pos = 2;
	EXPECT_EQ(-1, peek(&lex, 0));
}

TEST(Peek, ReturnsHighBytesAsPositiveValues) {
	Lexer lex = LEX("\xFF");
	EXPECT_EQ(255, peek(&lex, 0));
}

TEST(TokenSpan, CoversStartUpToTheCursor) {
	Lexer lex = LEX("hello");
	lex.pos = 4;
	Token t = token(&lex, TOK_IDENTIFIER, 1);
	EXPECT_EQ(TOK_IDENTIFIER,t.kind);
	EXPECT_EQ(1u, t.start);
	EXPECT_EQ(3u, t.length);
}

TEST(IsNameStart, AcceptsLettersAndUnderscore) {
	for (char c = 'a'; c <= 'z'; c++) {
		EXPECT_TRUE(is_name_start(c));
	}
	for (char c = 'A'; c <= 'Z'; c++) {
		EXPECT_TRUE(is_name_start(c));
	}
	EXPECT_TRUE(is_name_start('_'));
}

TEST(IsNameStart, RejectsDigitsPunctuationAndEndofInput) {
	EXPECT_FALSE(is_name_start('0'));
	EXPECT_FALSE(is_name_start('*'));
	EXPECT_FALSE(is_name_start(' '));
	EXPECT_FALSE(is_name_start(-1));
}

TEST(IsDigit, AcceptsZeroThroughNine) {
	for (char c = '0'; c <= '9'; c++) {
		EXPECT_TRUE(is_digit(c));
	}
}

TEST(IsNameStart, RejectsItsAsciiNeighborsAndEndOfInput) {
	EXPECT_FALSE(is_digit('/'));
	EXPECT_FALSE(is_digit(':'));
	EXPECT_FALSE(is_digit('a'));
	EXPECT_FALSE(is_digit(-1));
}

TEST(IsSpace, AcceptsSpaceTabAndLineBreaks) {
	EXPECT_TRUE(is_space(' '));
	EXPECT_TRUE(is_space('\t'));
	EXPECT_TRUE(is_space('\r'));
	EXPECT_TRUE(is_space('\n'));
}

TEST(IsNameStart, RejectsVisibleBytesAndEndOfInput) {
	EXPECT_FALSE(is_space('/'));
	EXPECT_FALSE(is_space(':'));
	EXPECT_FALSE(is_space('a'));
	EXPECT_FALSE(is_space('*'));
	EXPECT_FALSE(is_space(-1));
}

TEST(SkipTrivia, SkipSpaces) {
	Lexer lex = LEX("   x");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(3u, lex.pos);
}

TEST(SkipTrivia, SkipALineCommentAndItsNewLine) {
	Lexer lex = LEX("// hi\nx");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(6u, lex.pos);
}

TEST(SkipTrivia, SkipACommentAfterComment) {
	Lexer lex = LEX("// a\n// b\nx");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(10u, lex.pos);
}

TEST(SkipTrivia, LeavesALoneSlash) {
	Lexer lex = LEX("/x");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(0u, lex.pos);
}

TEST(SkipTrivia, StopsALineCommentAtTheEndOfInput) {
	Lexer lex = LEX("// end");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(6u, lex.pos);
}

TEST(SkipTrivia, SkipsABlockComment) {
	Lexer lex = LEX("/* a */x");
	Token error = {};
	EXPECT_TRUE(skip_trivia(&lex, &error));
	EXPECT_EQ(7u, lex.pos);
}

TEST(SkipTrivia, ReportsAnUnterminatedBlockComment) {
	Lexer lex = LEX("x /* never closed");
	lex.pos = 2;
	Token error = {};
	EXPECT_FALSE(skip_trivia(&lex, &error));
	EXPECT_EQ(TOK_ERROR, error.kind);
	EXPECT_EQ(2u, error.start);
	EXPECT_EQ(15u, error.length);
	EXPECT_EQ(17u, lex.pos);
}

//TEST(Lexer, ConsumesOneStarThenStops)
//{
//	const char text[] = "*";
//	Lexer lex = {
//		.source = text,
//		.length = sizeof(text) - 1,
//		.pos = 0,
//	};
//	Token star = lexer_next(&lex);
//	EXPECT_EQ(TOK_STAR, star.kind);
//	EXPECT_EQ(0u, star.start);
//	EXPECT_EQ(1u, star.length);
//	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
//}
//
//TEST(Lexer, StopsAIdentifierBeforeTheStart)
//{
//	const char text[] = "integer*";
//	Lexer lex = {
//		.source = text,
//		.length = sizeof(text) - 1,
//		.pos = 0
//	};
//	Token word = lexer_next(&lex);
//	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
//	EXPECT_EQ(7u, word.length);
//	EXPECT_EQ(TOK_STAR, lexer_next(&lex).kind);
//}
//
//TEST(Lexer, AdvancesPastUnknonByte)
//{
//	const char text[] = "@ 16;";
//	Lexer lex = {
//		.source = text,
//		.length = sizeof(text) - 1,
//		.pos = 0
//	};
//	
//	EXPECT_EQ(TOK_ERROR, lexer_next(&lex).kind);
//	Token number = lexer_next(&lex);
//	EXPECT_EQ(TOK_DECIMAL, number.kind);
//	EXPECT_EQ(2u, number.start);
//	EXPECT_EQ(2u, number.length);
//	EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
//	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
//}
//
//TEST(Lexer, KeepsordsSeparateAcrossAComment)
//{
//	const char text[] = "int/**/count;";
//	Lexer lex = {
//		.source = text,
//		.length = sizeof(text) - 1,
//		.pos = 0
//	};
//	
//	EXPECT_EQ(TOK_KW_INT, lexer_next(&lex).kind);
//	Token name = lexer_next(&lex);
//	EXPECT_EQ(TOK_IDENTIFIER, name.kind);
//	EXPECT_EQ(7u, name.start);
//	EXPECT_EQ(TOK_SEMICOLON, lexer_next(&lex).kind);
//}