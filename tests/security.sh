#!/bin/sh
W="$(cd "$(dirname "$0")/.." && pwd)/codefun"
T=$(mktemp -d) || exit 1; cd "$T" || exit 1; mkdir data out mods
pass=0; fail=0
# macos has no timeout(1), and windows has no fifo, ulimit or unix modes
command -v timeout >/dev/null 2>&1 || timeout() { perl -e 'alarm shift; exec @ARGV' "$@"; }
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) unix= ;; *) unix=1 ;; esac
t() { if [ "$2" = "$3" ]; then pass=$((pass+1)); echo "  ok    $1"; else fail=$((fail+1)); echo "  FAIL  $1 (got $2, want $3)"; fi; }
rc() { "$@" >/dev/null 2>&1; echo $?; }
nest() { awk -v n="$1" 'BEGIN{for(i=0;i<n;i++)a=a"(";a=a"1";for(i=0;i<n;i++)a=a")";printf "fn main():\n    let a = %s\n    print(a)\n",a}'; }

i=1; : > b11.fun; while [ $i -le 17 ]; do echo "permit fs_write \"d${i}_\"" >> b11.fun; i=$((i+1)); done
printf 'fn main():\n    write_file("d17_x", "o")\n' >> b11.fun
t "B11 17th permit works" "$(rc $W run b11.fun --allow=fs_write)" 0
printf 'permit fs_write "data/"\nfn main():\n    write_file("data/x", "o")\n' > b12.fun
t "B12 emit-c needs --allow" "$(rc $W emit-c b12.fun)" 3
nest 500 > ok.fun; nest 501 > no.fun
t "B13 500 levels accepted" "$(rc $W check ok.fun)" 0
t "B13 501 levels rejected" "$(rc $W check no.fun)" 1
printf 'permit fs_write "data/"\nfn main():\n    let p = "data/../e"\n    write_file(p, "o")\n' > b14.fun
t "B14 let-bound path checked statically" "$(rc $W check b14.fun)" 1
if [ -n "$unix" ]; then
ln -s "$T/out" data/evil
printf 'permit fs_write "data/"\nfn main():\n    write_file("data/evil/x", "o")\n' > b15.fun
t "B15 symlinked dir denied" "$(rc $W run b15.fun --allow=fs_write)" 101
ln -s "$T/out/y" data/dangling
printf 'permit fs_write "data/"\nfn main():\n    write_file("data/dangling", "o")\n' > b15b.fun
t "B15 dangling symlink denied" "$(rc $W run b15b.fun --allow=fs_write)" 101
t "B15 nothing written outside" "$(ls out | wc -l | tr -d ' ')" 0
fi
i=0; while [ $i -le 4096 ]; do { [ $i -lt 4096 ] && echo "import m$((i+1))"; [ $i -eq 0 ] && printf 'fn main():\n    pass\n'; printf 'fn f():\n    pass\n'; } > mods/m$i.fun; i=$((i+1)); done
t "B16 4097 files rejected cleanly" "$(rc $W check mods/m0.fun)" 1

printf 'permit fs_write "data/"\nfn main():\n    write_file("data/keep", "")\n' > b17.fun; echo precious > data/keep
t "B17 max-file=0 refuses empty write" "$(rc $W run b17.fun --allow=fs_write --max-file=0)" 101
t "B17 file not truncated" "$(cat data/keep)" precious
printf 'fn main():\n    let mut s = to_str("a")\n    s += "b"\n    let v = [1, 2]\n    print(s, v[0])\n' > b18.fun
$W emit-c b18.fun > g.c 2>/dev/null
t "B18 generated C has no warnings" "$(cc -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -I"$(dirname "$W")/runtime" -c g.c -o g.o 2>&1 | grep -c warning)" 0
loop() { printf 'fn main():\n    let mut v = list[int]()\n    for i in 0..100000:\n%b        for j in 0..%s:\n%b    print(len(&v))\n' "$1" "$2" "$3" > n.fun; rc $W check n.fun; }
P='            push(&mut v, j)\n'
t "B19 nested growth rejected" "$(loop '' 1000 "$P")" 1
t "B19 small nested growth accepted" "$(loop '' 10 "$P")" 0
t "B19 cleared each round accepted" "$(loop '        clear(&mut v)\n' 1000 "$P")" 0
t "B19 conditional push accepted" "$(loop '' 1000 '            if j == 0:\n                push(&mut v, j)\n')" 0
t "B19 per-round list accepted" "$(loop '        let mut w = list[int]()\n' 1000 '            push(&mut w, j)\n')" 0

printf 'permit fs_write "data/"\nfn main():\n    let mut s = to_str("x")\n    for i in 0..20:\n        let c = clone(&s)\n        s += &c\n    write_file("data/full", &s)\n    write_file("data/keep", "")\n' > b20.fun; echo precious > data/keep
t "B20 used-up quota refuses empty write" "$(rc $W run b20.fun --allow=fs_write --max-file=1)" 101
t "B20 file not truncated" "$(cat data/keep)" precious
printf 'fn main():\n    print(1)\n' > h.fun
for o in max-mem max-out max-file; do
    t "B21 $o largest value ok" "$(rc $W run h.fun --$o=8796093022207)" 0
    t "B21 $o overflow rejected" "$(rc $W run h.fun --$o=8796093022208)" 2
done
t "B21 non-number rejected" "$(rc $W run h.fun --max-file=abc)" 2
t "B21 trailing junk rejected" "$(rc $W run h.fun --max-mem=5x)" 2

if [ -n "$unix" ] && [ -c /dev/full ]; then
    printf 'permit fs_write "/dev/full"\nfn main():\n    write_file("/dev/full", "data")\n' > b22.fun
    t "B22 failed write is an error" "$(rc $W run b22.fun --allow=fs_write)" 101
fi
mkdir dir
printf 'permit fs_read "dir"\nfn main():\n    print(read_file("dir"))\n' > b23.fun
t "B23 reading a directory is an error" "$($W run b23.fun --allow=fs_read 2>&1 | grep -c 'is a directory')" 1
t "B24 missing compiler named" "$(CODEFUN_CC=/no/such/cc $W run h.fun 2>&1 | grep -c 'set by CODEFUN_CC: not found')" 1

if [ -n "$unix" ] && [ -c /dev/full ]; then
    for c in run check emit-c; do
        $W $c h.fun >/dev/full 2>/dev/null; r=$?
        t "B25 $c > /dev/full fails" "$([ $r -ne 0 ] && echo fail)" fail
    done
fi
if [ -n "$unix" ]; then
printf 'permit fs_write "data/"\nfn main():\n    let mut s = to_str("x")\n    for i in 0..16:\n        let c = clone(&s)\n        s += &c\n    write_file("data/keep", &s)\n' > b26.fun; echo precious > data/keep
$W build b26.fun -o b26 --allow=fs_write >/dev/null
# built binary skips the grant check, ignore xfsz to get efbig
( trap '' XFSZ; ulimit -f 8; ./b26 2>/dev/null ); t "B26 failed write reports" $? 101
t "B26 old contents kept" "$(cat data/keep)" precious
t "B26 no temp file left" "$(ls -A data | grep -c codefun-)" 0
chmod 640 data/keep; $W run b26.fun --allow=fs_write; t "B26 mode preserved" "$(stat -c %a data/keep 2>/dev/null || stat -f %Lp data/keep)" 640
fi
if [ -n "$unix" ] && [ -r /proc/version ]; then
    printf 'permit fs_read "/proc/version"\nfn main():\n    let s = read_file("/proc/version")\n    print(len(&s) > 0)\n' > b27.fun
    t "B27 size-0 file read fully" "$($W run b27.fun --allow=fs_read)" true
fi
if [ -n "$unix" ]; then
mkfifo fifo
printf 'permit fs_read "fifo"\nfn main():\n    print(read_file("fifo"))\n' > b27b.fun
t "B27 FIFO rejected, no hang" "$(rc timeout 20 $W run b27b.fun --allow=fs_read)" 101
fi
mkdir src.fun
t "B28 directory as source file" "$($W check src.fun 2>&1 | grep -c 'cannot read')" 1
if [ -n "$unix" ]; then
printf 'permit fs_write "fifo"\nfn main():\n    write_file("fifo", "x")\n' > b29.fun
t "B29 FIFO write rejected, no hang" "$(rc timeout 20 $W run b29.fun --allow=fs_write)" 101
fi

evil='$(touch pwned).fun'
cp h.fun "$evil"; $W build "$evil" >/dev/null 2>&1
t "B30 source name not executed" "$([ -e pwned ] && echo ran || echo safe)" safe
$W build h.fun -o '`touch pwned2`' >/dev/null 2>&1
t "B30 -o value not executed" "$([ -e pwned2 ] && echo ran || echo safe)" safe
cp h.fun ./-dash.fun
t "B30 leading dash name builds" "$(rc $W build -dash.fun)" 0

chain() { awk -v n="$1" -v op="$2" -v v="$3" 'BEGIN{printf "fn main():\n    let a = %s\n    let b = a", v; for(i=0;i<n;i++)printf " %s a", op; printf "\n    print(b)\n"}'; }
chain 500 + 1 > c1.fun; chain 501 + 1 > c2.fun; chain 40000 + 1 > c3.fun
t "B32 500 chained + accepted" "$(rc $W check c1.fun)" 0
t "B32 501 chained + rejected" "$(rc $W check c2.fun)" 1
t "B32 40000 chained + rejected, no crash" "$(rc $W check c3.fun)" 1
chain 40000 '*' 1 > c4.fun; t "B32 40000 chained * rejected" "$(rc $W check c4.fun)" 1
chain 40000 and true > c5.fun; t "B32 40000 chained and rejected" "$(rc $W check c5.fun)" 1
chain 40000 or true > c6.fun; t "B32 40000 chained or rejected" "$(rc $W check c6.fun)" 1
awk 'BEGIN{printf "fn main():\n    let b = "; for(i=0;i<40000;i++)printf "not "; print "true\n    print(b)"}' > c7.fun
t "B32 40000 chained not rejected" "$(rc $W check c7.fun)" 1
awk 'BEGIN{printf "fn main():\n    let v = [1]\n    let b = v"; for(i=0;i<40000;i++)printf "[0]"; print "\n    print(b)"}' > c8.fun
t "B32 40000 chained index rejected" "$(rc $W check c8.fun)" 1
elifs() { awk -v n="$1" 'BEGIN{print "fn main():\n    let x = 1\n    if x == 0:\n        print(0)"; for(i=0;i<n;i++)print "    elif x == " i+2 ":\n        print(1)"; print "    else:\n        print(2)"}'; }
elifs 500 > e1.fun; elifs 501 > e2.fun; elifs 40000 > e3.fun
t "B32 500 elif accepted" "$(rc $W check e1.fun)" 0
t "B32 501 elif rejected" "$(rc $W check e2.fun)" 1
t "B32 40000 elif rejected, no crash" "$(rc $W check e3.fun)" 1

printf 'const a = b + 1\nconst b = a + 1\nfn main():\n    print(a)\n' > k1.fun
printf 'const a = a + 1\nfn main():\n    print(a)\n' > k2.fun
t "B34 const cycle rejected, no crash" "$(rc $W check k1.fun)" 1
t "B34 self reference rejected, no crash" "$(rc $W check k2.fun)" 1
t "B34 cycle also fails run" "$(rc $W run k1.fun)" 1
awk 'BEGIN{print "const c0 = 1"; for(i=1;i<60000;i++)print "const c" i " = c" i-1 " + 1"; print "fn main():\n    print(c59999)"}' > k3.fun
t "B35 60000 constants checked fast" "$(rc timeout 20 $W check k3.fun)" 0
krev() { awk -v n="$1" 'BEGIN{for(i=n;i>0;i--)print "const c" i " = c" i-1 " + 1"; print "const c0 = 1\nfn main():\n    print(c" n ")"}'; }
krev 999 > k4.fun; krev 60000 > k5.fun
t "B36 1000 constants used before declared" "$(rc $W check k4.fun)" 0
t "B36 60000 constants used before declared rejected, no crash" "$(rc $W check k5.fun)" 1

loopbrk() { printf 'fn main():\n    let mut v = list[int]()\n    while true:\n%b        push(&mut v, 1)\n    print(len(&v))\n' "$1" > lb.fun; rc $W check lb.fun; }
t "B37 break under constant false rejected" "$(loopbrk '        if false:\n            break\n')" 1
t "B37 break in dead else rejected" "$(loopbrk '        if true:\n            pass\n        else:\n            break\n')" 1
t "B37 break under constant true accepted" "$(loopbrk '        if true:\n            break\n')" 0
t "B37 break in live else accepted" "$(loopbrk '        if false:\n            pass\n        else:\n            break\n')" 0
t "B37 break under real condition accepted" "$(loopbrk '        if len(&v) > 3:\n            break\n')" 0
printf 'fn main():\n    let mut v = list[int]()\n    for i in -9000000000000000000..9000000000000000000:\n        push(&mut v, i)\n    print(len(&v))\n' > wide.fun
t "B38 range wider than int64 rejected" "$(rc $W check wide.fun)" 1
printf 'fn main():\n    let mut v = list[int]()\n    for i in 0..9223372036854775807:\n        push(&mut v, i)\n' > huge.fun
t "B38 message has no negative size" "$($W check huge.fun 2>&1 | grep -c -- '-8 bytes')" 0

printf 'fn grow(v: &mut list[int]):\n    push(v, 1)\n\nfn main():\n    let mut v = list[int]()\n    for i in 0..70000000:\n        grow(&mut v)\n    print(len(&v))\n' > hp1.fun
t "B39 growth through a helper rejected" "$(rc $W check hp1.fun)" 1
printf 'fn a(v: &mut list[int]):\n    b(v)\n\nfn b(v: &mut list[int]):\n    push(v, 1)\n\nfn main():\n    let mut v = list[int]()\n    for i in 0..70000000:\n        a(&mut v)\n    print(len(&v))\n' > hp2.fun
t "B39 growth through two helpers rejected" "$(rc $W check hp2.fun)" 1
printf 'fn app(s: &mut str):\n    *s += "x"\n\nfn main():\n    let mut s = to_str("a")\n    for i in 0..700000000:\n        app(&mut s)\n    print(len(&s))\n' > hp3.fun
t "B39 string growth through a helper rejected" "$(rc $W check hp3.fun)" 1
printf 'permit fs_write "data/"\nfn w(i: int):\n    write_file("data/x", "a")\n\nfn main():\n    for i in 0..100001:\n        w(i)\n' > hp4.fun
t "B39 file writes through a helper rejected" "$(rc $W check hp4.fun)" 1
printf 'fn local(n: int) -> int:\n    let mut w = list[int]()\n    push(&mut w, n)\n    return len(&w)\n\nfn main():\n    let mut t = 0\n    for i in 0..70000000:\n        t += local(i)\n    print(t)\n' > hp5.fun
t "B39 helper with its own list accepted" "$(rc $W check hp5.fun)" 0
printf 'fn grow(v: &mut list[int]):\n    push(v, 1)\n\nfn main():\n    let mut v = list[int]()\n    for i in 0..1000:\n        grow(&mut v)\n    print(len(&v))\n' > hp6.fun
t "B39 small loop through a helper accepted" "$(rc $W check hp6.fun)" 0
printf 'fn grow(v: &mut list[int]):\n    push(v, 1)\n\nfn main():\n    for i in 0..70000000:\n        let mut w = list[int]()\n        grow(&mut w)\n        print(len(&w))\n' > hp7.fun
t "B39 list made inside the loop accepted" "$(rc $W check hp7.fun)" 0
printf 'fn peek(v: &list[int]) -> int:\n    return len(v)\n\nfn main():\n    let mut v = list[int]()\n    push(&mut v, 1)\n    let mut t = 0\n    for i in 0..70000000:\n        t += peek(&v)\n    print(t)\n' > hp8.fun
t "B39 read-only helper accepted" "$(rc $W check hp8.fun)" 0

awk 'BEGIN{for(i=0;i<60000;i++)print "fn f" i "(v: &mut list[int]):\n    pass\n"; print "fn main():\n    let mut v = list[int]()\n    f0(&mut v)\n    print(len(&v))"}' > m1.fun
t "B40 60000 functions checked fast" "$(rc timeout 20 $W check m1.fun)" 0
awk 'BEGIN{for(i=0;i<60000;i++)print "fn f" i "(v: &mut list[int]):\n    f" i+1 "(v)\n"; print "fn f60000(v: &mut list[int]):\n    push(v, 1)\n\nfn main():\n    let mut v = list[int]()\n    f0(&mut v)\n    print(len(&v))"}' > m2.fun
t "B40 60000 chained functions checked fast" "$(rc timeout 20 $W check m2.fun)" 0
awk 'BEGIN{for(i=0;i<60000;i++)print "fn f" i "(n: int):\n    f" i+1 "(n)\n"; print "fn f60000(n: int):\n    f0(n)\n\nfn main():\n    f0(1)"}' > m3.fun
t "B40 endless cycle through 60001 functions rejected" "$(rc timeout 20 $W check m3.fun)" 1
printf 'fn a(n: int):\n    b(n)\n\nfn b(n: int):\n    a(n)\n\nfn main():\n    a(1)\n' > m4.fun
t "B40 two function cycle rejected" "$(rc $W check m4.fun)" 1
t "B40 long cycle reported once" "$($W check m3.fun 2>&1 | grep -c 'infinite recursion')" 1

big() { awk -v n="$1" -v g="$2" 'BEGIN{printf "fn big("; for(i=0;i<n;i++)printf "%sa%d: &mut list[int]", (i?", ":""), i; print "):"; printf "    push(a%d, 1)\n\nfn main():\n", g; for(i=0;i<n;i++)printf "    let mut v%d = list[int]()\n", i; print "    for i in 0..70000000:"; printf "        big("; for(i=0;i<n;i++)printf "%s&mut v%d", (i?", ":""), i; print ")"}'; }
big 100 63 > g63.fun; big 100 64 > g64.fun; big 100 99 > g99.fun
t "B43 grown param 63 rejected" "$(rc $W check g63.fun)" 1
t "B43 grown param 64 rejected" "$(rc $W check g64.fun)" 1
t "B43 grown param 99 rejected" "$(rc $W check g99.fun)" 1

rec() { printf 'fn f(n: int):\n%b    f(n)\n\nfn main():\n    f(1)\n' "$1" > rc.fun; rc $W check rc.fun; }
t "B44 base case under if false rejected" "$(rec '    if false:\n        return\n')" 1
t "B44 base case in else of if true rejected" "$(rec '    if true:\n        pass\n    else:\n        return\n')" 1
t "B44 base case under if true accepted" "$(rec '    if true:\n        return\n')" 0
t "B44 base case in else of if false accepted" "$(rec '    if false:\n        pass\n    else:\n        return\n')" 0
t "B44 base case under a real condition accepted" "$(rec '    if n > 3:\n        return\n')" 0

printf 'fn main():\n    print(-9223372036854775808)\n' > ng1.fun
printf 'fn main():\n    print(--9223372036854775808)\n' > ng2.fun
printf 'fn main():\n    print(-(-9223372036854775808))\n' > ng3.fun
t "B45 smallest int literal accepted" "$(rc $W check ng1.fun)" 0
t "B45 double negation of it rejected" "$(rc $W check ng2.fun)" 1
t "B45 parenthesised negation rejected" "$(rc $W check ng3.fun)" 1
dead() { printf 'fn main():\n    let mut v = list[int]()\n%b    for i in 0..9000000000:\n        if %s:\n            push(&mut v, i)\n    print(len(&v))\n' "$1" "$2" > dl.fun; rc $W check dl.fun; }
t "B46 push under if false accepted" "$(dead '' false)" 0
t "B46 push under constant false let accepted" "$(dead '    let no = false\n' no)" 0
t "B46 push under if true rejected" "$(dead '' true)" 1
t "B46 push under a real condition rejected" "$(dead '' 'i > 3')" 1
printf 'fn grow(v: &mut list[int]):\n    if false:\n        push(v, 1)\n\nfn main():\n    let mut v = list[int]()\n    for i in 0..70000000:\n        grow(&mut v)\n    print(len(&v))\n' > dl2.fun
t "B46 helper that only grows in a dead branch accepted" "$(rc $W check dl2.fun)" 0
printf 'const K = 1\nconst K = 2\nfn main():\n    print(K)\n' > dc.fun
t "B47 duplicate constant rejected" "$(rc $W check dc.fun)" 1

inner() { printf 'fn main():\n    let mut v = list[int]()\n    for i in 0..9000000000:\n        %s:\n            push(&mut v, i)\n    print(len(&v))\n' "$1" > in.fun; rc $W check in.fun; }
t "B48 nested while false accepted" "$(inner 'while false')" 0
t "B48 nested while true rejected" "$(inner 'while true')" 1
t "B49 nested empty range accepted" "$(inner 'for j in 0..0')" 0
t "B49 nested reversed range accepted" "$(inner 'for j in 5..2')" 0
t "B49 nested range of one rejected" "$(inner 'for j in 0..1')" 1

schain() { awk -v n="$1" 'BEGIN{for(i=0;i<n;i++)print "struct S" i ":\n    x: S" i+1 "\n"; print "struct S" n ":\n    x: int\n\nfn f(a: [S0; 2]):\n    pass\n\nfn main():\n    pass"}'; }
schain 500 > sc1.fun; schain 501 > sc2.fun; schain 300000 > sc3.fun
t "B50 500 nested structs checked" "$(rc $W check sc1.fun)" 0
t "B50 501 nested structs rejected" "$(rc $W check sc2.fun)" 1
t "B50 300000 nested structs rejected, no crash" "$(rc $W check sc3.fun)" 1

printf 'struct A:\n    x: [A; 2]\n\nfn main():\n    pass\n' > ty1.fun
printf 'struct A:\n    b: B\n\nstruct B:\n    a: [A; 2]\n\nfn main():\n    pass\n' > ty2.fun
t "B51 struct holding an array of itself rejected, no crash" "$(rc $W check ty1.fun)" 1
t "B51 cycle through two structs and an array rejected" "$(rc $W check ty2.fun)" 1
t "B51 cycle is reported as a recursive struct" "$($W check ty1.fun 2>&1 | grep -c 'infinite size')" 1
fan() { awk -v n="$1" 'BEGIN{print "struct S" n ":\n    x: int\n"; for(i=n-1;i>=0;i--)print "struct S" i ":\n    a: S" i+1 "\n    b: S" i+1 "\n"; print "fn f(v: [S0; 2]):\n    pass\n\nfn main():\n    pass"}'; }
fan 45 > ty3.fun
t "B51 fan-out of 45 levels checked fast" "$(rc timeout 20 $W check ty3.fun | tr -d '\n')" 1
printf 'struct P:\n    a: int\n    b: int\n\nfn f(v: [P; 4]):\n    pass\n\nfn main():\n    pass\n' > ty4.fun
t "B51 ordinary struct array accepted" "$(rc $W check ty4.fun)" 0

mkdir mods2; i=1
while [ $i -le 2100 ]; do
    if [ $i -lt 2100 ]; then printf 'import m%d\nfn f():\n    m%d.f()\n' $((i+1)) $((i+1)) > mods2/m$i.fun
    else printf 'fn f():\n    let mut z = 0\n    for i in 0..1:\n        z += i\n    print(1 / z)\n' > mods2/m$i.fun; fi
    i=$((i+1))
done
printf 'import m1\nfn main():\n    m1.f()\n' > mods2/main.fun
t "B52 error position kept in file 2100" "$($W run mods2/main.fun 2>&1 | grep -c 'm2100.fun:5')" 1

bigst() { awk -v n="$1" 'BEGIN{print "struct Big:"; for(i=0;i<n;i++)print "    a" i ": [int; 100000]"; print "\nfn main():\n    print(1)"}'; }
bigst 12 > bs1.fun; bigst 1 > bs2.fun; bigst 1311 > bs3.fun
t "B53 struct of 12 big arrays rejected" "$(rc $W check bs1.fun)" 1
t "B53 struct of one big array accepted" "$(rc $W check bs2.fun)" 0
t "B53 struct holding 1 MiB accepted" "$(printf 'struct P:\n    a: [int; 131072]\n\nfn main():\n    print(1)\n' > bs4.fun; rc $W check bs4.fun)" 0
t "B53 struct just over 1 MiB rejected" "$(printf 'struct P:\n    a: [int; 65536]\n    b: [int; 65537]\n\nfn main():\n    print(1)\n' > bs5.fun; rc $W check bs5.fun)" 1
t "B53 reported once" "$($W check bs1.fun 2>&1 | grep -c '^\[[0-9]')" 1
t "B53 list fields do not count" "$(printf 'struct L:\n    a: list[int]\n    b: list[int]\n\nfn main():\n    print(1)\n' > bs6.fun; rc $W check bs6.fun)" 0

printf 'fn f():\n    for i in 1..2:\n        f()\n\nfn main():\n    f()\n' > rl1.fun
printf 'fn f(n: int):\n    for i in 0..2:\n        if n == 0:\n            break\n        f(n - 1)\n\nfn main():\n    f(3)\n' > rl2.fun
t "B55 recursion inside a loop that always runs rejected" "$(rc $W check rl1.fun)" 1
t "B55 loop left by break before the call accepted" "$(rc $W check rl2.fun)" 0

m='fn main():\n    let mut s = to_str(1)\n'
printf "fn t(s: str) -> int:\n    return 1\n\n$m    print(s, t(s))\n" > al1.fun
printf "fn g(s: &mut str) -> int:\n    *s += \"x\"\n    return 1\n\n$m    let r = &s\n    print(*r, g(&mut s))\n" > al2.fun
printf "fn f(a: &mut str, b: str):\n    *a += b\n\n$m    f(&mut s, s)\n" > al3.fun
t "B56 move while an operand borrows it rejected" "$(rc $W check al1.fun)" 1
t "B57 mutation behind a live reference operand rejected" "$(rc $W check al2.fun)" 1
t "B58 move after mutable borrow in the same call rejected" "$(rc $W check al3.fun)" 1

awk 'BEGIN { print "fn main():\n    let mut a = 0"; for (i = 0; i < 20000; i++) print "    for i in 0..2:\n        a += 1" }' > lp.fun
t "B59 many loops do not exhaust memory" "$( (ulimit -v 1000000 2>/dev/null; rc timeout 20 $W check lp.fun) | tr -d '\n')" 1

# calling C
mkdir ffi
cat > ffi/helpers.c <<'EOF'
#include <stdint.h>
#include <string.h>
int64_t add64(int64_t a, int64_t b) { return a + b; }
double scale(double x, double k) { return x * k; }
int twice(int x) { return x * 2; }
int64_t slen(const char *s) { return (int64_t)strlen(s); }
EOF
printf 'permit ffi "helpers.c"\nextern fn add64(a: int, b: int) -> int\nextern fn scale(x: float, k: float) -> float\nextern fn twice(x: c_int) -> c_int\nextern fn slen(s: &str) -> int\nfn main():\n    let s = to_str("hello")\n    print(add64(40, 2), scale(1.5, 4.0), twice(21), slen(&s), slen("abc"))\n' > ffi/p1.fun
t "B60 C call needs the grant" "$(rc $W run ffi/p1.fun)" 3
t "B60 emit-c needs the grant too" "$(rc $W emit-c ffi/p1.fun)" 3
t "B60 check needs no grant" "$(rc $W check ffi/p1.fun)" 0
t "B60 int, float, c_int and string arguments" "$($W run ffi/p1.fun --allow=ffi 2>&1)" "42 6.0 42 5 3"
$W build ffi/p1.fun -o ffi/p1bin --allow=ffi >/dev/null 2>&1
t "B60 built program runs without the compiler flags" "$(./ffi/p1bin 2>&1)" "42 6.0 42 5 3"
t "B60 C string conversion is cleaned up" "$(rc $W run ffi/p1.fun --allow=ffi --leak-check)" 0
cat > ffi/len.c <<'EOF'
#include <stdint.h>
#include <string.h>
int64_t slen(const char *s) { return (int64_t)strlen(s); }
EOF
awk 'BEGIN { printf "permit ffi \"len.c\"\nextern fn slen(s: &str) -> int\nfn main():\n    print(slen(\""; for (i = 0; i < 1100000; i++) printf "x"; print "\"))" }' > ffi/p10.fun
t "B60 C string copies count against the memory limit" "$(rc $W run ffi/p10.fun --allow=ffi --max-mem=1)" 101
printf 'permit ffi "m"\nextern fn floor(x: float) -> float\nfn main():\n    print(floor(3.7))\n' > ffi/p2.fun
t "B61 system library by name" "$($W run ffi/p2.fun --allow=ffi 2>&1)" "3.0"
printf 'extern fn add64(a: int, b: int) -> int\nfn main():\n    print(add64(1, 2))\n' > ffi/p3.fun
t "B62 extern without permit rejected" "$(rc $W check ffi/p3.fun)" 1
for spec in '../x.c' '/abs.c' '-lfoo' 'a b' 'sub/lib' 'C:x.c' ''; do
    printf 'permit ffi "%s"\nfn main():\n    print(1)\n' "$spec" > ffi/p4.fun
    t "B62 library spec '$spec' rejected" "$(rc $W check ffi/p4.fun)" 1
done
printf 'permit ffi "m"\nextern fn a(x: list[int]) -> int\nextern fn b(x: &mut str)\nextern fn c() -> str\nextern fn d(mut x: int)\nfn main():\n    print(1)\n' > ffi/p5.fun
t "B63 types that cannot go to C rejected" "$($W check ffi/p5.fun 2>&1 | grep -c '^\[[0-9]')" 4
printf 'permit ffi "helpers.c"\nextern fn twice(x: c_int) -> c_int\nfn main():\n    let mut big = 1\n    for i in 0..40:\n        big *= 2\n    print(twice(big))\n' > ffi/p6.fun
t "B63 value too big for a C int is an error" "$(rc $W run ffi/p6.fun --allow=ffi)" 101
printf 'permit ffi "nothere.c"\nextern fn foo() -> int\nfn main():\n    print(foo())\n' > ffi/p7.fun
t "B63 missing C file reported" "$(rc $W run ffi/p7.fun --allow=ffi)" 2
printf 'extern fn add64(a: int, b: int) -> int\nfn go() -> int:\n    return add64(5, 6)\n' > ffi/cl.fun
printf 'permit ffi "helpers.c"\nimport cl\nfn main():\n    print(cl.go())\n' > ffi/p8.fun
t "B64 extern declared in a module" "$($W run ffi/p8.fun --allow=ffi 2>&1)" 11
printf 'permit ffi "m"\nfn go() -> int:\n    return 1\n' > ffi/cl2.fun
printf 'import cl2\nfn main():\n    print(cl2.go())\n' > ffi/p9.fun
t "B64 a module cannot grant itself C access" "$(rc $W check ffi/p9.fun)" 1

mkdir res
cat > res/h.c <<'C'
#include <stdint.h>
#include <stdio.h>
int64_t open_h(int64_t n) { return n; }
void close_h(int64_t h) { printf("close %lld\n", (long long)h); fflush(stdout); }
int64_t peek(int64_t h) { return h; }
void take(int64_t h) { printf("taken %lld\n", (long long)h); fflush(stdout); }
C
hd='permit ffi "h.c"\nextern type H = close_h\nextern fn open_h(n: int) -> H\nextern fn peek(h: &H) -> int\nextern fn take(h: H)\nstruct Box:\n    h: H\nfn main():\n'
res() { printf "$hd$2" > res/$1.fun; }
out() { $W run res/$1.fun --allow=ffi --leak-check 2>&1 | grep -v "^codefun: leak check passed" | tr '\n' ' '; }
res ok '    let a = open_h(1)\n    print(peek(&a))\n    let b = a\n    take(open_h(2))\n'
t "B65 closed once, not when C takes it" "$(out ok)" "1 taken 2 close 1 "
res mv '    let a = open_h(1)\n    take(a)\n    print(peek(&a))\n'
t "B66 use after give rejected" "$(rc $W check res/mv.fun)" 1
res br '    let a = open_h(1)\n    let r = &a\n    take(a)\n    print(peek(r))\n'
t "B67 give while borrowed rejected" "$(rc $W check res/br.fun)" 1
res cl '    let a = open_h(1)\n    let b = clone(&a)\n'
t "B68 clone rejected" "$(rc $W check res/cl.fun)" 1
res cll '    let mut v = list[Box]()\n    push(&mut v, Box(open_h(1)))\n    let w = clone(&v)\n'
t "B68 clone of a list holding handles rejected" "$(rc $W check res/cll.fun)" 1
res mk '    let a = H()\n'
t "B69 forging a handle rejected" "$(rc $W check res/mk.fun)" 1
res nl '    let a = open_h(0)\n'
t "B70 null handle stops the program" "$(rc $W run res/nl.fun --allow=ffi)" 101
res ls '    let mut v = list[Box]()\n    push(&mut v, Box(open_h(3)))\n    push(&mut v, Box(open_h(4)))\n'
t "B71 handles in a list are closed" "$(out ls)" "close 3 close 4 "
res ow '    let mut a = open_h(5)\n    a = open_h(6)\n    print(0)\n'
t "B72 overwritten handle is closed" "$(out ow)" "close 5 0 close 6 "
res tmp '    print(peek(&open_h(7)))\n'
t "B73 borrowing a temporary handle rejected" "$(rc $W check res/tmp.fun)" 1

for n in 16 17; do
    printf 'permit ffi "m"\nextern fn f(%s)\nfn main():\n    pass\n' "$(seq -s, -f 'a%g: &str' $n)" > s$n.fun
done
t "B74 16 strings to C accepted" "$(rc $W check s16.fun)" 0
t "B74 17 strings to C rejected" "$(rc $W check s17.fun)" 1

# generics
printf 'fn grow[T](v: T):\n    grow(list[T]())\n\nfn main():\n    grow(1)\n' > g1.fun
t "B75 endless generic expansion stopped" "$(rc timeout 30 $W check g1.fun)" 1
t "B75 reported once, as a limit" "$($W check g1.fun 2>&1 | grep -c '^\[0001\]')" 1
awk 'BEGIN { printf "fn main():\n    let v: "; for (i = 0; i < 200; i++) printf "list["; printf "int"; for (i = 0; i < 200; i++) printf "]"; printf " = list["; for (i = 0; i < 200; i++) printf "list["; printf "int"; for (i = 0; i < 200; i++) printf "]"; printf "]()\n    print(1)\n" }' > g2.fun
t "B75 deeply nested generic type rejected cleanly" "$(rc timeout 20 $W check g2.fun)" 1
awk 'BEGIN { print "struct P[T]:\n    a: T\n"; print "fn id[T](v: T) -> T:\n    return v\n"; print "fn main():"; for (i = 0; i < 120; i++) print "    let p" i " = id(" i ")" }' > g3.fun
t "B75 many specializations accepted" "$(rc timeout 30 $W check g3.fun)" 0
printf 'struct Box[T]:\n    v: T\n\nfn main():\n    let b = Box("a")\n    print(b.v)\n' > g4.fun
t "B75 a reference as a struct type argument is rejected" "$(rc $W check g4.fun)" 1

# threads
printf 'fn hog(n: int) -> int:\n    let mut v = list[int]()\n    let mut i = 0\n    while i < n:\n        push(&mut v, i)\n        i += 1\n    return len(&v)\n\nfn main():\n    let a = spawn(hog, 4000000)\n    let b = spawn(hog, 4000000)\n    print(join(a), join(b))\n' > th1.fun
t "B76 threads share the memory limit" "$(rc $W run th1.fun --max-mem=32)" 101
printf 'fn boom(n: int) -> int:\n    let d = n - n\n    return n / d\n\nfn main():\n    let h = spawn(boom, 1)\n    join(h)\n' > th2.fun
t "B76 a panic in a worker stops the program" "$(rc $W run th2.fun)" 101
printf 'fn work(n: int) -> int:\n    return n\n\nfn main():\n    let h = spawn(work, 1)\n    print("no join")\n' > th3.fun
t "B76 an unjoined thread leaves no leak" "$(rc $W run th3.fun --leak-check)" 0
printf 'fn work(n: int) -> int:\n    return n\n\nfn main():\n    let h = spawn(work, 1)\n    let g = h\n    print(join(h))\n' > th4.fun
t "B76 a handle cannot be copied" "$(rc $W check th4.fun)" 1
printf 'fn talk(text: str):\n    print(text)\n\nfn main():\n    let s = to_str("shared")\n    let h = spawn(talk, s)\n    print(s)\n    join(h)\n' > th5.fun
t "B76 a moved string cannot be used by the parent" "$(rc $W check th5.fun)" 1
awk 'BEGIN { print "fn work(n: int) -> int:\n    return n * n"; print "fn main():"; for (i = 0; i < 200; i++) print "    let h" i " = spawn(work, " i ")"; print "    let mut total = 0"; for (i = 0; i < 200; i++) print "    total += join(h" i ")"; print "    print(total)" }' > th6.fun
t "B76 200 threads joined in order" "$($W run th6.fun 2>&1)" "2646700"

printf 'fn work(n: int) -> int:\n    return n\n\nfn main():\n    let h = spawn(work, 1)\n    print(join(h))\n' > th7.fun
t "B77 a handle type without its argument is rejected" "$(rc $W check th7.fun)" 0
printf 'fn main():\n    let h: JoinHandle = 1\n    print(h)\n' > th8.fun
t "B77 bare JoinHandle rejected" "$(rc $W check th8.fun)" 1
printf 'permit fs_write "data/"\nfn hog(rounds: int) -> int:\n    let mut big = to_str("")\n    let mut i = 0\n    while i < 100:\n        big += "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"\n        i += 1\n    let mut j = 0\n    while j < rounds:\n        write_file("data/x.txt", &big)\n        j += 1\n    return j\n\nfn main():\n    let a = spawn(hog, 40)\n    let b = spawn(hog, 40)\n    let c = spawn(hog, 40)\n    let d = spawn(hog, 40)\n    let e = spawn(hog, 40)\n    let f = spawn(hog, 40)\n    let g = spawn(hog, 40)\n    let h = spawn(hog, 40)\n    print(join(a), join(b), join(c), join(d), join(e), join(f), join(g), join(h))\n' > th9.fun
out=$($W run th9.fun --allow=fs_write --max-file=1 2>&1); rc=$?
t "B77 the file quota holds across threads" "$rc" 101
t "B77 the quota error is never garbled" "$(printf '%s' "$out" | grep -c 'runtime error: codefun:')" 0

printf 'fn deep(n: int) -> int:\n    if n == 0:\n        return 0\n    return 1 + deep(n - 1)\n\nfn worker(k: int) -> int:\n    return deep(100000000)\n\nfn main():\n    let h = spawn(worker, 0)\n    print(join(h))\n' > th10.fun
out=$($W run th10.fun --max-stack=100000000 2>&1); rc=$?
t "B78 a worker that runs out of stack reports it" "$rc" 101
t "B78 the report says the stack is exhausted" "$(printf '%s' "$out" | grep -c 'stack exhausted')" 1
printf 'fn deep(n: int) -> int:\n    if n == 0:\n        return 0\n    return deep(n - 1)\n\nfn main():\n    print(deep(19999))\n' > st1.fun
t "B78 deep recursion still fits the default limit" "$(rc $W run st1.fun)" 0

cd /; rm -rf "$T"
echo "$pass passed, $fail failed"; [ $fail -eq 0 ]
