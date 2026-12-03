#ifndef LEXER_H
#define LEXER_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdbool.h>

typedef enum {
	TOK_EOF,
	TOK_ERROR,
	TOK_IDENTIFIER,
	TOK_DECIMAL,
	TOK_KW_INT,
	TOK_KW_EXTERN,
	TOK_KW_STRUCT,
	TOK_STAR,
	TOK_SEMICOLON,
	TOK_COMMA,
	TOK_LPAREN,
	TOK_RPAREN,
	TOK_LBRACKET,
	TOK_RBRACKET,
	TOK_LBRACE,
	TOK_RBRACE,
} TokenKind;

typedef struct {
	TokenKind kind;
	size_t start;
	size_t length;
} Token;

typedef struct {
	const char* source;
	size_t length;
	size_t pos;
} Lexer;

Token lexer_next(Lexer* lex);

int peek(const Lexer* lex, size_t ahead);

Token token(const Lexer* lex, TokenKind kind, size_t start);

bool is_name_start(int c);

bool is_digit(int c);

bool is_space(int c);

bool skip_trivia(Lexer* lex, Token* error);

TokenKind name_kind(const char* text, size_t length);

#ifdef __cplusplus
}
#endif

#endif /* LEXER_H */
