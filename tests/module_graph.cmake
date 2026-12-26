string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/modules 空格 ${suffix}")
file(MAKE_DIRECTORY "${work}/pkg" "${work}/app")

function(source path body)
    file(WRITE "${work}/${path}.bid" "${body}\n")
endfunction()

function(expect status pattern)
    execute_process(COMMAND "${BID}" ${ARGN} WORKING_DIRECTORY "${work}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${result}" STREQUAL "${status}" OR NOT err MATCHES "${pattern}")
        message(FATAL_ERROR "bid ${ARGN}: expected ${status} / ${pattern}, got ${result}\n${out}${err}")
    endif()
    if(NOT status EQUAL 0 AND NOT out STREQUAL "")
        message(FATAL_ERROR "error produced stdout: ${out}")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

# Both branches import the same state and define the same helper name.
source(pkg/state [=[
var count = 1;
var const limit = 3;
var unused() => print("unused");
]=])
source(left [=[
var state = import("pkg.state");
var offset = state.limit + 1;
var helper(x) => x + offset;
var next() => {
    state.count++;
    return helper(state.count);
}
]=])
source(right [=[
var state = import("pkg.state");
var helper(x) => x * state.limit;
var read() => helper(state.count);
]=])
source(main [=[
var a = import("left");
var b = import("right");
var main() => {
    var n = a.next();
    return n + b.read() + import("pkg.state").count;
}
]=])
expect(0 "^$" deps)
if(NOT out STREQUAL "pkg/state.bid\nleft.bid\nright.bid\nmain.bid\n")
    message(FATAL_ERROR "incorrect module order: ${out}")
endif()
expect(14 "^$" run)
expect(0 "^$" ir)
if(out MATCHES "unused|printf")
    message(FATAL_ERROR "unused code pulled in std.io: ${out}")
endif()
if(NOT out MATCHES "@bid[.]left[.]helper" OR NOT out MATCHES "@bid[.]right[.]helper"
    OR NOT out MATCHES "@bid[.]pkg[.]state[.]count")
    message(FATAL_ERROR "missing module names in IR: ${out}")
endif()
expect(1 "refusing to overwrite source" build -o pkg/state.bid)
expect(1 "refusing to overwrite source" ir -o left.bid)
expect(0 "^$" eval --root . "import(\"left\").next()")
if(NOT out STREQUAL "6\n")
    message(FATAL_ERROR "direct call gave ${out}")
endif()
source(app/entry [=[var main() => import("right").read();]=])
expect(3 "^$" run app/entry.bid --root=.)
expect(0 "^$" deps app/entry.bid --root=./)
if(NOT out STREQUAL "./pkg/state.bid\n./right.bid\napp/entry.bid\n")
    message(FATAL_ERROR "incorrect paths with explicit root: ${out}")
endif()
expect(1 "unknown module 'right'" check app/entry.bid)
expect(0 "^$" check --lib --root . -q app/entry.bid)
expect(2 "--lib requires check" run --lib)
expect(1 "invalid module root" check --root missing)
source(main [=[var main() => { import("pkg.state").limit++; }]=])
expect(1 "cannot assign to const" check)

source(pkg/api [=[
var Box() => {
    var n = 1;
    var init(start);
    var add(x);
    var static size();
    var optional();
}
]=])
source(main [=[
var api = import("pkg.api");
var impl = import("impl");
var main() => {
    var b = api.Box(10);
    return b.add(api.Box::size());
}
]=])
source(impl [=[var model = import("pkg.api");]=])
expect(0 "pkg/api.bid" check --lib pkg/api.bid)
expect(1 "main.bid:.*missing implementation for 'pkg.api.Box.init'" check)
set(base [=[
var model = import("pkg.api");
var factor = 2;
var helper(x) => x * factor;
implement model.Box.init(value) => this.n = value;
implement model.Box::size() => 4;
]=])
source(impl "${base}")
expect(1 "main.bid:.*missing implementation for 'pkg.api.Box.add'" ir)
source(impl "${base}implement model.Box.add(y) => n + helper(y);")
expect(18 "^$" run -O2)
source(impl "${base}implement model.Box.add(y) => n + missing;")
expect(1 "impl.bid:6:.*unknown definition 'missing'" check)
source(impl "${base}implement model.Box.add() => 0;")
expect(1 "impl.bid:.*expects 1 parameters" check)
source(impl "${base}implement model.Box::add(y) => y;")
expect(1 "impl.bid:.*use '.' to implement" check)
source(impl "${base}implement model.Box.unknown() => 1;")
expect(1 "no method declaration" check)
source(impl "${base}implement model.Box.add(y) => y;")
source(second [=[
var api = import("pkg.api");
implement api.Box.add(x) => x;
]=])
file(APPEND "${work}/main.bid" "var second = import(\"second\");\n")
expect(1 "second.bid:.*duplicate implementation.*impl.bid" check)

source(pkg/api [=[
var Widgets() => {
    var Button() => {
        var n = 0;
        var init(x);
        var reader();
        var static count();
    }
}
var twice = (x) => x * 2;
var add(x) => x + 1;
]=])
source(impl [=[
var model = import("pkg.api");
implement model.Widgets.Button.init(x) => { n = x; }
implement model.Widgets.Button.reader() => () => n;
implement model.Widgets.Button::count() => 20;
]=])
source(main [=[
var api = import("pkg.api");
var methods = import("impl");
var apply(f, n) => f(n);
var main() => {
    var b = api.Widgets.Button(api.Widgets.Button::count());
    var get = b.reader();
    b.n++;
    return api.twice(apply(api.add, get()));
}
]=])
expect(42 "^$" run)
file(APPEND "${work}/impl.bid" "implement model.Widgets.Missing.reader() => 0;\n")
expect(1 "unknown object 'Missing'" check)
source(pkg/base [=[
define("OFFSET", 1);
var Base() => {
    var value = 0;
    var init(x) => value = x;
    var get() => value;
}
@annotation
var apply(action) => action() + OFFSET;
]=])
source(main [=[
var parent = import("pkg.base");
var Child() extends parent.Base => {
    var add() => this.get() + parent.OFFSET;
}
@parent.apply
var result() => Child(40).add();
var main() => result();
]=])
expect(42 "^$" run)

source(main [=[var a = import("a"); var main() => a.get();]=])
source(a [=[var b = import("b"); var get() => b.n;]=])
source(b [=[var again = import("a");]=])
expect(1 "b.bid:1:.*circular import 'a'" check)
source(b "var main() => {}")
expect(1 "b.bid:1:.*imported modules cannot declare main" check)
source(b "var n = ;")
expect(1 "b.bid:1:9: error: expected expression" ir)
source(b "var answer = 42;")
expect(1 "a.bid:1:.*has no value 'n'" check)
source(b [=[var io = import("std.io"); var n = 9;]=])
source(std "var fake = 1;")
source(main [=[var standard = import("std"); var main() => {}]=])
expect(1 "conflicts with the standard library" check)
file(REMOVE_RECURSE "${work}")
