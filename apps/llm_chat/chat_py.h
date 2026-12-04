#ifndef CHAT_PY_H
#define CHAT_PY_H
#include <stdint.h>
#define CHAT_PY_PAGE_SIZE 5U
void chat_py_reset(void);
int chat_py_push_digit(char digit);
void chat_py_backspace(void);
int chat_py_next_page(void);
int chat_py_prev_page(void);
uint32_t chat_py_page_count(void);
uint32_t chat_py_page(void);
uint32_t chat_py_candidate_count(void);
const char *chat_py_candidate(uint32_t i);
const char *chat_py_spelling(uint32_t i);
/* Remember a choice in RAM and clear composition. Read candidate BEFORE this. */
void chat_py_select(uint32_t i);
const char *chat_py_digits(void);
int chat_py_selftest(void);
#endif
