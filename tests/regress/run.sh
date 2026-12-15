#!/bin/sh
# sh tests/regress/run.sh
# CODEFUN=/path/to/codefun to pick a binary
cd "$(dirname "$0")" || exit 1
CODEFUN=${CODEFUN:-../../codefun}
# macos has no timeout(1)
command -v timeout >/dev/null 2>&1 || timeout() { perl -e 'alarm shift; exec @ARGV' "$@"; }
[ -x "$CODEFUN" ] || { echo "codefun binary not found (set CODEFUN=...)"; exit 2; }

pass=0; fail=0
ok()   { pass=$((pass+1)); printf '  FIXED   %s\n' "$1"; }
bad()  { fail=$((fail+1)); printf '  BUG     %s  (%s)\n' "$1" "$2"; }
tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT

echo "== CodeFun bug regression tests =="
echo "   binary: $CODEFUN"
echo

out=$($CODEFUN check B01_loop_ref_escape/main.fun 2>&1); rc=$?
if [ $rc -eq 1 ] && echo "$out" | grep -q "0302"; then
    ok "B01 loop-ref escape"
else
    bad "B01 loop-ref escape" "expect reject 0301/0302 (rc=1), got rc=$rc"
fi

mkdir -p "$tmp/b02"
i=1
while [ $i -le 64 ]; do printf 'fn f%d():\n    pass\n' "$i" > "$tmp/b02/m$i.fun"; i=$((i+1)); done
{ i=1; while [ $i -le 64 ]; do echo "import m$i"; i=$((i+1)); done
  echo; echo 'fn main():'; echo '    print("ok")'; } > "$tmp/b02/main.fun"
timeout 30 $CODEFUN check "$tmp/b02/main.fun" >/dev/null 2>&1; rc=$?
if [ $rc -eq 0 ]; then
    ok "B02 g_files[64] overflow (65 files)"
else
    bad "B02 g_files[64] overflow (65 files)" "valid program must be accepted, got rc=$rc (139=SIGSEGV)"
fi

mkdir -p "$tmp/b03"
{ echo 'fn main():'
  echo '    let mut i = 0'
  d=1
  while [ $d -le 24 ]; do
    sp=$(printf '%*s' $((d*4)) '')
    echo "${sp}while i < 100:"
    echo "${sp}    i += 1"
    d=$((d+1))
  done
  echo '    print(i)'; } > "$tmp/b03/nested24.fun"
timeout 60 $CODEFUN check "$tmp/b03/nested24.fun" >/dev/null 2>&1; rc=$?
if [ $rc -eq 0 ]; then
    ok "B03 nested-loop analysis blow-up (depth 24)"
else
    bad "B03 nested-loop analysis blow-up (depth 24)" "expect rc=0, got rc=$rc (137=OOM-kill)"
fi

out=$($CODEFUN check B04a_double_load/app.fun 2>&1); rc=$?
if [ $rc -eq 0 ] && echo "$out" | grep -q "3 functions analysed"; then
    ok "B04a entry file loaded twice (circular import)"
else
    bad "B04a entry file loaded twice (circular import)" "expect '3 functions analysed', got rc=$rc: $(echo "$out" | grep -o '[0-9]* functions analysed')"
fi

out=$($CODEFUN check B04b_struct_split/app.fun 2>&1); rc=$?
if [ $rc -eq 0 ]; then
    ok "B04b struct identity split (S vs app.S)"
else
    bad "B04b struct identity split (S vs app.S)" "valid program rejected (rc=$rc): $(echo "$out" | grep -m1 'error\[')"
fi

out=$($CODEFUN run B05_len_leak/len_leak.fun --leak-check 2>&1); rc=$?
if [ $rc -eq 0 ] && echo "$out" | grep -q "leak check passed"; then
    ok "B05 len(temp array) leak"
else
    bad "B05 len(temp array) leak" "expect rc=0 + leak check passed, got rc=$rc"
fi

{ printf 'fn main():\n    print('; i=1
  while [ $i -le 20000 ]; do printf '('; i=$((i+1)); done
  printf '1'; i=1
  while [ $i -le 20000 ]; do printf ')'; i=$((i+1)); done
  printf ')\n'; } > "$tmp/b06_deep.fun"
timeout 30 $CODEFUN check "$tmp/b06_deep.fun" >/dev/null 2>&1; rc=$?
if [ $rc -eq 0 ] || [ $rc -eq 1 ]; then
    ok "B06 parser stack overflow (deep expression)"
else
    bad "B06 parser stack overflow (deep expression)" "expect graceful rc=0/1, got rc=$rc (139=SIGSEGV)"
fi

out=$($CODEFUN check B07_empty_perm/empty_perm.fun 2>&1); rc=$?
if [ $rc -eq 1 ]; then
    ok "B07 empty permit prefix grants everything"
else
    bad "B07 empty permit prefix grants everything" "expect reject (rc=1), got rc=$rc"
fi

out=$(timeout 8 $CODEFUN run B08_cpu0/cpu0_spin.fun --max-cpu=0 2>&1); rc=$?
if [ $rc -eq 2 ]; then
    ok "B08 --max-cpu=0 disables the CPU limit"
else
    bad "B08 --max-cpu=0 disables the CPU limit" "expect usage error rc=2, got rc=$rc"
fi

for t in B09a_print_order2args/print2 B09b_print_order70args/print70; do
    case "$t" in *print2*) lbl="B09 print order, 2 args (control)";; *) lbl="B09 print order, 70 args";; esac
    out=$($CODEFUN run "$t.fun" 2>&1)
    if echo "$out" | grep -q "G"; then
        bad "$lbl" "g() ran before arg0 overflowed (order broken)"
    else
        ok "$lbl"
    fi
done

d=$(mktemp -d)
awk 'BEGIN { for (i = 0; i < 10000; i++) printf "fn f%d():\n    f%d()\n\n", i, i + 1
             printf "fn f10000():\n    print(\"x\")\n\nfn main():\n    f0()\n" }' > "$d/chain.fun"
timeout 10 $CODEFUN emit-c "$d/chain.fun" >/dev/null 2>&1; rc=$?
if [ $rc -eq 0 ]; then
    ok "B54 emit-c on a 10000-function call chain"
else
    bad "B54 emit-c on a 10000-function call chain" "expect rc=0 within 10s, got rc=$rc"
fi
rm -rf "$d"

echo
echo "== summary: $pass passed (correct behaviour), $fail failed (bug still present) =="
[ $fail -eq 0 ]
