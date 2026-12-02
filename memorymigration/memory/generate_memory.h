#ifndef GENERATE_MEMORY_H
#define GENERATE_MEMORY_H

#include <stddef.h>
#include <stdio.h>
#include <stdbool.h>
#include "lexer.h"
#include "arena.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCHEMA_MAX_FIELDS 32

typedef enum {
	SCHEMA_I32,
	SCHEMA_U32
} SchemaType;

typedef struct {
	SchemaType type;
	Token name;
} FieldDecl;

typedef struct {
	Token name;
	size_t field_count;
	FieldDecl* fields;
} StructDecl;

typedef struct {
	Lexer lex;
	Token current;
} Parser;


bool parse_schema(const char* source, size_t length, StructDecl* out);

void parser_init(Parser* p, const char* source, size_t length);

bool take(Parser* p, TokenKind kind, Token* out);

bool spelling_is(const char* source, Token t, const char* word);

bool parse_field(Parser* p, FieldDecl* out);

bool parse_struct(Parser* p, Arena* arena, StructDecl* out);

void emit_struct(FILE* out, const char* source, const StructDecl* decl);
#ifdef __cplusplus
}
#endif

#endif // !GENERATE_MEMORY_H