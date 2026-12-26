#include "cli.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    Command command;
    const char *name;
    const char *usage;
    const char *description;
    const char *example;
} CommandInfo;

static const CommandInfo commands[] = {
    {CMD_INIT, "init", "[目录]", "创建 main.bid，保留已有文件", "bid init hello"},
    {CMD_CHECK, "check", "[源文件] [--lib]", "检查语法和类型，不执行程序", "bid check main.bid"},
    {CMD_DEPS, "deps", "[源文件]", "按初始化顺序列出项目源文件", "bid deps main.bid"},
    {CMD_RUN, "run", "[源文件] [-O2] [-- 程序参数...]", "使用 LLVM JIT 或原生链接运行程序", "bid run hello"},
    {CMD_BUILD, "build", "[源文件] [--target 平台] [--shared] [-o 文件] [-O2]", "生成可执行文件、动态库或 Wasm 模块", "bid build -O2 -o app"},
    {CMD_IR, "ir", "[源文件] [-o 文件]", "查看或保存 LLVM IR", "bid ir -o main.ll"},
    {CMD_BC, "bc", "[源文件] [-o 文件]", "生成 LLVM 位码文件", "bid bc -o main.bc"},
    {CMD_OBJ, "obj", "[源文件] [-o 文件]", "生成目标文件", "bid obj -o main.o"},
    {CMD_EVAL, "eval", "'表达式'", "计算表达式并显示结果", "bid eval '3 > 2 ? 42 : 0'"}
};

static const CommandInfo *lookup_command(const char *name) {
    if (strcmp(name, "emit-ir") == 0) name = "ir";
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(name, commands[i].name) == 0) {
            return &commands[i];
        }
    }
    return NULL;
}

static void help(const CommandInfo *command) {
    printf("Bid %s  ·  LLVM %s\n\n", BID_VERSION, BID_LLVM_VERSION);
    if (command) {
        printf("  bid %s %s\n  %s\n\n  %s\n", command->name, command->usage,
               command->description, command->example);
        if (command->command == CMD_INIT) return;
    } else {
        puts("  bid <命令> [选项] [源文件]\n"
             "  bid <源文件>                  输出 LLVM IR\n\n"
             "命令");
        for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
            printf("  %-10s %s\n", commands[i].name, commands[i].description);
        }
        puts("\n快速开始\n"
             "  bid init hello\n"
             "  bid run hello\n"
             "  bid build hello -O2 -o app\n"
             "  bid eval '(2 + 3) * 4'");
    }
    if (command && command->command == CMD_EVAL) {
        puts("\n表达式里的 import 默认从当前目录查找模块。");
    } else {
        puts("\n源文件可省略，默认为 main.bid。目录使用其中的 main.bid，- 从标准输入读取。");
    }
    if (!command || command->command == CMD_BUILD || command->command == CMD_OBJ ||
        command->command == CMD_IR || command->command == CMD_BC) {
        puts("  --link 文件.bc        优化前合并 LLVM 位码");
        puts("  --target 平台         native、linux-x64、linux-arm64、windows-x64、"
             "macos-arm64、macos-x64、wasm32-wasi");
        puts("  --shared              将入口模块的 export 函数导出为动态库或 Wasm 模块");
        puts("  -o, --output 文件     指定产物路径，ir 默认写入标准输出");
    }
    if (!command || command->command == CMD_BUILD || command->command == CMD_RUN) {
        puts("  --link 文件           按顺序链接原生文件，可重复指定\n"
             "  --cxx                 使用 C++ 链接器，适用于 Linux 的 C++ 库");
    }
    if (!command || command->command == CMD_CHECK) {
        puts("  --lib                 check 允许检查无 main 的库模块");
    }
    if (!command || (command->command != CMD_INIT && command->command != CMD_DEPS)) {
        puts("  --num32 / --num64     固定整数宽度，默认根据字面量和常量运算自动选择");
    }
    puts("  --root 目录           指定模块根目录，默认使用入口所在目录或当前目录");
    if (!command || (command->command != CMD_CHECK && command->command != CMD_DEPS)) {
        puts("  -O0 -O1 -O2 -O3 -Os -Oz  优化等级，默认 -O0");
    }
    if (!command || (command->command != CMD_INIT && command->command != CMD_DEPS &&
                     command->command != CMD_EVAL)) {
        puts("  --no-cache            跳过本次编译缓存读写\n"
             "  --cache-info          在标准错误显示缓存命中情况");
    }
    if (!command || command->command == CMD_BUILD) {
        puts("  --incremental         按模块复用目标文件，仅用于 build 可执行程序");
        puts("  --emit-ir / --emit-bc / -c  build 输出 IR、位码或目标文件");
    }
    puts("  -q, --quiet           隐藏成功提示\n"
         "  -h, --help            查看帮助，支持 bid help <命令>\n"
         "  -V, --version         查看版本");
}

static int invalid(const char *message, const char *arg) {
    fprintf(stderr, "bid: %s%s%s\n运行 'bid --help' 查看用法。\n",
            message, arg ? ": " : "", arg ? arg : "");
    return 2;
}

static bool looks_like_file(const char *arg) {
    return strchr(arg, '/') || strchr(arg, '.') || strcmp(arg, "-") == 0;
}

static const char *option_value(int *i, int argc, char **argv) {
    const char *sep = strchr(argv[*i], '=');
    if (sep) return sep + 1;
    if (*i + 1 == argc) return NULL;
    const char *value = argv[*i + 1];
    if (value[0] == '-' && value[1]) return NULL;
    ++*i;
    return value;
}

int parse_options(Options *opts, int argc, char **argv) {
    const CommandInfo *cmd = NULL;
    bool targeted = false, literal = false, show_help = argc == 1, optimized = false;
    Command emit = CMD_BUILD;
    opts->optimization = '0';
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!literal && strcmp(arg, "--") == 0) {
            if (cmd && cmd->command == CMD_RUN && opts->input) {
                opts->argc = argc - i - 1;
                opts->argv = argv + i + 1;
                break;
            }
            literal = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "-h") || !strcmp(arg, "--help") ||
                         (!cmd && !strcmp(arg, "help")))) {
            show_help = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "-V") || !strcmp(arg, "-v") || !strcmp(arg, "--version") ||
                         (!cmd && !strcmp(arg, "version")))) {
            printf("bid %s (LLVM %s)\n", BID_VERSION, BID_LLVM_VERSION);
            return 0;
        }
        if (!literal && (!strcmp(arg, "-q") || !strcmp(arg, "--quiet"))) {
            opts->quiet = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "--num64") || !strcmp(arg, "--num32"))) {
            bool wide = !strcmp(arg, "--num64");
            if (wide ? opts->narrow : opts->wide) return invalid("conflicting integer widths", NULL);
            opts->wide = wide;
            opts->narrow = !wide;
            continue;
        }
        if (!literal && !strcmp(arg, "--shared")) {
            opts->shared = true;
            continue;
        }
        if (!literal && !strcmp(arg, "--lib")) {
            opts->library = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "--link") || !strncmp(arg, "--link=", 7))) {
            const char *input = option_value(&i, argc, argv);
            if (!input || !*input) return invalid("missing native link input", arg);
            if (opts->link_count + opts->bitcode_count == MAX_LINK_INPUTS) {
                return invalid("too many link inputs", arg);
            }
            const char *ext = strrchr(input, '.');
            if (ext && !strcmp(ext, ".bc")) opts->bitcode[opts->bitcode_count++] = input;
            else opts->links[opts->link_count++] = input;
            continue;
        }
        if (!literal && !strcmp(arg, "--cxx")) {
            opts->cxx = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "--target") || !strncmp(arg, "--target=", 9))) {
            const char *target = option_value(&i, argc, argv);
            if (targeted) return invalid("target specified twice", target);
            if (!target || !parse_target(target, &opts->target)) return invalid("unknown target", target);
            targeted = true;
            continue;
        }
        if (!literal && !strcmp(arg, "--incremental")) {
            opts->incremental = true;
            continue;
        }
        if (!literal && !strcmp(arg, "--no-cache")) {
            opts->no_cache = true;
            continue;
        }
        if (!literal && !strcmp(arg, "--cache-info")) {
            opts->cache_info = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "--root") || !strncmp(arg, "--root=", 7))) {
            if (opts->root) return invalid("module root specified twice", arg);
            opts->root = option_value(&i, argc, argv);
            if (!opts->root || !*opts->root) return invalid("missing module root", arg);
            continue;
        }
        if (!literal && !strncmp(arg, "-O", 2)) {
            if (strlen(arg) != 3 || !strchr("0123sz", arg[2])) {
                return invalid("unknown optimization level", arg);
            }
            opts->optimization = arg[2];
            optimized = true;
            continue;
        }
        if (!literal && (!strcmp(arg, "-o") || !strcmp(arg, "--output") ||
                         !strncmp(arg, "--output=", 9))) {
            if (opts->output) return invalid("output specified twice", arg);
            opts->output = option_value(&i, argc, argv);
            if (!opts->output || !*opts->output) return invalid("missing output path", arg);
            continue;
        }
        if (!literal && (!strcmp(arg, "--emit-ir") || !strcmp(arg, "--emit-obj") || !strcmp(arg, "--emit-bc") ||
                         !strcmp(arg, "-c"))) {
            if (emit != CMD_BUILD) return invalid("output format specified twice", arg);
            emit = !strcmp(arg, "--emit-ir") ? CMD_IR :
                   !strcmp(arg, "--emit-bc") ? CMD_BC : CMD_OBJ;
            continue;
        }
        if (!literal && arg[0] == '-' && arg[1] && !(cmd && cmd->command == CMD_EVAL)) {
            return invalid("unknown option", arg);
        }
        if (!cmd && !opts->input && !literal) {
            cmd = lookup_command(arg);
            if (cmd) continue;
            if (!looks_like_file(arg)) return invalid("unknown command", arg);
        }
        if (opts->input) return invalid("unexpected extra argument", arg);
        opts->input = arg;
    }
    if (show_help) {
        help(cmd);
        return 0;
    }
    if (!cmd && !opts->input) return invalid("expected a command or source file", NULL);
    opts->command = cmd ? cmd->command : CMD_IR;
    if (emit != CMD_BUILD) {
        if (cmd && cmd->command != CMD_BUILD) {
            return invalid("output format only applies to build", cmd->name);
        }
        opts->command = emit;
    }
    bool writes = opts->command == CMD_BUILD || opts->command == CMD_OBJ ||
                  opts->command == CMD_IR || opts->command == CMD_BC;
    if (opts->bitcode_count && (opts->incremental || (!writes && opts->command != CMD_RUN))) {
        return invalid("bitcode linking requires non-incremental build, run, obj, bc or ir", NULL);
    }
    if ((opts->link_count || opts->cxx) && opts->command != CMD_BUILD && opts->command != CMD_RUN) {
        return invalid("--link and --cxx require build or run", NULL);
    }
    if (targeted && !writes) {
        return invalid("--target requires build, obj, bc or ir", NULL);
    }
    if (opts->shared && (!writes || opts->incremental)) {
        return invalid("--shared requires non-incremental build, obj, bc or ir", NULL);
    }
    if (!target_linux(opts->target) && opts->cxx) {
        return invalid("--cxx requires a Linux target", NULL);
    }
    if (opts->target != TARGET_NATIVE && opts->incremental) {
        return invalid("cross compilation does not support --incremental", NULL);
    }
    if (opts->incremental && opts->command != CMD_BUILD) {
        return invalid("--incremental requires build of an executable", cmd ? cmd->name : NULL);
    }
    if (opts->output && !writes) {
        return invalid("this command does not write a file", cmd->name);
    }
    if (opts->command != CMD_IR && opts->output && !strcmp(opts->output, "-")) {
        return invalid("only IR can be written to stdout", NULL);
    }
    if ((opts->wide || opts->narrow) && (opts->command == CMD_INIT || opts->command == CMD_DEPS)) {
        return invalid("integer width requires compilation", cmd->name);
    }
    if (opts->library && opts->command != CMD_CHECK) return invalid("--lib requires check", NULL);
    if ((opts->no_cache || opts->cache_info) && (opts->command == CMD_INIT ||
        opts->command == CMD_DEPS || opts->command == CMD_EVAL)) {
        return invalid("cache options require check, run, build, obj, bc or ir", cmd->name);
    }
    if (opts->root && opts->command == CMD_INIT) return invalid("--root cannot be used with init", NULL);
    if (optimized && (opts->command == CMD_INIT || opts->command == CMD_CHECK || opts->command == CMD_DEPS)) {
        return invalid("optimization not applicable", cmd->name);
    }
    if (opts->command == CMD_EVAL && !opts->input) return invalid("eval requires an expression", NULL);
    if (!opts->input) opts->input = opts->command == CMD_INIT ? "." : "main.bid";
    return -1;
}
