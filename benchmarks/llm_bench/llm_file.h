#ifndef LLM_FILE_H
#define LLM_FILE_H
#include "llm_storage.h"
/* Initialize to {0}. Open/seek/read/close are serialized by its owner.
 * The path must already be mounted. This module never formats or mounts media. */
typedef struct {llm_store store;int fd,opened;} llm_file;
int llm_file_open(llm_file *file,const char *path);
int llm_file_close(llm_file *file);
#endif
