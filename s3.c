#include "s3.h"
#include <glob.h>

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

static int child_with_output_redirected(char *filename, int append);
static int child_with_input_redirected(char *filename);
static int run_cd(char *args[], int argsc, char previous_dir[]);
static int is_subshell(char line[]);
static char *get_subshell_command(char line[], char **redirections);

static int reap(pid_t pid)
{
    if (pid <= 0) {
        return pid == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    int status;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) {
            perror("waitpid");
            return EXIT_FAILURE;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return EXIT_FAILURE;
}

static void construct_shell_prompt(char shell_prompt[])
{
    char cwd[MAX_DIR_LEN];

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        strcpy(shell_prompt, "[s3]$ ");
        return;
    }

    int max_display_path = MAX_PROMPT_LEN - sizeof("[ s3]$ ");
    snprintf(shell_prompt, MAX_PROMPT_LEN, "[%.*s s3]$ ", max_display_path, cwd);
}

void read_command_line(char line[])
{
    char shell_prompt[MAX_PROMPT_LEN];
    construct_shell_prompt(shell_prompt);
    printf("%s", shell_prompt);
    fflush(stdout);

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

    // A full buffer may hold an exact-length line. Check the next byte before discarding it.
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

// Count top-level separators and store as many positions as fit.
static int scan_line(char line[], const char *operators,
                     char *separators[], int separator_capacity, char **group_end)
{
    char quote = '\0';
    int depth = 0;
    int separator_count = 0;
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
        else if (depth == 0 && strchr(operators, *p) != NULL) {
            if (separator_count < separator_capacity) {
                separators[separator_count] = p;
            }
            separator_count++;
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

    if (group_end != NULL) {
        *group_end = first_group_end;
    }
    return separator_count;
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

// Ordinary arguments point into the input buffer. Keep copies of glob matches until launch.
struct MatchedPaths {
    char *names[MAX_ARGS];
    int count;
};

static void free_matched_paths(struct MatchedPaths *paths)
{
    for (int i = 0; i < paths->count; i++) {
        free(paths->names[i]);
    }
}

static int add_matches(const char *pattern, char *word, char *args[],
                       enum TokenType types[], int *argsc, struct MatchedPaths *paths)
{
    glob_t matches = {0};
    int result = glob(pattern, 0, NULL, &matches);
    if (result == GLOB_NOMATCH) {
        globfree(&matches);
        return add_token(args, types, argsc, word, TOKEN_WORD);
    }
    if (result != 0) {
        fprintf(stderr, "Could not expand pattern: %s\n", word);
        globfree(&matches);
        return -1;
    }
    if (matches.gl_pathc > (size_t)(MAX_ARGS - 1 - *argsc)) {
        fprintf(stderr, "Too many command tokens after globbing: maximum %d\n", MAX_ARGS - 1);
        globfree(&matches);
        return -1;
    }

    for (size_t i = 0; i < matches.gl_pathc; i++) {
        char *name = strdup(matches.gl_pathv[i]);
        if (name == NULL) {
            perror("strdup");
            globfree(&matches);
            return -1;
        }
        paths->names[paths->count++] = name;
        add_token(args, types, argsc, name, TOKEN_WORD);
    }
    globfree(&matches);
    return 0;
}

struct ParsedWord {
    char *text;  // NULL when only a backslash-newline was consumed.
    int has_wildcard;
};

static struct ParsedWord read_word(char **input, char **output, char *pattern)
{
    char *read = *input;
    char *write = *output;
    char *start = write;
    struct ParsedWord word = {0};
    char *pattern_end = pattern;
    char quote = '\0';

    while (*read != '\0') {
        if (quote == '\0' &&
            (isspace((unsigned char)*read) ||
             strchr("<>();|&", *read) != NULL)) {
            break;
        }

        char c = *read++;
        int literal = quote != '\0';
        if (c == '\\' && backslash_escapes(quote, *read)) {
            c = *read++;
            if (c == '\n') {
                continue;
            }
            literal = 1;
        }
        else if ((c == '\'' || c == '"') && (quote == '\0' || quote == c)) {
            quote = quote == '\0' ? c : '\0';
            word.text = start;
            continue;
        }

        *write++ = c;
        word.text = start;
        if (pattern != NULL) {
            if (literal && strchr("\\*?[]-!^", c) != NULL) {
                *pattern_end++ = '\\';
            }
            if (!literal && strchr("*?[", c) != NULL) {
                word.has_wildcard = 1;
            }
            *pattern_end++ = c;
        }
    }

    if (pattern != NULL) {
        *pattern_end = '\0';
    }
    *input = read;
    *output = write;
    return word;
}

static int parse_words(char line[], char *args[], int *argsc,
                       enum TokenType types[], struct MatchedPaths *paths)
{
    char *read = line;
    char *write = line;
    *argsc = 0;
    args[0] = NULL;

    if (scan_line(line, "", NULL, 0, NULL) == -1) {
        return -1;
    }

    // Reuse one pattern buffer. A literal character may need a preceding backslash.
    char *pattern = NULL;
    if (paths != NULL && strpbrk(line, "*?[") != NULL) {
        pattern = malloc(2 * strlen(line) + 1);
        if (pattern == NULL) {
            perror("malloc");
            return -1;
        }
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

        struct ParsedWord word = read_word(&read, &write, pattern);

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

        if (word.text != NULL) {
            *write++ = '\0';
            int filename = *argsc > 0 && types[*argsc - 1] != TOKEN_WORD;
            if (word.has_wildcard && !filename) {
                if (add_matches(pattern, word.text, args, types, argsc, paths) == -1) {
                    goto invalid;
                }
            }
            else if (add_token(args, types, argsc, word.text, TOKEN_WORD) == -1) {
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
    free(pattern);
    return 0;

invalid:
    free(pattern);
    args[0] = NULL;
    *argsc = 0;
    return -1;
}

static int parse_command(char line[], char *args[], int *argsc, enum TokenType types[])
{
    return parse_words(line, args, argsc, types, NULL);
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

static int command_with_redirection(char line[])
{
    return scan_line(line, "<>", NULL, 0, NULL) > 0;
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

// Command preparation has already validated the redirection syntax.
static int apply_redirections(char *args[], int *argsc, enum TokenType types[])
{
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

static void child(char *args[], int argsc, enum TokenType types[],
           int input_pipe[], int output_pipe[])
{
    // An explicit redirection takes precedence over the pipe at that end.
    connect_child_pipes(input_pipe, output_pipe);
    if (types != NULL && apply_redirections(args, &argsc, types) == -1) {
        _exit(EXIT_FAILURE);
    }

    if (argsc == 0) {
        _exit(EXIT_SUCCESS);
    }

    if (strcmp(args[ARG_PROGNAME], "exit") == 0) {
        _exit(EXIT_SUCCESS);
    }
    if (strcmp(args[ARG_PROGNAME], "cd") == 0) {
        char previous_dir[MAX_DIR_LEN];
        init_previous_dir(previous_dir);
        _exit(run_cd(args, argsc, previous_dir));
    }

    execvp(args[ARG_PROGNAME], args);
    int error = errno;
    perror("execvp failed");
    _exit(error == ENOENT ? 127 : 126);
}

static pid_t launch_program(char *args[], int argsc, enum TokenType types[],
                     int input_pipe[], int output_pipe[])
{
    if (argsc == 0) {
        return 0;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
    }
    else if (pid == 0) {
        child(args, argsc, types, input_pipe, output_pipe);
        _exit(EXIT_FAILURE);
    }

    return pid;
}

static int child_with_output_redirected(char *filename, int append)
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

static int child_with_input_redirected(char *filename)
{
    int fd = open(filename, O_RDONLY);

    if (fd == -1) {
        perror(filename);
        return -1;
    }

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

static int execute_builtin(char *args[], int argsc,
                            enum TokenType types[], char previous_dir[])
{
    fflush(stdout);
    // A redirected cd runs in the parent. Restore its streams before the next command.
    int saved_input = dup(STDIN_FILENO);
    if (saved_input == -1) {
        perror("dup input");
        return EXIT_FAILURE;
    }
    int saved_output = dup(STDOUT_FILENO);
    if (saved_output == -1) {
        perror("dup output");
        close(saved_input);
        return EXIT_FAILURE;
    }

    int status = EXIT_FAILURE;
    if (apply_redirections(args, &argsc, types) == 0 && argsc > 0) {
        if (strcmp(args[ARG_PROGNAME], "exit") == 0) {
            exit(EXIT_SUCCESS);
        }
        status = run_cd(args, argsc, previous_dir);
    }

    fflush(stdout);
    if (dup2(saved_input, STDIN_FILENO) == -1) {
        perror("restore input");
        status = EXIT_FAILURE;
    }
    if (dup2(saved_output, STDOUT_FILENO) == -1) {
        perror("restore output");
        status = EXIT_FAILURE;
    }
    close(saved_input);
    close(saved_output);
    return status;
}

void init_previous_dir(char previous_dir[])
{
    if (getcwd(previous_dir, MAX_DIR_LEN) == NULL) {
        perror("getcwd failed");
        exit(EXIT_FAILURE);
    }   
}

static int run_cd(char *args[], int argsc, char previous_dir[])
{
    char cwd[MAX_DIR_LEN];
    const char *destination;

    if (argsc > 2) {
        fprintf(stderr, "cd: too many arguments\n");
        return EXIT_FAILURE;
    }
    if (argsc == 1) {
        destination = getenv("HOME");
        if (destination == NULL) {
            fprintf(stderr, "cd: HOME is not set\n");
            return EXIT_FAILURE;
        }
    }
    else if (strcmp(args[1], "-") == 0) {
        destination = previous_dir;
    }
    else {
        destination = args[1];
    }

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        return EXIT_FAILURE;
    }

    if (chdir(destination) == -1) {
        perror("cd");
        return EXIT_FAILURE;
    }

    strcpy(previous_dir, cwd);
    return EXIT_SUCCESS;
}

static int split_pipeline(char line[], char *commands[], int capacity)
{
    char *separators[MAX_COMMANDS - 1];
    int pipe_count = scan_line(line, "|", separators, MAX_COMMANDS - 1, NULL);
    if (pipe_count == -1) {
        return -1;
    }
    if (pipe_count >= MAX_COMMANDS || pipe_count + 1 >= capacity) {
        fprintf(stderr, "Error: Too many commands in pipeline\n");
        return -1;
    }

    commands[0] = line;
    for (int i = 0; i < pipe_count; i++) {
        *separators[i] = '\0';
        commands[i + 1] = separators[i] + 1;
    }

    int count = pipe_count + 1;
    if (pipe_count > 0) {
        for (int i = 0; i < count; i++) {
            if (commands[i][strspn(commands[i], " \t")] == '\0') {
                fprintf(stderr, "Error: Empty command in pipeline\n");
                return -1;
            }
        }
    }

    commands[count] = NULL;
    return count;
}

static int parse_subshell(char line[], char *args[], int *argsc,
                          enum TokenType types[], char previous_dir[])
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
    args[1] = "--subshell";
    args[2] = command;
    args[3] = previous_dir;
    types[0] = types[1] = types[2] = types[3] = TOKEN_WORD;
    for (int i = 0; i < tail_count; i++) {
        args[i + 4] = tail_args[i];
        types[i + 4] = tail_types[i];
    }
    *argsc = tail_count + 4;
    args[*argsc] = NULL;
    return 0;
}

struct PreparedCommand {
    // A subshell also carries its inherited previous directory.
    char *args[MAX_ARGS + 1];
    enum TokenType types[MAX_ARGS + 1];
    int argsc;
    int redirected;
    struct MatchedPaths matches;
};

static int prepare_command(char line[], struct PreparedCommand *cmd, char previous_dir[])
{
    cmd->redirected = command_with_redirection(line);
    if (is_subshell(line)) {
        // The child shell will expand its own command string in its own directory.
        return parse_subshell(line, cmd->args, &cmd->argsc, cmd->types, previous_dir);
    }
    if (parse_words(line, cmd->args, &cmd->argsc, cmd->types, &cmd->matches) == -1) {
        return -1;
    }
    return validate_redirections(cmd->argsc, cmd->types);
}

static pid_t launch_prepared(struct PreparedCommand *cmd, int input[], int output[])
{
    return launch_program(cmd->args, cmd->argsc, cmd->redirected ? cmd->types : NULL,
                          input, output);
}

static int launch_pipeline(char *commands[], int count, char previous_dir[])
{
    struct PreparedCommand *stages = calloc(count, sizeof(*stages));
    if (stages == NULL) {
        perror("calloc");
        return EXIT_FAILURE;
    }
    // Catch a malformed later stage before an earlier one can create an output file.
    for (int i = 0; i < count; i++) {
        if (prepare_command(commands[i], &stages[i], previous_dir) == -1) {
            for (int j = 0; j <= i; j++) {
                free_matched_paths(&stages[j].matches);
            }
            free(stages);
            return 2;
        }
    }

    int previous_pipe[2] = {-1, -1};
    pid_t children[MAX_COMMANDS];
    int launched = 0;
    int launch_failed = 0;

    for (int i = 0; i < count; i++) {
        int pipefd[2] = {-1, -1};
        int has_next = i < count - 1;

        if (has_next && pipe(pipefd) == -1) {
            perror("pipe");
            launch_failed = 1;
            break;
        }

        int *input_pipe = previous_pipe[0] == -1 ? NULL : previous_pipe;
        int *output_pipe = has_next ? pipefd : NULL;
        pid_t pid = launch_prepared(&stages[i], input_pipe, output_pipe);

        if (pid == -1) {
            launch_failed = 1;
            if (has_next) {
                close(pipefd[0]);
                close(pipefd[1]);
            }

            break;
        }

        if (pid > 0) {
            children[launched++] = pid;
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

    for (int i = 0; i < count; i++) {
        free_matched_paths(&stages[i].matches);
    }
    free(stages);

    int status = EXIT_SUCCESS;
    // Wait for every stage, but use the final stage's status.
    for (int i = 0; i < launched; i++) {
        status = reap(children[i]);
    }
    return launch_failed ? EXIT_FAILURE : status;
}

static int execute_command(char line[], char previous_dir[])
{
    char *commands[MAX_COMMANDS + 1];
    int count = split_pipeline(line, commands, MAX_COMMANDS + 1);
    if (count == -1) {
        return 2;
    }

    if (count > 1) {
        return launch_pipeline(commands, count, previous_dir);
    }
    struct PreparedCommand cmd = {0};
    int status = 2;
    if (prepare_command(line, &cmd, previous_dir) == 0) {
        int cd = program_is(cmd.args, cmd.argsc, cmd.types, "cd");
        int exit_builtin = program_is(cmd.args, cmd.argsc, cmd.types, "exit");
        if (cmd.redirected && (cd || exit_builtin)) {
            status = execute_builtin(cmd.args, cmd.argsc, cmd.types, previous_dir);
        }
        else if (exit_builtin) {
            exit(EXIT_SUCCESS);
        }
        else if (cd) {
            status = run_cd(cmd.args, cmd.argsc, previous_dir);
        }
        else {
            status = reap(launch_prepared(&cmd, NULL, NULL));
        }
    }
    free_matched_paths(&cmd.matches);
    return status;
}

int run_batch(char line[], char previous_dir[])
{
    // Count all semicolons to bound the number of top-level separators.
    int capacity = 0;
    for (const char *p = line; *p != '\0'; p++) {
        if (*p == ';') {
            capacity++;
        }
    }

    char **separators = NULL;
    if (capacity > 0) {
        separators = malloc((size_t)capacity * sizeof(*separators));
        if (separators == NULL) {
            perror("malloc");
            return EXIT_FAILURE;
        }
    }

    int count = scan_line(line, ";", separators, capacity, NULL);
    if (count == -1) {
        free(separators);
        return 2;
    }

    char *start = line;
    int status = EXIT_SUCCESS;

    for (int i = 0; i <= count; i++) {
        if (i < count) {
            *separators[i] = '\0';
        }

        // Empty items (including a trailing semicolon) keep the last status.
        if (start[strspn(start, " \t\r\n")] != '\0') {
            status = execute_command(start, previous_dir);
        }

        if (i < count) {
            start = separators[i] + 1;
        }
    }
    free(separators);
    return status;
}

static int is_subshell(char line[])
{
    while (isspace((unsigned char)*line)) {
        line++;
    }
    return *line == '(';
}

static char *get_subshell_command(char line[], char **redirections)
{
    if (!is_subshell(line)) {
        return NULL;
    }

    char *start = line;
    while (isspace((unsigned char)*start)) {
        start++;
    }
    char *end = NULL;
    if (scan_line(start, "", NULL, 0, &end) == -1) {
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
