#include "lexer.h"
#include "generate_memory.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>



bool parse_schema(const char* source, size_t length, StructDecl* out)
{
	out->field_count = 1;
	return 1;
}

void parser_init(Parser* p, const char* source, size_t length)
{
	p->lex = (Lexer){
		.source = source,
		.length = length,
		.pos = 0
	};
	p->current = lexer_next(&p->lex);
}

bool take(Parser* p, TokenKind kind, Token* out) {
	
	if (p->current.kind != kind) {
		return false;
	}
	if (out != NULL) {
		*out = p->current;
	}
	p->current = lexer_next(&p->lex);
	return true;
}

bool spelling_is(const char* source, Token t, const char* word)
{
	size_t length = strlen(word);
	return t.length == length && memcmp(source + t.start, word, length) == 0;
}

bool parse_field(Parser* p, FieldDecl* out) {
	return false;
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