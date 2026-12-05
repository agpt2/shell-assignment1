#include "s3.h"

char shell_path[PATH_MAX];

int main(int argc, char *argv[])
{
    char line[MAX_LINE];

    char previous_dir[MAX_DIR_LEN];

    // Groups launch this executable again, possibly after a cd.
    if (realpath(argv[0], shell_path) == NULL) {
        perror("realpath");
        return EXIT_FAILURE;
    }

    if (argc == 4 && strcmp(argv[1], "--subshell") == 0) {
        if (strlen(argv[3]) >= sizeof(previous_dir)) {
            fprintf(stderr, "Previous directory path is too long\n");
            return EXIT_FAILURE;
        }
        strcpy(previous_dir, argv[3]);
        return run_batch(argv[2], previous_dir);
    }

    init_previous_dir(previous_dir);
    if (argc > 1) {
        if (argc != 3 || strcmp(argv[1], "-c") != 0) {
            fprintf(stderr, "Usage: %s [-c command]\n", argv[0]);
            return EXIT_FAILURE;
        }

        return run_batch(argv[2], previous_dir);
    }

    while (1) {
        read_command_line(line);
        run_batch(line, previous_dir);
    }

    return 0;
}
