#ifndef RECORD_H
#define RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "parson/parson.h"

/* Lists of things on the card, as JSON: a file is an array of objects, and a table says which field of a struct is which
 * of theirs. What is not in the file is 0. */
typedef enum { RECORD_TEXT,
			   RECORD_INT,
			   RECORD_TIME /* int64_t */,
			   RECORD_BOOL } RecordKind;
typedef struct {
	const char* name;
	RecordKind kind;
	size_t at, size;
} RecordField;
#define RECORD_FIELD(name, kind, type, field) {name, kind, offsetof(type, field), sizeof(((type*)0)->field)}

typedef struct {
	const RecordField* fields;
	int field_count;
	size_t size; /* of the struct */
} RecordType;
#define RECORD_TYPE(type, fields) {fields, sizeof(fields) / sizeof(fields[0]), sizeof(type)}

/* How many there are in it, at most `most`; 0 without a file, or when it is no such list */
int Record_read(const char* path, const RecordType* type, void* records, int most);
/* All of them in place of what was there; `to_keep` as with File_end */
bool Record_write(const char* path, const RecordType* type, const void* records, int count, bool to_keep);
/* For what is no such list */
bool Record_writeJson(const char* path, const JSON_Value* all, bool to_keep);

#endif
