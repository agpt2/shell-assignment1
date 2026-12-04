#ifndef _S3_H_
#define _S3_H_

///See reference for what these libraries provide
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

///Constants for array sizes, defined for clarity and code readability
#define MAX_LINE 1024
#define MAX_ARGS 128
#define MAX_COMMANDS (MAX_LINE / 2)
#define MAX_PROMPT_LEN 256
#define MAX_DIR_LEN (MAX_PROMPT_LEN - 6)


///Enum for readable argument indices (use where required)
enum ArgIndex
{
    ARG_PROGNAME,
    ARG_1,
    ARG_2,
    ARG_3,
};

enum TokenType
{
    TOKEN_WORD,
    TOKEN_REDIRECT_IN,
    TOKEN_REDIRECT_OUT,
    TOKEN_REDIRECT_APPEND
};

///With inline functions, the compiler replaces the function call 
///with the actual function code;
///inline improves speed and readability; meant for short functions (a few lines).
///the static here avoids linker errors from multiple definitions (needed with inline).
static inline void reap()
{
    wait(NULL);
}

///Shell I/O and related functions (add more as appropriate)
void read_command_line(char line[], char lwd[]);
void construct_shell_prompt(char shell_prompt[]);
int parse_command(char line[], char *args[], int *argsc,
                  enum TokenType types[]);

///Child functions (add more as appropriate)
void child(char *args[], int argsc, int input_pipe[], int output_pipe[]);
void child_with_redirection(char *args[], int argsc, enum TokenType types[],
                            int input_pipe[], int output_pipe[]);

///Program launching functions (add more as appropriate)
pid_t launch_program(char *args[], int argsc,
                     int input_pipe[], int output_pipe[]);
int command_with_redirection(char line[]);
pid_t launch_program_with_redirection(char *args[], int argsc,
                                      enum TokenType types[],
                                      int input_pipe[], int output_pipe[]);
int child_with_output_redirected(char *filename, int append);
int child_with_input_redirected(char *filename);

void init_lwd(char lwd[]);
int is_cd(char line[]);
void run_cd(char *args[], int argsc, char lwd[]);

int command_with_pipe(char line[]);
int split_pipeline(char line[], char *commands[], int capacity);
void launch_pipeline(char *commands[], int count);
void execute_command(char line[], char lwd[]);
void run_batch(char line[], char lwd[]);
int is_subshell(char line[]);
char *get_subshell_command(char line[], char **redirections);
extern char shell_path[PATH_MAX];
pid_t launch_subshell(char line[], int input_pipe[], int output_pipe[]);
#endif
