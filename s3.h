#ifndef _S3_H_
#define _S3_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <limits.h>
#include <ctype.h>
#include <errno.h>

#define MAX_LINE 1024
#define MAX_ARGS 128
#define MAX_COMMANDS (MAX_LINE / 2)
#define MAX_PROMPT_LEN 256
#define MAX_DIR_LEN PATH_MAX

void read_command_line(char line[]);
void init_previous_dir(char previous_dir[]);
int run_batch(char line[], char previous_dir[]);
extern char shell_path[PATH_MAX];

#endif
