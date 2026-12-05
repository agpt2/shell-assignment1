# s3 — Software Systems Shell

`s3` is a shell written in C for Software Systems Assignment 1. It runs external programs, connects them with pipes, and supports directory changes, redirection and nested command groups.

## Build and run

From the project directory on a Unix-like system, run:

```sh
gcc *.c -o s3
./s3
```

The prompt shows the current directory. Type `exit` or press Ctrl+D to leave. To run one command line from another shell, use `./s3 -c 'pwd; ls'`. The quotes pass the whole line to `s3`.

## Core features

| Assignment section | Behaviour |
| --- | --- |
| 1. Basic commands | Runs programs such as `ls -l` using `fork()` and `execvp()`. The shell waits for the command to finish. |
| 2. Redirection | `<` reads from a file, `>` creates or overwrites a file, and `>>` creates or appends to a file. |
| 3. Changing directory | `cd txt`, `cd .` and `cd ..` change the shell's directory. Plain `cd` goes to the user's home directory and `cd -` goes back to the previous directory. |
| 4. Pipelines | Each stage sends its output to the next. All stages launch before the shell waits. An explicit file redirection takes precedence over the pipe at that end. |
| 5. Batches | A semicolon separates commands or pipelines. Each finishes before the next starts, even if it fails. |
| 6. Subshells | Parentheses run a group in a child shell. The group can be a pipeline stage and has its own directory history. |
| 7. Nested subshells | Groups can contain further groups. Each inherits its immediate parent's current and previous directories. |

### Two examples to try

From the project directory, enter this at the `s3` prompt:

```sh
tr a-z A-Z < txt/phrases.txt | grep BURN | sort | wc -l
```

The included sample has three matching lines, so the pipeline prints `3`.

```sh
cd txt; (cd -; pwd; (cd -; pwd)); pwd
```

The first `pwd` prints the project directory. The nested group prints the path to `txt`. After both groups finish, the final `pwd` shows that the parent is still in `txt`.

## Extensions

- **Filename patterns.** Command names and arguments accept `*`, `?` and bracket patterns such as `[12]`. Try `echo *.c` and `echo "*.c"` in the project directory. The first lists matching names and the second prints a literal asterisk and suffix. An unmatched pattern is passed through as typed after quote removal. Redirection filenames are literal.
- **Quoting and escaping.** Single quotes, double quotes and backslashes let an argument contain spaces or operator characters. For example, `echo "a | b"` prints one argument containing a pipe.
- **Combined redirections.** From the project directory, `sort < txt/phrases.txt > sorted.txt` reads one file and writes the result to another. Operators can touch their arguments. Redirections also work on built-ins and groups, as in `(pwd; ls)>listing.txt`.
- **Exit status.** In `-c` mode the shell returns the status of the last batch item. For a pipeline it uses the status of the final stage.

## Testing

```sh
python3 tests/test_shell.py
```

The suite builds a temporary executable with Clang and runs commands in temporary directories. It checks output, exit status and file contents, comparing many cases with `/bin/sh`. It also exercises malformed input, long pipelines and nested directory changes. Running the suite requires Python 3, Clang and the external utilities used in the tests, including `tac`.

## Limits

Interactive input accepts up to 1023 bytes per line. A simple command can contain up to 127 tokens after wildcard expansion, counting redirection operators and filenames. A pipeline can contain up to 512 stages, subject to the input and system process limits. Directory buffers use `PATH_MAX`, and the prompt shortens long paths for display.

The shell omits variable and command substitution, logical operators, background job control, history and tab completion.
