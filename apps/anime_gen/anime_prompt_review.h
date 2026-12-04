#ifndef ANIME_PROMPT_REVIEW_H
#define ANIME_PROMPT_REVIEW_H

#define ANIME_SUBJECT_BYTES 512
#define ANIME_REVIEW_BYTES 1024

void anime_prompt_review_open(unsigned model,unsigned style,const char *summary,
                              int (*prepare)(unsigned style,unsigned exclude,int keep_style),
                              int (*draw)(const char *prompt));
void anime_prompt_review_result(int status,const char *prompt,unsigned unmapped,unsigned style);
int anime_prompt_english(const char *prompt);

#endif
