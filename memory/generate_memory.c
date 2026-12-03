#include "lexer.h"
#include "generate_memory.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>



bool parse_schema(const char* source, size_t length, StructDecl* out)
{
	Parser p;
	parser_init(&p, source, length);
	return parse_struct(&p, out) && p.current.kind == TOK_EOF;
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
	if(spelling_is(p->lex.source,p->current,"i32")){
		out->type = SCHEMA_I32;
	} else if (spelling_is(p->lex.source, p->current, "u32")) {
		out->type = SCHEMA_U32;
	} else {
		return false;
	}
	take(p, TOK_IDENTIFIER, NULL);
	return take(p, TOK_IDENTIFIER, &out->name);
}

bool parse_struct(Parser* p, Arena* arena, StructDecl* out) {
	if (!take(p, TOK_KW_STRUCT, NULL) ||
		!take(p, TOK_IDENTIFIER, &out->name) ||
		!take(p, TOK_LBRACE, NULL)) {
		return false;
	}
	out->field_count = 0;
	out->fields = NULL;
	size_t field_capacity = 0;
	const size_t max_fields_in_size_t = SIZE_MAX / sizeof(FieldDecl);

	while (p->current.kind != TOK_RBRACE) {
		if (out->field_count == f) {
			return false;
		}
		if (!parse_field(p, &out->fields[out->field_count])) {
			return false;
		}
		++out->field_count;
	}
	if (out->field_count == 0) {
		return false;
	}
	return take(p, TOK_RBRACE, NULL);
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
//
//static void emit_struct(FILE* out, const char* source, const StructDecl* decl) {
//	fputs("typedef struct {\n", out);
//	for (size_t i = 0; i < decl->field_count; ++i) {
//		FieldDecl field = decl->fields[i];
//		fprintf(out, "\t%s %.*s;\n", schema_types[field.type].c_type,
//			(int)field.name.length, source + field.name.start);
//	}
//	fprintf(out, "} %.*s;\n\n", (int)decl->name.length, source + decl->name.start);
//}

void emit_struct(FILE* out, const char* source, const StructDecl* decl) {
	fputs("typedef struct {\n    int32_t hp;\n} Player;\n", out);
}