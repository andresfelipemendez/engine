#include "lexer.h"
#include "generate_memory.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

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
	FieldDecl fields[32];
} StructDecl;

typedef struct {
	Lexer lex;
	Token current;
} Parser;

static int take(Parser* p, TokenKind kind, Token* out) {
	// keep the unexpected token current so the caller can report its spans
	if (p->current.kind != kind) {
		return 0;
	}
	if (out != NULL) {
		*out = p->current;
	}
	p->current = lexer_next(&p->lex);
	return 1;
}

static int spelling_is(const char* source, Token t, const char* word)
{
	size_t length = strlen(word);
	return t.length == length && memcmp(source + t.start, word, length) == 0;
}

static int parse_field(Parser* p, FieldDecl* out) {
	Token type = p->current;
	if (type.kind != TOK_IDENTIFIER) {
		return 0;
	}

	if (spelling_is(p->lex.source, type, "i32")) {
		out->type = SCHEMA_I32;
	} else if (spelling_is(p->lex.source, type, "u32")) {
		out->type = SCHEMA_U32;
	}
	else {
		return 0;
	}

	take(p, TOK_IDENTIFIER, NULL);
	return take(p, TOK_IDENTIFIER, &out->name);
}

static int parse_struct(Parser* p, StructDecl* out) {
	out->field_count = 0;
	if (!take(p, TOK_KW_STRUCT, NULL) ||
		!take(p, TOK_IDENTIFIER, &out->name) ||
		!take(p, TOK_LBRACE, NULL)) {
		return 0;
	}

	while (p->current.kind!=TOK_RBRACE)
	{
		if(p->current.kind==TOK_EOF||out->field_count==32){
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

static int parse_schema(const char* source, size_t length, StructDecl* out)
{
	Parser p = { 0 };
	p.lex = (Lexer){
		.source = source,
		.length = length,
		.pos = 0,
	};
	p.current = lexer_next(&p.lex);
	return parse_struct(&p, out) && p.current.kind == TOK_EOF;
}

int schema_field_count(const char* source, size_t length) {
	StructDecl decl;
	return parse_schema(source, length, &decl) ? (int)decl.field_count : -1;
}

static const struct {
	const char* c_type;
	const char* storage_kind;
} schema_types[] = {
	[SCHEMA_I32] = {
		.c_type = "int32_t",
		.storage_kind = "STORAGE_I32"
	},
	[SCHEMA_U32] = {
		.c_type="uint32_t",
		.storage_kind="STORAGE_U32"
	}
};

static void emit_struct(FILE* out, const char* source, const StructDecl* decl) {
	fputs("typedef struct {\n", out);
	for (size_t i = 0; i < decl->field_count; ++i) {
		FieldDecl field = decl->fields[i];
		fprintf(out, "\t%s %.*s;\n", schema_types[field.type].c_type,
			(int)field.name.length, source + field.name.start);
	}
	fprintf(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
}