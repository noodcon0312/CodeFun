#!/bin/sh
cd "$(dirname "$0")/.." || exit 1
W=./codefun
pass=0; fail=0
ok()  { pass=$((pass+1)); printf '  ok    %s\n' "$1"; }
bad() { fail=$((fail+1)); printf '  FAIL  %s  (%s)\n' "$1" "$2"; }

echo "== accepted programs (output must match, no leaks)"
for f in examples/ok/hello examples/ok/loops examples/ok/ownership examples/ok/modules/main \
         examples/ok/files examples/ok/generics examples/ok/threads examples/ok/lifetimes \
         tests/features/stress tests/features/borrows_ok tests/features/borrow_reborrow \
         tests/features/generics_threads tests/features/generic_type_args \
         examples/ok/traits examples/ok/async examples/ok/channels \
         tests/features/generic_name_clash tests/features/traits \
         tests/features/traits_multi_bound tests/features/traits_self \
         tests/features/async_basic tests/features/async_nested tests/features/async_workers \
         tests/features/async_threads tests/features/async_generic \
         tests/features/channels tests/features/async_channels tests/features/where_clause \
         tests/features/traits_module/main; do
    name=$(echo "$f" | tr '/' '_')
    out=$($W run $f.fun --leak-check --allow=fs_read,fs_write 2>/tmp/codefun_err.$$)
    rc=$?
    if [ $rc -ne 0 ]; then bad "$f" "exit code $rc"; continue; fi
    if ! grep -q "leak check passed" /tmp/codefun_err.$$; then bad "$f" "no leak-check confirmation"; continue; fi
    if [ "$1" = "--update" ]; then printf '%s\n' "$out" > tests/expected/$name.out; fi
    if [ "$out" = "$(cat tests/expected/$name.out)" ]; then ok "$f"; else bad "$f" "output differs"; fi
done

if $W run --leak-check 2>&1 | grep -q "the file comes before the options"; then ok "options before the file are explained"; else bad "options before the file" "no hint"; fi
printf 'fn main():\n    let x = "h\303\251llo" + nope\n' > /tmp/codefun_utf8.$$.fun
a=$($W check /tmp/codefun_utf8.$$.fun 2>&1 | awk '/\^/{ print index($0, "^"); exit }')
printf 'fn main():\n    let x = "hello" + nope\n' > /tmp/codefun_ascii.$$.fun
b=$($W check /tmp/codefun_ascii.$$.fun 2>&1 | awk '/\^/{ print index($0, "^"); exit }')
if [ -n "$a" ] && [ "$a" = "$b" ]; then ok "carets line up after non-ASCII text ($a)"; else bad "caret alignment with UTF-8" "utf8=$a ascii=$b"; fi
printf '\357\273\277fn main():\n    print(1)\n' > /tmp/codefun_bom.$$.fun
out=$($W run /tmp/codefun_bom.$$.fun 2>&1)
if [ "$out" = "1" ]; then ok "a leading byte-order mark is ignored"; else bad "byte-order mark" "$out"; fi
printf 'fn main():\r\n    print(2)\r\n' > /tmp/codefun_crlf.$$.fun
out=$($W run /tmp/codefun_crlf.$$.fun 2>&1)
if [ "$out" = "2" ]; then ok "Windows line endings are accepted"; else bad "carriage returns" "$out"; fi
mkdir -p bomtmp.$$
printf '\357\273\277fn f() -> int:\n    return 3\n' > bomtmp.$$/bommod.fun
printf 'import bommod\nfn main():\n    print(bommod.f())\n' > bomtmp.$$/main.fun
out=$($W run bomtmp.$$/main.fun 2>&1)
if [ "$out" = "3" ]; then ok "an imported module may start with a byte-order mark"; else bad "byte-order mark in module" "$out"; fi
rm -rf bomtmp.$$ /tmp/codefun_bom.$$.fun /tmp/codefun_crlf.$$.fun

echo "== rejected programs (must not run; must report the listed error codes)"
check_reject() {
    f=$1; shift
    out=$($W check $f 2>&1); rc=$?
    if [ $rc -ne 1 ]; then bad "$f" "expected exit 1, got $rc"; return; fi
    for code in "$@"; do
        echo "$out" | grep -q "^\\[$code\\]" || { bad "$f" "missing $code"; return; }
    done
    echo "$out" | grep -q "program not run" || { bad "$f" "no summary line"; return; }
    ok "$f  [$*]"
}
check_reject examples/bad/use_after_move.fun 0201
check_reject examples/bad/dangling_borrow.fun 0302
check_reject examples/bad/out_of_bounds.fun 0401
check_reject examples/bad/unbounded_alloc.fun 0502
check_reject examples/bad/never_called.fun 0201 0101
check_reject examples/bad/borrow_conflict.fun 0301
check_reject examples/bad/infinite_recursion.fun 0503
check_reject examples/bad/overflow_const.fun 0402 0403
check_reject examples/bad/permission_denied.fun 0601
check_reject examples/bad/uninitialized.fun 0202 0201
check_reject examples/bad/spin_forever.fun 0501
check_reject examples/bad/sandbox_escape.fun 0601
check_reject examples/bad/struct_refs.fun 0101
check_reject tests/reject/async_ref_param.fun 0101
check_reject tests/reject/async_main.fun 0101
check_reject tests/reject/async_spawn.fun 0101
check_reject tests/reject/async_await_non_task.fun 0101
check_reject tests/reject/async_task_in_struct.fun 0101
check_reject tests/reject/async_moved_task.fun 0201
check_reject tests/reject/async_await_twice.fun 0201
check_reject tests/reject/async_in_impl.fun 0101
check_reject tests/reject/channel_ref.fun 0101
check_reject tests/reject/channel_task.fun 0101
check_reject tests/reject/channel_moved.fun 0201
check_reject tests/reject/channel_clone.fun 0101
check_reject tests/reject/send_non_channel.fun 0101
check_reject tests/reject/recv_non_channel.fun 0101
check_reject tests/reject/sleep_type.fun 0101
check_reject tests/reject/where_unknown_param.fun 0001
check_reject tests/reject/where_bound.fun 0104
check_reject tests/reject/trait_missing_method.fun 0104
check_reject tests/reject/trait_multi_bound_unmet.fun 0104 0102
check_reject tests/reject/trait_extra_method.fun 0104
check_reject tests/reject/trait_wrong_signature.fun 0104
check_reject tests/reject/trait_duplicate_impl.fun 0104
check_reject tests/reject/trait_duplicate_method.fun 0104
check_reject tests/reject/trait_unknown.fun 0104
check_reject tests/reject/trait_unknown_bound.fun 0104
check_reject tests/reject/trait_bound_unmet.fun 0104 0102
check_reject tests/reject/trait_ambiguous_method.fun 0104
check_reject tests/reject/trait_self_outside.fun 0104
check_reject tests/reject/trait_no_receiver.fun 0104
check_reject tests/reject/trait_generic_target.fun 0104 0101
check_reject tests/reject/borrow_mut_aliasing.fun 0301 0204
check_reject tests/reject/borrow_returned_alias.fun 0301
check_reject tests/reject/borrow_returned_realloc.fun 0301
check_reject tests/reject/borrow_nested_call_alias.fun 0301
check_reject tests/reject/borrow_method_nested_alias.fun 0301
check_reject tests/reject/borrow_iter_alias.fun 0301
check_reject tests/reject/return_local_ref.fun 0302 0203
check_reject tests/reject/iter_invalidation.fun 0301 0401
check_reject tests/reject/misc_type_errors.fun 0203 0301 0101 0102
check_reject tests/reject/loop_ref_escape.fun 0302
check_reject tests/reject/args_past_16.fun 0403
check_reject tests/reject/const_let.fun 0403
check_reject tests/reject/permit_empty.fun 0601
check_reject tests/reject/lifetime_mismatch.fun 0205
check_reject tests/reject/lifetime_through_call.fun 0205
check_reject tests/reject/lifetime_through_index.fun 0205
check_reject tests/reject/join_no_typearg.fun 0101
check_reject tests/reject/generic_recursion.fun 0101
out=$($W check tests/reject/generic_recursion.fun 2>&1)
n=$(printf '%s\n' "$out" | grep -c '^\[')
if [ "$n" -le 8 ]; then ok "runaway generic recursion reports few errors ($n)"; else bad "runaway generic recursion" "$n errors"; fi
if [ "$(printf '%s' "$out" | wc -c)" -le 4096 ]; then ok "runaway generic recursion stays short"; else bad "runaway generic recursion" "long output"; fi
check_reject tests/reject/lifetime_missing.fun 0206
check_reject tests/reject/thread_ref_param.fun 0101
check_reject tests/reject/generic_no_infer.fun 0101
check_reject tests/reject/generic_bad_arity.fun 0103
check_reject tests/reject/join_not_handle.fun 0101
check_reject tests/reject/generic_endless.fun 0001
check_reject tests/reject/suggestions.fun 0102 0101
suggestions=$($W check tests/reject/suggestions.fun 2>&1)
for hint in 'did you mean `Person`?' 'did you mean `count`?' 'did you mean `greet`?' 'did you mean `age`?'; do
    if echo "$suggestions" | grep -Fq "$hint"; then ok "suggestion: $hint"; else bad "suggestion: $hint" "missing hint"; fi
done
check_reject tests/reject/suggestion_precision.fun 0102 0101
precision=$($W check tests/reject/suggestion_precision.fun 2>&1)
if echo "$precision" | grep -Fq 'did you mean'; then bad "ambiguous/unrelated names" "emitted a guess"; else ok "ambiguous/unrelated names do not get guessed"; fi
if echo "$precision" | grep -Fq 'available fields: `cat`, `car`'; then ok "ambiguous fields list the real choices"; else bad "ambiguous fields" "missing field list"; fi
if echo "$precision" | grep -Fq 'check the spelling, or declare/import the function before calling it'; then ok "unrelated function gets a relevant fallback"; else bad "unrelated function fallback" "missing concise guidance"; fi

echo "== a rejected program must never run (no output, no side effects)"
out=$($W run examples/bad/use_after_move.fun 2>/dev/null); rc=$?
if [ $rc -eq 1 ] && [ -z "$out" ]; then ok "run refuses to start"; else bad "run refuses to start" "rc=$rc out=$out"; fi

echo "== runtime hard limits (second layer)"
check_limit() {
    f=$1; erc=$2; txt=$3; shift 3
    out=$($W run $f "$@" 2>&1); rc=$?
    if [ $rc -eq $erc ] && echo "$out" | grep -q "$txt"; then ok "$f -> $txt"; else bad "$f" "rc=$rc"; fi
}
check_limit examples/limits/runtime_bounds.fun 101 "index out of bounds"
check_limit examples/limits/runtime_overflow.fun 101 "integer overflow"
check_limit examples/limits/deep_recursion.fun 101 "stack depth limit" --max-stack=5000
check_limit examples/limits/memory_hog.fun 101 "memory limit exceeded" --max-mem=64
check_limit examples/limits/cpu_hog.fun 124 "CPU time limit" --max-cpu=1
check_limit examples/limits/output_flood.fun 101 "output limit exceeded" --max-out=1

echo "== sandbox: declared permissions must be granted"
out=$($W run examples/ok/files.fun 2>&1); rc=$?
if [ $rc -eq 3 ] && echo "$out" | grep -q "not granted"; then ok "fs permission denied by default"; else bad "fs permission" "rc=$rc"; fi

rm -f /tmp/codefun_err.$$
echo
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
