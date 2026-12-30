#include "record.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "platform/platform.h"

static void take(const JSON_Object* from, const RecordField* f, char* record) {
	void* to = record + f->at;
	const char* text;
	switch (f->kind) {
	case RECORD_TEXT:
		text = json_object_get_string(from, f->name);
		snprintf(to, f->size, "%s", text ? text : "");
		break;
	case RECORD_INT:
		*(int*)to = (int)json_object_get_number(from, f->name);
		break;
	case RECORD_TIME:
		*(int64_t*)to = (int64_t)json_object_get_number(from, f->name);
		break;
	case RECORD_BOOL:
		*(bool*)to = json_object_get_boolean(from, f->name) == 1;
		break;
	}
}

static void give(JSON_Object* to, const RecordField* f, const char* record) {
	const void* from = record + f->at;
	switch (f->kind) {
	case RECORD_TEXT:
		json_object_set_string(to, f->name, from);
		break;
	case RECORD_INT:
		json_object_set_number(to, f->name, *(const int*)from);
		break;
	case RECORD_TIME:
		json_object_set_number(to, f->name, (double)*(const int64_t*)from);
		break;
	case RECORD_BOOL:
		json_object_set_boolean(to, f->name, *(const bool*)from);
		break;
	}
}

int Record_read(const char* path, const RecordType* type, void* records, int most) {
	JSON_Value* all = json_parse_file(path);
	const JSON_Array* list = json_value_get_array(all);
	int count = 0;
	for (size_t i = 0; count < most && i < json_array_get_count(list); i++) {
		const JSON_Object* one = json_array_get_object(list, i);
		char* record = (char*)records + type->size * (size_t)count;
		if (!one)
			continue;
		memset(record, 0, type->size);
		for (int k = 0; k < type->field_count; k++)
			take(one, &type->fields[k], record);
		count++;
	}
	json_value_free(all);
	return count;
}

bool Record_writeJson(const char* path, const JSON_Value* all, bool to_keep) {
	static pthread_mutex_t one_writes = PTHREAD_MUTEX_INITIALIZER; /* two threads may want to write the same one */
	char* text = json_serialize_to_string(all);
	pthread_mutex_lock(&one_writes);
	FILE* file = text ? File_begin(path) : NULL;
	if (file)
		(void)fputs(text, file);
	const bool fine = File_end(file, path, to_keep);
	pthread_mutex_unlock(&one_writes);
	json_free_serialized_string(text);
	return fine;
}

bool Record_write(const char* path, const RecordType* type, const void* records, int count, bool to_keep) {
	JSON_Value* all = json_value_init_array();
	for (int i = 0; i < count; i++) {
		JSON_Value* one = json_value_init_object();
		for (int k = 0; k < type->field_count; k++)
			give(json_value_get_object(one), &type->fields[k], (const char*)records + type->size * (size_t)i);
		(void)json_array_append_value(json_value_get_array(all), one);
	}
	const bool fine = Record_writeJson(path, all, to_keep);
	json_value_free(all);
	return fine;
}
