# Bid 0.5.0 语法速查

本页用简化的 EBNF 描述源文件的书写形式，便于查符号、实现编辑器支持或定位解析错误。规则依据[词法分析器](../src/lexer.c)和[解析器](../src/parser.c)。类型、作用域和可见性等约束由[语义分析器](../src/sema.c)继续检查。

| 记号 | 含义 |
| --- | --- |
| `"var"` | 源文件中的固定文本 |
| `name` | 由其他规则定义的语法成分 |
| `a b` | 先出现 a，再出现 b |
| `a \| b` | 二选一 |
| `[ a ]` | 可省略 |
| `{ a }` | 重复零次或多次 |
| `( a )` | 将规则分组 |

每条规则从左边的名字开始，续行缩进。带引号的括号、花括号和分号都要原样写入源文件。

## 文件和声明

```ebnf
program        = module | expression [ ";" ]
module         = root { root }
root           = declaration | implementation
declaration    = [ visibility ] ( value | macro | { annotation } function )
visibility     = "private" | "export"
value          = binding name "=" expression ";"
binding        = "var" [ "const" ] | "const"
macro          = "define" "(" string "," expression ")" ";"
annotation     = "@" path [ arguments ]
function       = "var" [ "static" ] name parameters
                 ( ";" | "=>" body | bases "=>" block )
parameters     = "(" [ name { "," name } ] ")"
bases          = "extends" path { "," path }
path           = name { "." name }
body           = block | expression ";"
implementation = "implement" name "." path ( "." | "::" ) name
                 parameters "=>" body
```

- 普通的程序文件需要无参入口 `var main() => ...`。只有一个表达式的程序文件把该表达式当作入口返回值。库模块只接受声明和实现，不能为空。另有 `bid eval` 可对单个标量表达式求值并打印。
- `name` 是非关键字的标识符。`string` 是双引号字符串。`define` 的第一个参数还必须是合法的标识符文本，第二个参数必须能作为常量表达式求值。
- 可见性前缀只适用于根声明和对象成员。`static` 只修饰对象方法。只写签名、以分号结束的函数声明只允许出现在对象或接口中。注解要求函数有主体。
- 函数和对象共用声明形式，见[对象判定、构造与继承](04-functions-objects.md)。`@interface` 标注非空的接口声明，其中只能列出公开实例方法签名。
- `implement` 后依次写模块别名、对象路径、成员名和形参。对象路径可以有多层。静态成员前用 `::`，实例成员前用 `.`。例子见[跨文件实现](05-modules.md)。

## 语句和循环

```ebnf
block          = "{" { statement } "}"
statement      = block | declaration | expression ";"
               | jump [ "if" expression ] ";"
               | "if" condition statement [ "else" statement ]
               | "while" condition statement
               | "do" statement "while" condition ";"
               | "for" "(" loop_header ")" statement
               | "switch" condition "{" { branch } "}"
jump           = "return" [ expression ] | "break" | "continue"
condition      = "(" expression ")"
loop_header    = "!" expression
               | [ binding ] name "in" expression [ ( ".." | "..=" ) expression ]
               | init [ expression ] ";" [ expression ]
init           = value | [ expression ] ";"
branch         = ( "case" expression | "default" ) ":" { statement }
```

三段式循环的 `init` 已包含第一个分号。例如 `for (var i = 0; i < 3; i++)` 依次提供初值、条件和步进。写成 `for (;;)` 会省略三段表达式，需在循环体中自行安排退出。循环头以 `!` 开始时，解析器会选择次数循环。

`in` 前可以省略 `var`。省略时仍会创建新的循环变量。`..` 和 `..=` 只在 `in` 后用来分隔两个整数端点，分别表示不含上界和包含上界。`return`、`break`、`continue` 后可以追加布尔条件，例如 `return 0 if n == 0;`。

`if`、`while` 和三段式循环的条件表达式需要布尔值。`switch` 使用整数，标签只接受整数或字符字面量、可展开到整数的宏以及允许的负值形式。分支允许贯穿，`break` 跳出最近的循环或 `switch`。参见[控制流](03-control-flow.md)。

## 表达式

以下按从低到高的优先级给出各层。重复形式对应左结合，赋值和条件表达式递归到右侧。

```ebnf
expression     = conditional [ assign_op expression ]
assign_op      = "=" | "+=" | "-=" | "*=" | "/=" | "%="
conditional    = logical_or [ "?" expression ":" expression ]
logical_or     = logical_and { "||" logical_and }
logical_and    = equality { "&&" equality }
equality       = comparison { ( "==" | "!=" ) comparison }
comparison     = sum { ( "<" | "<=" | ">" | ">=" ) sum }
sum            = product { ( "+" | "-" ) product }
product        = unary { ( "*" | "/" | "%" ) unary }
unary          = ( "+" | "-" | "!" ) unary | postfix
postfix        = primary { arguments | "[" expression "]"
                 | ( "." | "::" ) name | "++" | "--" }
primary        = name | literal | "(" expression ")" | array | lambda
arguments      = "(" [ items ] ")"
items          = expression { "," expression }
array          = "[" items "]"
lambda         = [ references ] parameters "=>" ( block | expression )
references     = "[" "&" name { "," "&" name } "]"
literal        = integer | float | character | string | "true" | "false"
```

`null` 按普通名字解析，没有同名定义时表示空值。`import("模块名")` 在语法上是一次调用，路径必须是字符串字面量。数组必须非空。数组元素、形参和实参列表都不能在末项后多写逗号。赋值或后置更新的左侧必须可修改。

三元表达式的两个分支都可以包含完整表达式。后置操作数先结合，因此 `-xs[i]` 表示 `-(xs[i])`。整数、小数、字符的书写规则、关键字清单和溢出行为见[词法与表达式](08-syntax.md)。

## 容易混淆的形式

| 写法 | 如何理解 |
| --- | --- |
| `var f(x) => x + 1;` | 具名函数，分号结束表达式形式的函数体 |
| `var f(x) => { return x + 1; }` | 具名函数，右花括号结束函数体 |
| `var f = (x) => { return x + 1; };` | 把 Lambda 赋给变量，最后的分号结束变量声明 |
| `var f = [&n]() => n++;` | 显式捕获可写绑定，调用时返回更新前的数值 |
| `value.method()` 与 `Type::method()` | 分别调用实例方法和静态方法 |
| `future.await` 与 `future.await()` | 在 TCP Future 上都表示等待并取出结果，详见[异步 TCP](concurrency.md) |

下面的完整例子组合了变量声明、引用捕获和省略三段表达式的循环。

```bid
var main() => {
    var n = 0;
    var next = [&n]() => n++;
    for (;;) {
        var current = next();
        if (current == 3) break;
        print(current);
    }
    print("\n");
}
```

输出为 `012` 并换行。把代码保存为 `demo.bid` 后，使用 `bid check demo.bid` 可以先验证语法和静态类型。再用 `bid run demo.bid` 检查实际结果。
