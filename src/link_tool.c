#include "link_tool.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

extern char **environ;

/* Tool lookup may fall back only if the executable is absent. Do not mask a
   real linker diagnostic by retrying with a different C or C++ runtime. */
ToolResult invoke_tool(char **args) {
    pid_t pid;
    int error = posix_spawnp(&pid, args[0], NULL, NULL, args, environ);
    if (error == ENOENT) return TOOL_MISSING;
    if (error) {
        fprintf(stderr, "bid: cannot run '%s': %s\n", args[0], strerror(error));
        return TOOL_FAILED;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror(args[0]);
        return TOOL_FAILED;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return TOOL_OK;
    fprintf(stderr, "bid: command failed using %s\n", args[0]);
    return TOOL_FAILED;
}
