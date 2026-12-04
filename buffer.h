#ifndef BUFFER_H
#define BUFFER_H

#include <stddef.h>

typedef struct ByteView {
	const unsigned char* data;
	size_t length; // initialized bytes
} ByteView;

typedef struct ByteBuffer {
	unsigned char* data;
	size_t capacity; // writable bytes
} ByteBuffer;

typedef struct CharBuffer {
	char* data;
	size_t capacity; // writable char slots, including room for NUL
} CharBuffer;

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BYTE_BUFFER(a) ((ByteBuffer){ .data = (a), .capacity = sizeof(a) })
#define CHAR_BUFFER(a) ((CharBuffer){ .data = (a), .capacity = sizeof(a) })
#define BYTE_VIEW(a) ((ByteView){ .data = (const unsigned char*)(a), .length = sizeof(a) - 1 })

#endif
