string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/package-${suffix}")
set(app "${work}/app")
set(lib "${work}/math pack")
set(base "${app}/bid_packages/base/1.0.0")
file(MAKE_DIRECTORY "${app}" "${lib}" "${base}")
set(ENV{BID_CACHE_DIR} "${work}/cache")

function(expect status pattern)
    execute_process(COMMAND "${BID}" ${ARGN} WORKING_DIRECTORY "${app}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${result}" STREQUAL "${status}" OR NOT err MATCHES "${pattern}")
        message(FATAL_ERROR "bid ${ARGN}: expected ${status} / ${pattern}, got ${result}\n${out}${err}")
    endif()
    set(out "${out}" PARENT_SCOPE)
    set(err "${err}" PARENT_SCOPE)
endfunction()

set(manifest "package app 0.1.0\nrequire tools 1.2.3 ../math pack\n")
file(WRITE "${app}/bid.mod" "${manifest}")
file(WRITE "${lib}/bid.mod" "# pinned dependency\npackage tools 1.2.3\nrequire base 1.0.0\n")
file(WRITE "${base}/bid.mod" "package base 1.0.0\n")
file(WRITE "${base}/lib.bid" [=[export define("INC", 2);]=])
file(WRITE "${lib}/inner.bid" "export var add(n) => n + 1;")
file(WRITE "${lib}/lib.bid" [=[
private var inner = import("inner");
private var base = import("base");
export var answer(n) => inner.add(n) + base.INC;
]=])
file(WRITE "${app}/main.bid" [=[
var t = import("tools");
var i = import("tools.inner");
var main() => t.answer(38) + i.add(0);
]=])
expect(42 "module IR miss .*inner.bid" run --cache-info)
expect(42 "cache hit" run --cache-info)
expect(0 "cache hit" build --cache-info -q -o app)
execute_process(COMMAND "${app}/app" RESULT_VARIABLE status TIMEOUT 5)
if(NOT status EQUAL 42)
    message(FATAL_ERROR "unexpected exit from linked package example")
endif()
expect(1 "refusing to overwrite package manifest" ir -o ../math\ pack/bid.mod)
expect(0 "^$" deps)
if(NOT out STREQUAL "${lib}/inner.bid\n${base}/lib.bid\n${lib}/lib.bid\nmain.bid\n")
    message(FATAL_ERROR "unexpected order or duplicate package files: ${out}")
endif()

# Only one implementation changes. Its dependent keeps the same ABI.
file(WRITE "${lib}/inner.bid" "export var add(n) => n + 2;")
expect(44 "module IR hit .*math pack/lib.bid" run --cache-info)
if(NOT err MATCHES "syntax hit main.bid" OR NOT err MATCHES "module IR miss .*inner.bid")
    message(FATAL_ERROR "expected a partial recompile: ${err}")
endif()
# A changed macro value is an interface change even though its type stays the same.
file(WRITE "${base}/lib.bid" [=[export define("INC", 3);]=])
expect(45 "module IR miss .*math pack/lib.bid" run --cache-info)
expect(45 "module IR hit .*math pack/lib.bid" run --cache-info -O2)
expect(45 "cache disabled" run --cache-info --no-cache)
if(err MATCHES "syntax |module IR ")
    message(FATAL_ERROR "--no-cache should skip every layer")
endif()
expect(45 "module IR miss" run --num64 --cache-info)
expect(45 "cache hit" run --cache-info)

# Check the compiler never accepts truncated or appended module records.
file(GLOB slots "${work}/cache/*.bidf" "${work}/cache/*.bida")
foreach(slot IN LISTS slots)
    file(APPEND "${slot}" "damage")
endforeach()
file(APPEND "${app}/main.bid" " // force program cache miss\n")
expect(45 "module IR miss" run --cache-info)
if(NOT err MATCHES "syntax miss .*inner.bid")
    message(FATAL_ERROR "damaged syntax cache was accepted: ${err}")
endif()
file(WRITE "${lib}/inner.bid" "var add(n) => unknown;")
expect(1 "unknown definition 'unknown'" run --cache-info)
if(NOT err MATCHES "main.bid:.*note: imported" OR NOT err MATCHES "lib.bid:.*note: imported")
    message(FATAL_ERROR "missing importer chain: ${err}")
endif()
file(WRITE "${lib}/inner.bid" "var add(n) => n + 2;")
file(WRITE "${app}/bid.mod" "require tools 1.2.4 ../math pack\n")
expect(1 "expected package 'tools' 1.2.4" run)
file(WRITE "${app}/bid.mod" "require tools 1.02.3\n")
expect(1 "exact package version" check)
file(WRITE "${app}/bid.mod" "${manifest}require tools 1.2.3\n")
expect(1 "duplicate requirement" check)
file(WRITE "${app}/bid.mod" "${manifest}require base 2.0.0 ../math pack\n")
file(APPEND "${app}/main.bid" [=[var b = import("base");]=])
expect(1 "conflicting versions" check)
file(WRITE "${app}/bid.mod" "${manifest}")
file(WRITE "${app}/tools.bid" "var n = 1;")
expect(1 "conflicts with package" check)
file(REMOVE "${app}/tools.bid")
file(WRITE "${app}/main.bid" [=[var t = import("tools"); var main() => t.inner.add(1);]=])
expect(1 "is private to module" check)

file(WRITE "${app}/api.bid" [=[
private define("INTERNAL", 40);
private var seed() => INTERNAL;
private var Secret() => { var n = 1; }
export var Box() => {
    private var field = 1;
    private var next() => this.field + 1;
    private var static initial() => seed();
    export var result() => this.next() + Box::initial();
}
]=])
set(header [=[var api = import("api");]=])
file(WRITE "${app}/main.bid" "${header} var main() => api.Box().result();")
expect(42 "^$" run)
foreach(expr IN ITEMS "api.INTERNAL" "api.seed()" "api.Secret().n" "api.Box().field"
                      "api.Box().next()" "api.Box::initial()" "api.seed")
    file(WRITE "${app}/main.bid" "${header} var main() => ${expr};")
    expect(1 "is private to module" check)
endforeach()
file(WRITE "${app}/main.bid" "${header} var Derived() extends api.Box => { var leak() => field; } var main() => {}")
expect(1 "is private to module" check)
file(WRITE "${app}/main.bid" "var main() => { private var value = 1; }")
expect(1 "visibility requires" check)
file(WRITE "${app}/main.bid" "var main() => { var export = 40; var private = 2; return export + private; }")
expect(42 "^$" run)
file(WRITE "${app}/a.bid" "var n = 41;")
file(WRITE "${app}/b.bid" "var n = 42;")
set(bridge [=[var a = import("a"); var b = import("b"); export var selected = ]=])
file(WRITE "${app}/bridge.bid" "${bridge}a;")
file(WRITE "${app}/reader.bid" [=[var api = import("bridge"); var get() => api.selected.n;]=])
file(WRITE "${app}/main.bid" [=[var main() => import("reader").get();]=])
expect(41 "module IR miss reader.bid" run --cache-info)
file(WRITE "${app}/bridge.bid" "${bridge}b;")
expect(42 "module IR miss reader.bid" run --cache-info)

# Runtime calls in imported functions are valid after bitcode reuse.
file(WRITE "${app}/reader.bid" [=[
var test = import("std.test");
var success() => "🍐".replace("🍐", "abc").length() == 3;
var report() => {
    test.register("runtime", success);
    return test.report();
}
]=])
file(WRITE "${app}/main.bid" [=[var main() => import("reader").report();]=])
expect(0 "module IR miss reader.bid" run --cache-info)
expect(0 "module IR hit reader.bid" run --cache-info -O2)
if(NOT out STREQUAL "1 passed, 0 failed\n")
    message(FATAL_ERROR "cached runtime callback: ${out}")
endif()
file(WRITE "${app}/reader.bid" [=[
var report() => {
    var x = 41;
    var f = [&x]() => x++;
    f();
    return x;
}
]=])
expect(42 "cache miss" run --cache-info)
expect(42 "syntax hit reader.bid" run --cache-info -O2)
if(err MATCHES "module IR ")
    message(FATAL_ERROR "closure programs must not use detached IR")
endif()
file(REMOVE_RECURSE "${work}")
