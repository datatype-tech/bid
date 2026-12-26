set(source "${CMAKE_CURRENT_BINARY_DIR}/memory_plan.bid")
set(output "${CMAKE_CURRENT_BINARY_DIR}/memory_plan.ll")
function(check_plan local arena body)
    file(WRITE "${source}" "var c=import(\"std.collections\");\n${body}\n")
    execute_process(COMMAND "${BID}" ir -q -O0 --no-cache "${source}" -o "${output}"
        RESULT_VARIABLE code ERROR_VARIABLE error TIMEOUT 10)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "${error}")
    endif()
    file(READ "${output}" ir)
    string(REGEX MATCHALL "call ptr @bid_local_collection" locals "${ir}")
    string(REGEX MATCHALL "call ptr @bid_collections_create" arenas "${ir}")
    list(LENGTH locals n)
    list(LENGTH arenas m)
    if(NOT n EQUAL local OR NOT m EQUAL arena)
        message(FATAL_ERROR "expected ${local}/${arena} local/arena, got ${n}/${m}: ${body}")
    endif()
    set(ir "${ir}" PARENT_SCOPE)
endfunction()

check_plan(1 0 [=[
var push(xs,n)=>{var ys=xs; ys.push(n);}
var main()=>{var xs=c.numbers(); var ys=xs; push(ys,0); return xs.get(0);}
]=])
check_plan(1 1 [=[
var main()=>{var xs=c.numbers(); var ys=c.numbers(); var z=ys;
    var f=()=>z.length(); return f()+xs.length();}
]=])
check_plan(0 1 [=[
var escape(xs)=>xs;
var forward(xs)=>escape(xs);
var create()=>{var xs=c.numbers(); var ys=xs; return forward(ys);}
var main()=>create().length();
]=])
check_plan(0 2 [=[
var main()=>{var a=c.numbers(); var b=c.numbers(); var y=a; y=b; return y.length();}
]=])
check_plan(1 0 [=[
var main()=>{var xs=c.numbers(); for(var x in xs) return x; return 0;}
]=])
if(NOT ir MATCHES "call ptr @bid_range_snapshot" OR NOT ir MATCHES "call void @bid_drop_collection")
    message(FATAL_ERROR "missing local snapshot or cleanup")
endif()
check_plan(1 0 [=[
@tailrec var size(xs,n)=>n==0 ? xs.length() : size(xs,n-1);
var main()=>{var xs=c.numbers(); return size(xs,10);}
]=])
check_plan(1 1 [=[
@tailrec var roll(xs,n)=>{
    var next=c.numbers();
    if(n==0)return xs.length();
    var alias=next;
    return roll(alias,n-1);
}
var main()=>{var xs=c.numbers(); return roll(xs,10);}
]=])
