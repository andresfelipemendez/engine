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
}