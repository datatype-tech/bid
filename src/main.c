#include "cli.h"

#include <locale.h>

int main(int argc, char **argv) {
    setlocale(LC_CTYPE, "");
    Options options = {0};
    int status = parse_options(&options, argc, argv);
    return status < 0 ? run_driver(&options) : status;
}
