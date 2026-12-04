#include "s3.h"

char shell_path[PATH_MAX];

int main(int argc, char *argv[])
{
    ///Stores the command line input
    char line[MAX_LINE];

    ///Stores the previous working directory.
    char lwd[MAX_DIR_LEN];
    init_lwd(lwd);

    if (realpath(argv[0], shell_path) == NULL) {
        perror("realpath");
        return EXIT_FAILURE;
    }

    if (argc > 1) {
        if (argc != 3 || strcmp(argv[1], "-c") != 0) {
            fprintf(stderr, "Usage: %s [-c command]\n", argv[0]);
            return EXIT_FAILURE;
        }

        run_batch(argv[2], lwd);
        return EXIT_SUCCESS;
    }

    while (1) {
        read_command_line(line, lwd);
        run_batch(line, lwd);
    }

    return 0;
}
