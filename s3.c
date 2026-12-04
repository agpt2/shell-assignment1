#include "s3.h"


//prints the shell prompt
void construct_shell_prompt(char shell_prompt[])
{
    char cwd[MAX_DIR_LEN];

    //if doesnt fetch cwd return an error and just print without current directory
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        strcpy(shell_prompt, "[s3]$ ");
        return;
    }

    //print current working directory and 's3'
    snprintf(shell_prompt, MAX_PROMPT_LEN, "[%s s3]$ ", cwd);
}

///Prints a shell prompt and reads input from the user
void read_command_line(char line[], char lwd[])
{
    // Retain the scaffold's lwd parameter; the prompt gets cwd directly.
    (void)lwd;
    char shell_prompt[MAX_PROMPT_LEN];
    construct_shell_prompt(shell_prompt);
    printf("%s", shell_prompt);
    fflush(stdout);

    ///See man page of fgets(...)
    if (fgets(line, MAX_LINE, stdin) == NULL) {
        if (feof(stdin)) {
            putchar('\n');
            exit(EXIT_SUCCESS);
        }

        perror("fgets failed");
        exit(EXIT_FAILURE);
    }

    char *newline = strchr(line, '\n');

    if (newline != NULL) {
        *newline = '\0';
        return;
    }

    int next = fgetc(stdin);

    if (next != '\n' && next != EOF) {
        while (next != '\n' && next != EOF) {
            next = fgetc(stdin);
        }

        fprintf(stderr, "Input too long: maximum %d bytes\n", MAX_LINE - 1);
        line[0] = '\0';
    }

    if (ferror(stdin)) {
        perror("Reading input failed");
        exit(EXIT_FAILURE);
    }
}

static int backslash_escapes(char quote, char next)
{
    return quote != '\'' &&
           (quote == '\0' || next == '$' || next == '`' ||
            next == '"' || next == '\\' || next == '\n');
}

// Find syntax only outside quotes and groups, validating the whole line first.
static int scan_line(char line[], const char *operators,
                     char **separator, char **group_end)
{
    char quote = '\0';
    int depth = 0;
    char *first_separator = NULL;
    char *first_group_end = NULL;

    for (char *p = line; *p != '\0'; p++) {
        if (*p == '\\' && backslash_escapes(quote, p[1])) {
            if (p[1] == '\0') {
                fprintf(stderr, "Syntax error: trailing backslash\n");
                return -1;
            }
            p++;
            continue;
        }

        if (quote != '\0') {
            if (*p == quote) {
                quote = '\0';
            }
            continue;
        }

        if (*p == '\'' || *p == '"') {
            quote = *p;
        }
        else if (*p == '(') {
            depth++;
        }
        else if (*p == ')') {
            if (depth == 0) {
                fprintf(stderr, "Syntax error: unexpected ')'\n");
                return -1;
            }
            depth--;
            if (depth == 0 && first_group_end == NULL) {
                first_group_end = p;
            }
        }
        else if (*p == '&') {
            fprintf(stderr, "Unsupported operator: '&'\n");
            return -1;
        }
        else if (depth == 0 && first_separator == NULL &&
                 strchr(operators, *p) != NULL) {
            first_separator = p;
        }
    }

    if (quote != '\0') {
        fprintf(stderr, "Syntax error: unterminated quote\n");
        return -1;
    }
    if (depth != 0) {
        fprintf(stderr, "Syntax error: missing closing parenthesis\n");
        return -1;
    }

    if (separator != NULL) {
        *separator = first_separator;
    }
    if (group_end != NULL) {
        *group_end = first_group_end;
    }
    return 0;
}

static enum TokenType redirection_type(char *text)
{
    if (*text == '<') {
        return TOKEN_REDIRECT_IN;
    }
    return text[1] == '>' ? TOKEN_REDIRECT_APPEND : TOKEN_REDIRECT_OUT;
}

static char *redirection_text(enum TokenType type)
{
    if (type == TOKEN_REDIRECT_IN) {
        return "<";
    }
    return type == TOKEN_REDIRECT_APPEND ? ">>" : ">";
}

static int add_token(char *args[], enum TokenType types[], int *argsc,
                     char *text, enum TokenType type)
{
    if (*argsc >= MAX_ARGS - 1) {
        fprintf(stderr, "Too many command tokens: maximum %d\n", MAX_ARGS - 1);
        return -1;
    }
    args[*argsc] = text;
    types[(*argsc)++] = type;
    return 0;
}

int parse_command(char line[], char *args[], int *argsc,
                  enum TokenType types[])
{
    char *read = line;
    char *write = line;
    *argsc = 0;
    args[0] = NULL;

    if (scan_line(line, "", NULL, NULL) == -1) {
        return -1;
    }

    while (*read != '\0') {
        while (isspace((unsigned char)*read)) {
            read++;
        }
        if (*read == '\0') {
            break;
        }

        if (*read == '<' || *read == '>') {
            enum TokenType type = redirection_type(read);
            read += type == TOKEN_REDIRECT_APPEND ? 2 : 1;
            if (add_token(args, types, argsc, redirection_text(type), type) == -1) {
                goto invalid;
            }
            continue;
        }

        char *word = write;
        char quote = '\0';
        int word_started = 0;

        while (*read != '\0') {
            if (quote == '\0' &&
                (isspace((unsigned char)*read) ||
                 strchr("<>();|&", *read) != NULL)) {
                break;
            }

            if (*read == '\\' && backslash_escapes(quote, read[1])) {
                if (read[1] != '\n') {
                    *write++ = read[1];
                    word_started = 1;
                }
                read += 2;
            }
            else if (*read == '\'' || *read == '"') {
                if (quote == '\0') {
                    quote = *read;
                    word_started = 1;
                }
                else if (quote == *read) {
                    quote = '\0';
                }
                else {
                    *write++ = *read;
                    word_started = 1;
                }
                read++;
            }
            else {
                *write++ = *read++;
                word_started = 1;
            }
        }

        if (*read != '\0' && strchr("();|&", *read) != NULL) {
            fprintf(stderr, "Syntax error: unexpected '%c'\n", *read);
            goto invalid;
        }

        // Consume the boundary before a word's terminator can overwrite it.
        enum TokenType boundary = TOKEN_WORD;
        if (*read == '<' || *read == '>') {
            boundary = redirection_type(read);
            read += boundary == TOKEN_REDIRECT_APPEND ? 2 : 1;
        }
        else {
            while (isspace((unsigned char)*read)) {
                read++;
            }
        }

        if (word_started) {
            *write++ = '\0';
            if (add_token(args, types, argsc, word, TOKEN_WORD) == -1) {
                goto invalid;
            }
        }
        if (boundary != TOKEN_WORD &&
            add_token(args, types, argsc,
                      redirection_text(boundary), boundary) == -1) {
            goto invalid;
        }
    }

    args[*argsc] = NULL;
    return 0;

invalid:
    args[0] = NULL;
    *argsc = 0;
    return -1;
}

static void connect_child_pipes(int input_pipe[], int output_pipe[])
{
    if (input_pipe != NULL) {
        if (dup2(input_pipe[0], STDIN_FILENO) == -1) {
            perror("dup2 input");
            _exit(EXIT_FAILURE);
        }
    }

    if (output_pipe != NULL) {
        if (dup2(output_pipe[1], STDOUT_FILENO) == -1) {
            perror("dup2 output");
            _exit(EXIT_FAILURE);
        }
    }

    if (input_pipe != NULL) {
        close(input_pipe[0]);
        if (input_pipe[1] != -1) {
            close(input_pipe[1]);
        }
    }

    if (output_pipe != NULL) {
        close(output_pipe[0]);
        close(output_pipe[1]);
    }
}

///Launch related functions
void child(char *args[], int argsc, int input_pipe[], int output_pipe[])
{
    connect_child_pipes(input_pipe, output_pipe);

    if (argsc == 0) {
        _exit(EXIT_SUCCESS);
    }

    if (strcmp(args[ARG_PROGNAME], "exit") == 0) {
        _exit(EXIT_SUCCESS);
    }
    if (strcmp(args[ARG_PROGNAME], "cd") == 0) {
        char lwd[MAX_DIR_LEN];
        init_lwd(lwd);
        run_cd(args, argsc, lwd);
        _exit(EXIT_SUCCESS);
    }

    execvp(args[ARG_PROGNAME], args);
    perror("execvp failed");
    _exit(EXIT_FAILURE);
}

pid_t launch_program(char *args[], int argsc,
                     int input_pipe[], int output_pipe[])
{
    if (argsc == 0) {
        return 0;
    }

    if (input_pipe == NULL && output_pipe == NULL &&
        strcmp(args[ARG_PROGNAME], "exit") == 0) {
        exit(EXIT_SUCCESS);
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
    }
    else if (pid == 0) {
        child(args, argsc, input_pipe, output_pipe);
        _exit(EXIT_FAILURE);
    }

    return pid;
}

int command_with_redirection(char line[])
{
    char *operator = NULL;
    return scan_line(line, "<>", &operator, NULL) == 0 && operator != NULL;
}

static int validate_redirections(int argsc, enum TokenType types[])
{
    for (int i = 0; i < argsc; i++) {
        if (types[i] == TOKEN_WORD) {
            continue;
        }
        if (i + 1 >= argsc || types[i + 1] != TOKEN_WORD) {
            fprintf(stderr, "Redirection: missing filename\n");
            return -1;
        }
        i++;
    }
    return 0;
}

static int apply_redirections(char *args[], int *argsc, enum TokenType types[])
{
    if (validate_redirections(*argsc, types) == -1) {
        return -1;
    }

    int words = 0;

    for (int i = 0; i < *argsc; i++) {
        if (types[i] == TOKEN_WORD) {
            args[words++] = args[i];
            continue;
        }

        enum TokenType type = types[i];
        char *filename = args[++i];
        int result = type == TOKEN_REDIRECT_IN
                   ? child_with_input_redirected(filename)
                   : child_with_output_redirected(filename,
                                                  type == TOKEN_REDIRECT_APPEND);
        if (result == -1) {
            return -1;
        }
    }

    args[words] = NULL;
    *argsc = words;
    return 0;
}

void child_with_redirection(char *args[], int argsc, enum TokenType types[],
                            int input_pipe[], int output_pipe[])
{
    connect_child_pipes(input_pipe, output_pipe);

    if (apply_redirections(args, &argsc, types) == -1) {
        _exit(EXIT_FAILURE);
    }

    child(args, argsc, NULL, NULL);
}

pid_t launch_program_with_redirection(char *args[], int argsc,
                                      enum TokenType types[],
                                      int input_pipe[], int output_pipe[])
{
    if (argsc == 0 || validate_redirections(argsc, types) == -1) {
        return -1;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
    }
    else if (pid == 0) {
        child_with_redirection(args, argsc, types, input_pipe, output_pipe);
        _exit(EXIT_FAILURE);
    }

    return pid;
}

int child_with_output_redirected(char *filename, int append)
{
    int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    int fd = open(filename, flags, 0666);

    if (fd == -1) {
        perror(filename);
        return -1;
    }

    if (dup2(fd, STDOUT_FILENO) == -1) {
        perror("dup2 failed");
        close(fd);
        return -1;
    }

    if (fd != STDOUT_FILENO) {
        close(fd);
    }

    return 0;
}

int child_with_input_redirected(char *filename)
{
    int fd = open(filename, O_RDONLY);

    if (fd == -1) {
        perror(filename);
        return -1;
    }

    /* Make standard input refer to the file. */
    if (dup2(fd, STDIN_FILENO) == -1) {
        perror("dup2 failed");
        close(fd);
        return -1;
    }

    if (fd != STDIN_FILENO) {
        close(fd);
    }

    return 0;
}

static int program_is(char *args[], int argsc, enum TokenType types[],
                      const char *name)
{
    int i = 0;
    while (i < argsc) {
        if (types[i] == TOKEN_WORD) {
            return strcmp(args[i], name) == 0;
        }
        i += 2;
    }
    return 0;
}

static void execute_builtin(char *args[], int argsc,
                            enum TokenType types[], char lwd[])
{
    fflush(stdout);
    int saved_input = dup(STDIN_FILENO);
    if (saved_input == -1) {
        perror("dup input");
        return;
    }
    int saved_output = dup(STDOUT_FILENO);
    if (saved_output == -1) {
        perror("dup output");
        close(saved_input);
        return;
    }

    if (apply_redirections(args, &argsc, types) == 0 && argsc > 0) {
        if (strcmp(args[ARG_PROGNAME], "exit") == 0) {
            exit(EXIT_SUCCESS);
        }
        run_cd(args, argsc, lwd);
    }

    fflush(stdout);
    if (dup2(saved_input, STDIN_FILENO) == -1) {
        perror("restore input");
    }
    if (dup2(saved_output, STDOUT_FILENO) == -1) {
        perror("restore output");
    }
    close(saved_input);
    close(saved_output);
}

void init_lwd(char lwd[]){
    if (getcwd(lwd, MAX_DIR_LEN) == NULL) {
        perror("getcwd failed");
        exit(EXIT_FAILURE);
    }   
}

int is_cd(char line[])
{
    char *copy = strdup(line);
    if (copy == NULL) {
        perror("strdup");
        return -1;
    }

    char *args[MAX_ARGS];
    enum TokenType types[MAX_ARGS];
    int argsc;
    int result = parse_command(copy, args, &argsc, types);
    if (result == 0) {
        result = program_is(args, argsc, types, "cd");
    }
    free(copy);
    return result;
}


void run_cd(char *args[], int argsc, char lwd[])
{
    char cwd[MAX_DIR_LEN];
    const char *destination;

    if (argsc > 2) {
        fprintf(stderr, "cd: too many arguments\n");
        return;
    }
    //plain cd
    if (argsc == 1) {
        destination = getenv("HOME");  // cd
        if (destination == NULL) {
            fprintf(stderr, "cd: HOME is not set\n");
            return;
        }
    }
    else if (strcmp(args[1], "-") == 0) {
        destination = lwd;              // cd -
    }
    else {
        destination = args[1];          // cd txt, cd .., etc.
    }

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        return;
    }

    if (chdir(destination) == -1) {
        perror("cd");
        return;
    }

    strcpy(lwd, cwd);
}

int command_with_pipe(char line[])
{
    char *separator = NULL;
    return scan_line(line, "|", &separator, NULL) == 0 && separator != NULL;
}
int split_pipeline(char line[], char *commands[], int capacity)
{
    int count = 0;
    char *start = line;

    while (1) {
        char *separator = NULL;
        if (scan_line(start, "|", &separator, NULL) == -1) {
            return -1;
        }

        if (separator != NULL) {
            *separator = '\0';
        }

        if (start[strspn(start, " \t")] == '\0') {
            fprintf(stderr, "Error: Empty command in pipeline\n");
            return -1;
        }

        if (count >= capacity - 1) {
            fprintf(stderr, "Error: Too many commands in pipeline\n");
            return -1;
        }

        commands[count++] = start;

        if (separator == NULL) {
            break;
        }

        start = separator + 1;
    }

    commands[count] = NULL;
    return count;
}

static int parse_subshell(char line[], char *args[], int *argsc,
                          enum TokenType types[])
{
    char *redirections;
    char *command = get_subshell_command(line, &redirections);
    if (command == NULL) {
        return -1;
    }

    char *tail_args[MAX_ARGS];
    enum TokenType tail_types[MAX_ARGS];
    int tail_count;
    if (parse_command(redirections, tail_args, &tail_count, tail_types) == -1 ||
        validate_redirections(tail_count, tail_types) == -1) {
        return -1;
    }
    for (int i = 0; i < tail_count; i += 2) {
        if (tail_types[i] == TOKEN_WORD) {
            fprintf(stderr, "Subshell: unexpected argument after ')'\n");
            return -1;
        }
    }
    if (tail_count > MAX_ARGS - 4) {
        fprintf(stderr, "Subshell: too many redirection tokens\n");
        return -1;
    }

    args[0] = shell_path;
    args[1] = "-c";
    args[2] = command;
    types[0] = types[1] = types[2] = TOKEN_WORD;
    for (int i = 0; i < tail_count; i++) {
        args[i + 3] = tail_args[i];
        types[i + 3] = tail_types[i];
    }
    *argsc = tail_count + 3;
    args[*argsc] = NULL;
    return 0;
}

static int validate_pipeline_stage(char line[])
{
    char *copy = strdup(line);
    if (copy == NULL) {
        perror("strdup");
        return -1;
    }

    char *args[MAX_ARGS];
    enum TokenType types[MAX_ARGS];
    int argsc;
    int result = is_subshell(copy)
               ? parse_subshell(copy, args, &argsc, types)
               : parse_command(copy, args, &argsc, types);
    if (result == 0) {
        result = validate_redirections(argsc, types);
    }
    free(copy);
    return result;
}

void launch_pipeline(char *commands[], int count)
{
    for (int i = 0; i < count; i++) {
        if (validate_pipeline_stage(commands[i]) == -1) {
            return;
        }
    }

    int previous_pipe[2] = {-1, -1};
    int launched = 0;

    for (int i = 0; i < count; i++) {
        int pipefd[2] = {-1, -1};
        int has_next = i < count - 1;

        if (has_next && pipe(pipefd) == -1) {
            perror("pipe");
            break;
        }

        int *input_pipe = previous_pipe[0] == -1 ? NULL : previous_pipe;
        int *output_pipe = has_next ? pipefd : NULL;
        pid_t pid;

        if (is_subshell(commands[i])) {
            pid = launch_subshell(commands[i], input_pipe, output_pipe);
        }
        else {
            char *args[MAX_ARGS];
            enum TokenType types[MAX_ARGS];
            int argsc;
            int redirected = command_with_redirection(commands[i]);

            if (parse_command(commands[i], args, &argsc, types) == -1) {
                pid = -1;
            }
            else if (redirected) {
                pid = launch_program_with_redirection(args, argsc, types,
                                                      input_pipe, output_pipe);
            }
            else {
                pid = launch_program(args, argsc, input_pipe, output_pipe);
            }
        }

        if (pid == -1) {
            if (has_next) {
                close(pipefd[0]);
                close(pipefd[1]);
            }

            break;
        }

        if (pid > 0) {
            launched++;
        }

        if (previous_pipe[0] != -1) {
            close(previous_pipe[0]);
        }

        if (has_next) {
            close(pipefd[1]);
        }

        previous_pipe[0] = pipefd[0];
    }

    if (previous_pipe[0] != -1) {
        close(previous_pipe[0]);
    }

    for (int i = 0; i < launched; i++) {
        reap();
    }
}

void execute_command(char line[], char lwd[])
{
    char *args[MAX_ARGS];
    enum TokenType types[MAX_ARGS];
    int argsc;

    if (scan_line(line, "", NULL, NULL) == -1) {
        return;
    }

    if (command_with_pipe(line)) {
        char *commands[MAX_COMMANDS + 1];
        int count = split_pipeline(line, commands, MAX_COMMANDS + 1);

        if (count == -1) {
            return;
        }

        launch_pipeline(commands, count);
        return;
    }
    if (is_subshell(line)) {
        if (launch_subshell(line, NULL, NULL) > 0) {
            reap();
        }

        return;
    }

    int cd = is_cd(line);
    int redirected = command_with_redirection(line);
    if (cd == -1) {
        return;
    }

    if (cd) {
        if (parse_command(line, args, &argsc, types) == -1) {
            return;
        }
        if (redirected) {
            execute_builtin(args, argsc, types, lwd);
        }
        else {
            run_cd(args, argsc, lwd);
        }
    }
    else if (redirected) {
        if (parse_command(line, args, &argsc, types) == -1) {
            return;
        }
        if (program_is(args, argsc, types, "exit")) {
            execute_builtin(args, argsc, types, lwd);
        }
        else if (launch_program_with_redirection(args, argsc, types,
                                                 NULL, NULL) > 0) {
            reap();
        }
    }
    else {
        if (parse_command(line, args, &argsc, types) == -1) {
            return;
        }
        if (launch_program(args, argsc, NULL, NULL) > 0) {
            reap();
        }
    }
}

void run_batch(char line[], char lwd[])
{
    if (scan_line(line, "", NULL, NULL) == -1) {
        return;
    }

    char *start = line;

    while (1) {
        char *separator = NULL;
        if (scan_line(start, ";", &separator, NULL) == -1) {
            return;
        }

        if (separator != NULL) {
            *separator = '\0';
        }

        execute_command(start, lwd);

        if (separator == NULL) {
            break;
        }

        start = separator + 1;
    }
}

int is_subshell(char line[])
{
    while (isspace((unsigned char)*line)) {
        line++;
    }
    return *line == '(';
}

char *get_subshell_command(char line[], char **redirections)
{
    if (!is_subshell(line)) {
        return NULL;
    }

    char *start = line;
    while (isspace((unsigned char)*start)) {
        start++;
    }
    char *end = NULL;
    if (scan_line(start, "", NULL, &end) == -1) {
        return NULL;
    }

    if (end == NULL) {
        fprintf(stderr, "Subshell: missing closing parenthesis\n");
        return NULL;
    }

    char *after = end + 1;
    while (isspace((unsigned char)*after)) {
        after++;
    }

    if (*after != '\0' && *after != '<' && *after != '>') {
        fprintf(stderr, "Subshell: unexpected text after ')'\n");
        return NULL;
    }

    char *body = start + 1;
    while (body < end && isspace((unsigned char)*body)) {
        body++;
    }
    if (body == end) {
        fprintf(stderr, "Subshell: empty command group\n");
        return NULL;
    }

    if (redirections != NULL) {
        *redirections = after;
    }
    *end = '\0';
    return start + 1;
}
pid_t launch_subshell(char line[], int input_pipe[], int output_pipe[])
{
    char *args[MAX_ARGS];
    enum TokenType types[MAX_ARGS];
    int argsc;
    if (parse_subshell(line, args, &argsc, types) == -1) {
        return -1;
    }

    if (argsc != 3) {
        return launch_program_with_redirection(args, argsc, types,
                                                input_pipe, output_pipe);
    }
    return launch_program(args, 3, input_pipe, output_pipe);
}
