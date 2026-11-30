#include "lexer.h"
#include <string.h>

static int peek(const Lexer* lex, size_t ahead)
{
	const size_t bytes_remaining = lex->length - lex->pos;
	if (ahead >= bytes_remaining) {
		return -1;
	}
	const size_t byte_offset = lex->pos + ahead;
	return (unsigned char)lex->source[byte_offset];
}

static int is_space(int c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int is_digit(int c)
{
	return c >= '0' && c <= '9';
}

static int is_name_start(int c) {
	return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static Token token(const Lexer* lex, TokenKind kind, size_t start)
{
	Token t = {
		.kind = kind,
		.start = start,
		.length = lex->pos - start,
	};
	return t;
}

static TokenKind name_kind(const char* text, size_t length)
{
	if (length == 3 && memcmp(text, "int", 3) == 0) {
		return TOK_KW_INT;
	}
	if (length == 6 && memcmp(text, "extern", 6) == 0) {
		return TOK_KW_EXTERN;
	}
	return TOK_IDENTIFIER;
}

Token lexer_next(Lexer* lex)
{
	while (is_space(peek(lex,0))) {
		lex->pos++;
	}

	size_t start = lex->pos;
	int c = peek(lex, 0);
	if (c == -1) {
		return token(lex, TOK_EOF, start);
	}

	if (is_name_start(c)) {
		do {
			++lex->pos;
			c = peek(lex, 0);
		} while (is_name_start(c) || is_digit(c));
		const char* word_start = lex->source + start;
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

	lex->pos++;
	switch (c)
	{
	case'*':return token(lex, TOK_STAR, start);
	case';':return token(lex, TOK_SEMICOLON, start);
	case',':return token(lex, TOK_COMMA, start);
	case'(':return token(lex, TOK_LPAREN, start);
	case')':return token(lex, TOK_RPAREN, start);
	case'[':return token(lex, TOK_LBRACKET, start);
	case']':return token(lex, TOK_RBRACKET, start);
	default:return token(lex, TOK_ERROR, start);
	}
}
