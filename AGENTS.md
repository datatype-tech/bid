# 项目约定

- 本项目是编程语言的原生 C 前端和 LLVM 后端。C 标准固定为 C17，不使用 C++ 前端或 LLVM C++ API；LLVM 使用 18.x 的 C API。
- 使用 CMake 3.20 或更新版本，构建目录放在 `build/`。使用 `cmake -S . -B build -DLLVM_DIR=<LLVM 18 的 lib/cmake/llvm>` 配置，`cmake --build build` 构建，`ctest --test-dir build --output-on-failure` 测试。
- 使用 4 个空格缩进，左花括号与声明或控制语句同行；函数和变量使用 `snake_case`，类型使用 `PascalCase`，枚举常量和宏使用 `UPPER_SNAKE_CASE`。头文件使用包含保护。
- 显式管理内存和 LLVM 对象的所有权；错误输出到 stderr 并返回非零状态。保持模块职责清晰：解析器构建 AST，代码生成器将 AST 转为 LLVM IR，命令行入口处理文件。
- 新语言特性应同时更新文档并加入有意义的正向和错误路径测试。保持构建警告干净，不引入未经必要说明的依赖。

- 语言设计讨论记录在 `docs/language-design.md`；区分已确定的规则、暂定设计和未解决的问题，不要将设计文档视为已实现功能。
