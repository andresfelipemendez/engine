#include "pch.h"
extern "C" {
#include "lexer.h"
}

TEST(Lexer, ConsumesOneStarThenStops)
{
	const char text[] = "*";
	Lexer lex = {
		.source = text,
		.length = sizeof(text) - 1,
		.pos = 0,
	};
	Token star = lexer_next(&lex);
	EXPECT_EQ(TOK_STAR, star.kind);
	EXPECT_EQ(0u, star.start);
	EXPECT_EQ(1u, star.length);
	EXPECT_EQ(TOK_EOF, lexer_next(&lex).kind);
}

TEST(Lexer, StopsAIdentifierBeforeTheStart)
{
	const char text[] = "integer*";
	Lexer lex = {
		.source = text,
		.length = sizeof(text) - 1,
		.pos = 0
	};
	Token word = lexer_next(&lex);
	EXPECT_EQ(TOK_IDENTIFIER, word.kind);
	EXPECT_EQ(7u, word.length);
	EXPECT_EQ(TOK_STAR, lexer_next(&lex).kind);
	
}