# CodeFun language specification

CodeFun is a statically typed language with Python-like syntax and ownership-based memory management. Before a program
runs, the compiler checks all of it, including functions that are never called. If it finds a problem, nothing runs.

This document describes the grammar, the types, the ownership rules and what gets checked, both before and during a run.

## 1. Lexical structure

* Blocks use **indentation** (spaces only; tabs are an error). No braces, no semicolons.
* Files are UTF-8. A leading byte-order mark and Windows line endings are accepted, so an editor that adds them cannot break a program.
* `#` starts a comment. Newlines inside `()` / `[]` do not end a statement.
* Keywords (30): `let mut fn if elif else while for in return break continue struct const import permit extern list pass true false and or not trait impl async await channel where`
* A **lifetime** is written `'a`: an apostrophe followed by a name. Lifetimes appear only in brackets (`fn f['a](...)`)
  and in reference types (`&'a str`, `&'a mut int`); see section 13.
* Literals: `42`, `3.14`, `1e9`, `true`, `"text\n"` (escapes `\n \t \r \0 \\ \"`).
  A string literal has type `&str`.

## 2. Grammar (EBNF)

```
program    = { fn | extern | externtype | struct | trait | impl | const | import | permit } ;
externtype = "extern" "type" IDENT "=" IDENT NEWLINE ;   (* C handle and its close function *)
import     = "import" IDENT NEWLINE ;                 (* loads IDENT.fun next to this file *)
permit     = "permit" IDENT STRING NEWLINE ;          (* fs_read | fs_write | ffi, main file only *)
extern     = "extern" "fn" IDENT "(" [ eparam { "," eparam } ] ")" ["->" etype] NEWLINE ;   (* implemented in C *)
eparam     = IDENT ":" etype ;
etype      = "int" | "float" | "c_int" | "&" "str" | IDENT | "&" IDENT ;
                                             (* IDENT is an `extern type` handle; other named types are rejected *)
const      = "const" IDENT [":" type] "=" expr NEWLINE ;
struct     = "struct" IDENT [ tparams ] [ where ] ":" NEWLINE INDENT { IDENT ":" type NEWLINE } DEDENT ;
trait      = "trait" IDENT ":" NEWLINE INDENT { methodsig } DEDENT ;
methodsig  = "fn" IDENT "(" [ param { "," param } ] ")" ["->" type] NEWLINE ;   (* no body, section 15 *)
impl       = "impl" tname "for" tname ":" NEWLINE INDENT { fn } DEDENT ;
tname      = IDENT [ "." IDENT ] ;                    (* module-qualified, section 6 *)
fn         = ["async"] "fn" IDENT [ tparams ] "(" [ param { "," param } ] ")" ["->" type] [ where ] ":" block ;
where      = "where" IDENT ":" bounds { "," IDENT ":" bounds } ;
bounds     = trait { "+" trait } ;
tparams    = "[" tparam { "," tparam } "]" ;           (* type and lifetime parameters, section 12 and 13 *)
tparam     = IDENT [ ":" tname { "+" tname } ] | "'" IDENT ;   (* trait bounds, section 15 *)
param      = ["mut"] IDENT ":" type ;
block      = NEWLINE INDENT { stmt } DEDENT ;

stmt       = "let" ["mut"] IDENT [":" type] ["=" expr] NEWLINE
           | place ("=" | "+=" | "-=" | "*=" | "/=" | "%=") expr NEWLINE
           | expr NEWLINE                              (* must be a call *)
           | "if" expr ":" block { "elif" expr ":" block } ["else" ":" block]
           | "while" expr ":" block
           | "for" IDENT "in" expr [".." expr] ":" block
           | "return" [expr] NEWLINE | "break" NEWLINE | "continue" NEWLINE | "pass" NEWLINE ;

type       = "int" | "float" | "bool" | "str"
           | "[" type ";" (INT | CONSTNAME) "]"        (* fixed array *)
           | "list" "[" type "]"                       (* growable list *)
           | IDENT [ "." IDENT ]                       (* struct, optionally module-qualified *)
           | IDENT [ "." IDENT ] "[" type { "," type } "]"   (* generic struct, section 12 *)
           | "JoinHandle" "[" type "]"                 (* what `spawn` returns, section 14 *)
           | "Task" "[" type "]"                       (* what calling an `async fn` returns, section 16 *)
           | "Channel" "[" type "]"                    (* a handle for one channel, section 17 *)
           | "&" ["'" IDENT] ["mut"] type ;            (* borrow, optionally with a lifetime *)

expr       = or ;  or = and {"or" and} ; and = not {"and" not} ; not = "not" not | cmp ;
cmp        = add [("=="|"!="|"<"|"<="|">"|">=") add] ; (* no chaining *)
add        = mul {("+"|"-") mul} ; mul = unary {("*"|"/"|"%") unary} ;
unary      = "-" unary | "&" ["mut"] unary | "*" unary | "await" unary | postfix ;
postfix    = primary { "(" [args] ")" | "[" expr "]" | "." IDENT } ;
primary    = INT | FLOAT | STRING | "true" | "false" | IDENT | "(" expr ")"
           | "[" expr {"," expr} "]" | "[" expr ";" expr "]" | "list" "[" type "]" "(" ")" ;
```

`x.f(a)` is sugar for `f(&x, a)` / `f(&mut x, a)` (the receiver is borrowed automatically).

## 3. Types

| type | meaning | Copy? |
|---|---|---|
| `int` | 64-bit signed integer, **checked** arithmetic | yes |
| `float` | 64-bit IEEE float | yes |
| `bool` | `true` / `false` | yes |
| `str` | owned, growable UTF-8/byte string (heap) | no |
| `[T; N]` | fixed array, `N` a compile-time constant, lives inline | if `T` is |
| `list[T]` | growable array (heap) | no |
| `struct` | named fields (no references inside) | if all fields are |
| `&T` | shared (read-only) borrow, any number at once | yes |
| `&mut T` | exclusive (mutable) borrow, only one at a time | no |
| `JoinHandle[T]` | handle to a running thread, `T` is what it returns (section 14) | no |

The name of a type parameter (`T` in `struct Pair[T]`) is a type of its own inside that declaration, and
`Name[A, B]` is a specialized struct; see section 12.

Types are inferred for `let`; function parameters and return types are written.
There are **no implicit conversions** (`to_float`, `to_int` are explicit) and **no null**.

## 4. Ownership and borrowing

1. **Each value has one owner**, which is a variable. Assigning or passing a non-Copy value **moves** it, and you can't use the old variable aftercodefuns.
2. A value is **freed automatically** when its owner goes out of scope. There's no `free` and no GC. A variable that was moved from frees nothing.
3. You can **borrow** a value: either any number of `&T`, or exactly one `&mut T`, but not both at the same time.
4. A borrow lasts until the last use of the reference. Until then you can't move or assign the owner, or borrow it mutably. With `&mut`, you can't even read it.
5. A reference can **never outlive** its owner. A function may only return a reference that comes from one of its reference parameters, never from a local. A function that returns a reference and takes several reference parameters must say which one it borrows from, with a lifetime (section 13).
6. You can't move a value out of a borrow, a list element or a struct field. Borrow it, or use `clone(&x)`.
7. A variable must be **initialised** on every path before you use it.
8. `let` is immutable and `let mut` isn't. To assign through a field, index or dereference you need a `mut` owner or a `&mut` path.
9. Structs, arrays and lists can't hold references, so data never contains a dangling one.
10. Threads exist (section 14), but a thread only receives **owned** values, never a reference, so **data races can't happen**:
    no two threads can reach the same value. The runtime's own counters are behind a lock.

**Integer overflow.** `+ - * / %` and negation on `int` are all checked. Overflow is a runtime error, never undefined behaviour,
and constant expressions are checked at compile time. If you want wrapping, ask for it with `wrap_add`, `wrap_sub` or `wrap_mul`.

**Bounds checks.** Every array and list index is checked. The compiler drops the check only when it can prove the index is safe:

- a constant index into a fixed array
- `for i in 0..N` over an array of length at least `N`
- `for i in 0..len(&v)`, as long as the loop body doesn't modify `v`

## 5. Built-in functions

`print(...)` (space separated, newline) · `len(x)` · `push(&mut l, v)` · `pop(&mut l)` · `clear(&mut l)` ·
`clone(&x)` · `to_str(x)` (int/float/bool/str → new `str`) · `to_float` · `to_int` · `sqrt` · `abs` · `fabs` · `min` · `max` ·
`wrap_add` · `wrap_sub` · `wrap_mul` · `char_at(&s, i)` · `substr(&s, a, b)` · `assert(cond)` ·
`read_file(path)` · `write_file(path, text)` · `spawn(f, args...)` (section 14) · `join(handle)` (section 14) ·
`channel[T]()` (section 17) · `send(&ch, v)` · `recv(&ch)` · `close(&ch)` · `share(&ch)` · `sleep(ms)` (section 17).
`s += t` appends; `a + b` concatenates strings (operands are only borrowed).

### File semantics

The sandbox rules in section 7 apply to every path.

**Linux and macOS**

* `read_file` reads a regular file or character device to the end. It doesn't trust the reported size, so files like those in `/proc` are read in full. An endless device is stopped by the runtime limits or a read error.
* `write_file` creates or replaces a regular file **atomically**. The data goes into a temporary `.codefun-XXXXXX` file in the same directory, which is `fsync`ed and then renamed over the target. If writing fails, the old contents stay and the temporary file is removed. This has a few side effects:
  * both the directory and an existing file must be writable
  * you get a new file, so hard links to the old one keep the old contents
  * `rwx` permission bits are kept, but the owner, ACLs, extended attributes and special mode bits may not be
  * the directory isn't `fsync`ed, so after a power failure the old contents may come back
  * if the process is killed mid-write (by the CPU limit, say), the temporary file may be left behind
* Character devices are written in place, without the atomic guarantee.
* Reading or writing a directory, FIFO, socket or block device is a runtime error. Neither call waits on the other end of a FIFO.

**Windows**

* Use `/` in paths. Backslashes, `:` (other than after a drive letter), reserved device names, and names ending in a dot or space are rejected.
* Links and junctions are resolved before the permission check.
* Writes go to a temporary file that is then renamed over the target.
* Permission prefixes must match the letter case on disk.

## 6. Modules

`import util` loads `util.fun` from the same folder as the importing file. You reach its functions, structs and constants
through `util.name` or `util.Type`. Imported code is analysed like everything else. Only the main file can declare a `permit`.

## 7. Static analysis

Before anything runs, the program goes through parsing, type checking, ownership and borrow checking, and resource analysis.
**Every function is analysed**, even unused ones and unreachable branches. If there's an error, nothing is compiled or run:
you get a report that ends with `N errors found, program not run`.

The resource analysis rejects the cases it can prove:

* **Loops that never end.** A condition that is always true with no `break` or `return`, or a condition whose variables the body never changes.
* **Unbounded allocation.** Such a loop that also grows a list or string, a loop with a constant trip count that would exceed the memory limit (including nested constant `for` loops that keep growing a container declared outside them), and fixed arrays or structs over 1 MiB (a struct counts all its fields together).
  Growth and file writes done by a function the loop calls count too, when it grows a `&mut` argument declared outside the loop
  (chains of helpers are followed a few levels deep).
* **Runaway recursion.** A function, or a cycle of functions, that calls itself on every path, so it has no base case.
* **Unbounded file writes.** Endless loops that write files, and constant loops with more than 100,000 writes.

### Sandbox

File access needs two things: a `permit fs_read "prefix"` or `permit fs_write "prefix"` in the main file, and the matching
`--allow=` flag from the user. `run`, `build` and `emit-c` all require the flag.

* A prefix ending in `/` covers everything below that directory.
* A prefix without it is a file name prefix, limited to that directory. `"data/log"` covers `data/log.txt` and `data/logs.txt`, but not `data/logs/x`.
* Empty and `/`-only prefixes are rejected, and `..` is never allowed.
* Literal paths, including ones bound to an immutable `let`, are checked at compile time.
* At run time symlinks are resolved, and the real target must still be inside a permitted location. Hard links, and other processes changing the file system at the same time, aren't covered.

There are no network or process APIs, so `permit net`, `permit proc` and the like are rejected. Threads are part of the
language itself and need no permission; `permit thread` and friends are rejected as unknown permissions.

### Calling C

A program can call functions from a C library, and then it leaves CodeFun's guarantees for those calls: C code can corrupt
memory, ignore every limit and do anything the process can. That is why it takes the same two steps as file access, and
neither is optional.

```
permit ffi "helpers.c"       # what to link, main file only
permit ffi "m"

extern fn add64(a: int, b: int) -> int
extern fn twice(x: c_int) -> c_int
extern fn strlen(s: &str) -> int
extern fn sqrt(x: float) -> float
```

* `permit ffi "NAME"` names a library, linked as `-lNAME`, or a `.c`, `.o` or `.a` file in the program's folder (a sub folder
  such as `"c/helpers.c"` is fine). Absolute paths, `..`, a leading `-` and spaces are rejected, and at most 32 are allowed.
* The user has to run with `--allow=ffi`. `run`, `build` and `emit-c` need it, `check` does not. `--link-dir=DIR` adds a folder
  to search for libraries, and can be repeated.
* `extern type H = close_h` declares a C handle with CodeFun-managed ownership. Only an `extern fn` returning `H` creates one. It is moved and borrowed like any owned value, cannot be cloned, and `close_h(int64_t)` runs once when its CodeFun owner is dropped. Passing `H` by value transfers ownership to C; `&H` lends it.
* In C a handle is an `int64_t`. A returned 0 stops the program. CodeFun trusts C to return a new handle each time and not to keep or close a borrowed one; `-1` is not treated as an error.
* An `extern fn` takes at most 16 `&str` parameters. CodeFun makes a NUL-terminated copy; C must not keep its pointer after the call.
* An `extern fn` has no body. It can be declared in any module, but only the main file can hold the `permit`.
* Arguments are `int` (C `int64_t`), `float` (C `double`), `c_int` (C `int`, an error at run time if the value does not fit),
  `&str` (a C string; a string containing a zero byte is an error), and declared handle types `H` / shared borrows `&H`.
  Results can be `int`, `float`, `c_int`, a declared handle type, or nothing. Everything else, including `mut` parameters, is rejected.
* Raw C pointers have no dedicated CodeFun type; APIs that expose them as `int` are the caller's responsibility. Strings, lists and ordinary structs cannot be returned or shared, so anything C allocates is C's to free.
* The C source is compiled with the program (`-O3 -std=c11`). A C function must really have the signature that
  was declared, CodeFun cannot check it.
* The memory, CPU and output limits still apply to the CodeFun side. A C call is not checked by the loop analysis, and
  the library can use as much memory as it likes.

## 8. Runtime limits

These are always on, as a second line of defence.

| limit | default | flag |
|---|---|---|
| heap memory | 512 MB | `--max-mem=MB` |
| call depth (recursive functions only) | 20000 | `--max-stack=N` |
| output | 64 MB | `--max-out=MB` |
| CPU time | 10 s | `--max-cpu=S` (S >= 1) |
| bytes written to files | 16 MB | `--max-file=MB` (0 = no writes at all, not even empty ones) |
| live threads | 1024 | (fixed; each thread costs its own stack) |

Sizes and limits are whole numbers, and sizes in MB can't exceed 8796093022207. Once the file quota is used up, further
writes are refused, even empty ones.

Breaking a limit stops the program with a message and exit code 101 (124 for CPU time), never with undefined behaviour.
Popping from an empty list is a runtime error too.

The compiler has limits of its own (reported as 0001): blocks nest at most 60 deep inside a function body, expressions and types 500
inside the outermost one (call parentheses count as a level, and so does every operator in a chain like `a + b + c`, every
`.field`, `[index]` or call in a chain, and every `not`), `elif` branches 500 per chain, structs held inside each other 500 deep, constants that use constants declared later 1000 deep, chained unary operators 2000, and a program can have at most
4096 source files. A function whose loops are too complex to analyse is rejected.

## 9. Compilation

CodeFun generates C11 (see it with `codefun emit-c`) and hands it to your system's C compiler with `-O3`, together with whatever
`permit ffi` names. On Linux and macOS the link line also has `-pthread` for the thread runtime. Only your functions
that are reachable from `main` are emitted, though unused runtime and per-type helpers may still appear; a generic
struct or function is emitted once per specialization that is actually used. Constants are
folded, proven-safe bounds checks are left out, stack depth is tracked only for recursive functions, and inlining is left
to the C optimiser. The compiler generates the code that frees CodeFun-managed memory, and `--leak-check` confirms at exit that CodeFun's tracked heap is empty; it cannot account for allocations made directly by C libraries.

## 10. Error catalogue

| code | category | meaning |
|---|---|---|
| 0001 | syntax / limit | lexical/syntax error, missing module, or a parser/type/borrow analysis limit exceeded |
| 0101 | type | mismatched types, bad operands, missing return, invalid struct/array |
| 0102 | type | unknown name/type/function/module member, duplicate definition, no `main` |
| 0103 | type | wrong number of function/builtin arguments or struct constructor values |
| 0104 | trait | unknown trait (or trait in a bound), missing / extra / mismatched method in an `impl`, second implementation of the same pair, a bound the type argument does not satisfy, ambiguous method name, `Self` outside a `trait` or `impl`, trait method without a `&Self` receiver, `impl` for a generic struct |
| 0201 | ownership | use after move (also "moved in previous loop iteration", "possibly moved") |
| 0202 | ownership | use of an uninitialised (or possibly uninitialised) variable |
| 0203 | ownership | move out of borrowed content / index / field |
| 0204 | ownership | assignment or `&mut` borrow of something not declared `mut` / behind `&` |
| 0205 | ownership | returned reference does not have the lifetime the signature promises |
| 0206 | ownership | a function returning a reference has more than one borrow to choose from and no lifetime is given |
| 0301 | borrow | conflicting borrows / use or move while borrowed |
| 0302 | borrow | dangling reference (returned local; does not live long enough) |
| 0401 | bounds | constant index out of bounds |
| 0402 | overflow | integer overflow in a constant expression or literal |
| 0403 | overflow | division by zero (constant divisor) |
| 0501 | resource | loop can never terminate |
| 0502 | resource | unbounded allocation (infinite growth, oversized array) |
| 0503 | resource | infinite recursion (no base case, direct or mutual) |
| 0504 | resource | unbounded file writes |
| 0601 | permission | file access without / outside a declared permission; `extern fn` without `permit ffi`; unusable `permit ffi` name; unavailable permission |

Runtime errors: `index out of bounds`, `integer overflow`, `division by zero`, `memory limit exceeded`,
`stack depth limit exceeded`, `output limit exceeded`, `CPU time limit exceeded`, `permission denied`,
`cannot open`, `cannot read`, `cannot write` (including a failed write to standard output).

The tool itself exits with code 2 if the source isn't a readable regular file, if the C compiler is missing or can't be
executed (the message names `CODEFUN_CC` or `CC` if that's where it came from), or if it can't write the generated C file or
the output of `check`, `build` or `emit-c`.

## 11. Known limits

These are deliberate, to keep the checked part of the language small and reliable.

* No closures, enums or recursive structs, and no references stored in data, so a generic type argument can never be
  a reference.
* Traits are static (section 15): a trait names methods and a bound checks that a type provides them, but a value's type
  is never a trait, so there are no trait objects, no virtual tables and no dynamic dispatch.
* There are no combinators over tasks. `async` starts work and `await` waits for it (section 16); there is no
  `select`, no `join_all` and no cancellation, so a task that is started always runs to the end.
* Generics are monomorphized: every specialization is checked and compiled on its own, and a generic function that
  asks for a bigger type each time it calls itself stops at 512 specializations.
* Joining happens at `join` or when the handle goes out of scope; CodeFun never leaves a thread running or a task
  unfinished.
* A channel is unbounded and symmetric: there is no bounded buffer, no `select`, and no separate sender and receiver
  type (section 17). There is no shared mutable state and no `static mut`, so two threads meet only through a channel
  or a `join`.
* An `async` body cannot be a trait or impl method and a task cannot be stored in a container (section 16).
* `for x in v` iterates by value, so the elements must be `Copy`.
* You can't partially move out of a struct. Borrow or `clone` instead.
* Resource analysis only rejects problems it can prove, so it won't catch everything. The runtime limits stop the rest.

## 12. Generics

A struct or a function may take **type parameters** in brackets after its name. Inside the declaration the
parameter name is a type; the compiler produces one real copy of the code per concrete type (`int`, `str`, `list[int]`,
another struct, ...), so generic code is as fast as hand-written code and every copy is checked on its own.

```
struct Pair[T]:
    first: T
    second: T

fn largest[T](a: T, b: T) -> T:
    if a > b:
        return a
    return b

fn make_list[T](n: int) -> list[T]:
    let mut out = list[T]()
    for i in 0..n:
        push(&mut out, ...)
    return out
```

* `Pair[int]` and `Pair[str]` are different types with the same fields. `Pair` on its own is an error, because the
  compiler cannot pick a layout.
* Arguments are inferred at the call site: `let p = Pair(1, 2)` specializes to `Pair[int]`. When the arguments do not fix
  a parameter, the expected type of the expression is used too, so `let v: list[int] = make_list(3)` works.
  A parameter that nothing determines is an error.
* A struct is built through its type name: `Pair(1, 2)`. Writing the arguments out
  (`Pair[int](1, 2)`, `empty[int]()`, `id[str](v)`) is allowed too and is the way to call a generic function
  whose parameters nothing else determines. The count is checked, and giving type arguments to a function or
  struct that is not generic is an error.
* Type parameters may appear anywhere a type may: `list[T]`, `[T; 4]`, `Pair[T]`, `&T`, `JoinHandle[T]`.
* Specializations of the same generic function with different types are independent; the resource analysis, the borrow
  checker and the runtime limits treat each one like a normal function.
* Generic code is compiled only where it is used. A generic function nobody calls is not analysed and costs nothing,
  the same way an unused non-generic function costs nothing.
* Type parameters cannot be compared by name across declarations; each function or struct declares its own.
* A type parameter may carry a **trait bound**, `fn total[T: Shape](v: &list[T])` (section 15). The bound is what lets
  the body call the trait's methods, and it is checked for every specialization: a type that does not implement the
  trait is error `0104`.
* Without a bound, a generic body must be valid for every type it is specialized with. Operators such as `+` or `>`
  therefore only work on specializations where both sides really support them.

## 13. Lifetimes

A function may only return a reference it received, so the caller needs to know **what the returned reference borrows
from**. When that is obvious the compiler works it out; otherwise you name the lifetimes explicitly.

```
fn pick['a](x: &'a str, y: &'a str) -> &'a str:    # both inputs share one lifetime
    if len(x) > 0:
        return x
    return y

fn tag['a, 'b](text: &'a str, mark: &'b str) -> &'a str:
    return text                                    # the result borrows from `text` only
```

* `'a` is written with an apostrophe. Lifetimes appear in the bracket list of a function and on references in its
  signature: `&'a T`, `&'a mut T`.
* **Elision.** If the function returns a reference and takes exactly one reference parameter, that parameter's lifetime is
  used, so `fn first(v: &list[int]) -> &int` needs no annotation. If it takes no reference parameter the borrow checker
  rejects the returned reference instead.
* If it takes two or more reference parameters and returns a reference without a lifetime, that is error `0206`
  ("missing lifetime specifier"): the compiler will not guess.
* Inside the body, a `return` whose reference comes from a different named lifetime than the one in the signature is
  error `0205`, so the promise the caller relies on is enforced, not documented. The check follows place expressions
  (`&v[0].name` belongs to the lifetime of `v`) and function calls (calling `f(y)` gives the lifetime `y` was passed
  with, not the callee's own parameter name).
* Lifetimes are erased before C is generated: they cost nothing at run time.
* References still cannot be stored in structs, arrays or lists (section 4, rule 9), so no lifetime outlives the
  function call that produced it.

## 14. Threads

`spawn(f, args...)` starts `f` on a new operating-system thread and returns `JoinHandle[R]`, where `R` is what `f`
returns. `join(handle)` waits for that thread, gives back its result and consumes the handle.

```
fn total(n: int) -> int:
    let mut s = 0
    for i in 0..n:
        s += i
    return s

fn report(text: str):
    print("worker:", text)

fn main():
    let a = spawn(total, 1000)
    let b = spawn(total, 2000)
    let h = spawn(report, to_str("hello"))
    join(h)
    print(join(a) + join(b))
```

* The first argument is the name of a function, not an expression: there are no closures. Its remaining arguments are
  passed to the thread, and the call is type checked exactly like a direct call.
* **Ownership.** Arguments that own heap data are *moved* into the thread, so the parent cannot use them afterwards.
  `spawn` never takes a reference, and a thread function may not declare reference parameters: that is what keeps two
  threads apart and data races impossible.
* A handle is an owned value that lives in a local variable: it cannot be copied and cannot be stored in a struct,
  an array or a list (CodeFun never moves a value out of a field, so a stored handle could never be joined). Dropping
  a handle that was never joined waits for the thread at the end of its scope and throws the result away, so a
  program never leaves a thread running behind it.
* `join` returns `()` for a thread whose function returns nothing, so `join(h)` is a statement there.
* Generic functions can be spawned: `spawn(total, 10)` and `spawn(total, 10.0)` are separate specializations.
* A panic in any thread prints the same `codefun: runtime error: ...` message and exits with code 101, from that thread.
* A program can have at most 1024 live threads at once; asking for one more is a runtime error (`too many threads at once`).
* **Scoping.** A thread never outlives the scope that holds its handle: `join` waits for it and dropping the handle
  waits too. That is what makes `spawn` safe without a `scope` block, and the price is the same one Rust pays there:
  the thread gets owned values, not references into the caller's frame.
* Values travel between threads with a channel (section 17) or come back through `join`: there is no global mutable
  state, and no `static mut`.
* All the resource limits still apply. The heap counter, the output limit and the file-write counter are shared and
  guarded by a lock, so the totals are program-wide; the call-depth counter is per thread; CPU time is per process.
* The resource analysis still runs on the thread function and on everything it calls, so a provable endless loop in a
  worker is rejected before the program starts.
* The runtime needs a thread implementation: `pthread` on Linux and macOS, the Win32 thread API on Windows.
* `spawn` is the operating-system thread of section 14; for work that should reuse the cores through a small pool,
  `async` / `await` (section 16) is the cheaper choice.

## 15. Traits

A **trait** names behaviour: the methods a struct can promise to provide. An **impl** supplies the bodies for one struct.
A **bound** on a type parameter, `[T: Shape]`, lets generic code call those methods and makes the compiler prove, for
every specialization, that the type really provides them. The same bound can be written after the signature instead,
`fn total[T](v: &list[T]) -> int where T: Shape:`, which reads better when there are several parameters or when the
bound names a longer trait path; `where T: Shape + Named, U: Show` gives more than one bound or several parameters in
one place. A `struct` takes a `where` clause too, and both spellings mean exactly the same thing to the compiler.

```
trait Shape:
    fn area(self: &Self) -> float
    fn name(self: &Self) -> str

struct Square:
    side: float

struct Rect:
    w: float
    h: float

impl Shape for Square:
    fn area(self: &Square) -> float:
        return self.side * self.side

    fn name(self: &Square) -> str:
        return to_str("square")

impl Shape for Rect:
    fn area(self: &Rect) -> float:
        return self.w * self.h

    fn name(self: &Rect) -> str:
        return to_str("rect")

fn total[T: Shape](v: &list[T]) -> float:
    let mut sum = 0.0
    let mut i = 0
    while i < len(v):
        sum += v[i].area()
        i += 1
    return sum

fn main():
    let mut shapes = list[Square]()
    push(&mut shapes, Square(2.0))
    push(&mut shapes, Square(3.0))
    print(shapes[0].name(), total(&shapes))
```

* **Declaring.** `trait Name:` is followed by an indented list of signatures, `fn name(self: &Self, ...) -> type`, each
  ending at the end of its line. A signature has no body: the bodies live in the impls.
* The first parameter is the receiver, `self: &Self` or `self: &mut Self`. `Self` means "the type that implements the
  trait" and may be used in the other parameter types and in the return type, so a trait can declare
  `fn grown(self: &Self, by: int) -> Self` and an impl can write its parameters as `&Self` or spell the struct out;
  both mean the same type, and the impl has to match the trait exactly. Outside a `trait` or an `impl`, `Self` is
  error `0104`.
* **Implementing.** `impl Shape for Square:` holds the methods with bodies. Every method the trait declares must be
  there exactly once, with the same number of parameters, the same parameter types (`Self` standing for `Square`) and
  the same return type. A missing method, an extra method or a different signature is error `0104`.
* An impl may only target a struct declared in the program, and only a non-generic one; primitives, `list[T]`, arrays and
  `struct Pair[T]` are rejected (wrap them in a plain struct instead). There is exactly one impl per trait and type, and a
  second one is error `0104`.
* **Calling.** `x.area()` works when `x` is a `Square`, a `&Square` or a `&mut Square` and the impl exists, and inside
  generic code when the type parameter's bound names the trait. A plain function with the same name takes priority over a
  trait method; when two traits give the same struct the same method name the call is ambiguous and is error `0104`.
* **Bounds.** `[T: Shape]` on a function or on a struct's type parameter. Several traits may be required at once with
  `+`: `fn describe[T: Shape + Named](v: &T)` can call the methods of both. Bounds are checked where the code is
  specialized: `total(&list_of_circles)` with no `impl Shape for Circle` is error `0104`, reported at the call and next to
  the bound it violates, naming the trait that is missing. A name in a bound that is not a trait is error `0104` as well.
* A bound only unlocks the trait's own methods. Everything else about a type parameter is unchanged, so a body may still
  compare or copy a `T` only where the specialization supports it (section 12).
* **Static, not dynamic.** There are no trait objects: a type is always a concrete struct, never "some type that
  implements `Shape`", and there is no `dyn`. Every method call is resolved at compile time to one impl, and that impl is
  compiled like any other function — no virtual table, no indirection, no run-time lookup. Traits are a way to write and
  check generic code, not a run-time abstraction.
* Methods in an impl are ordinary functions: they obey ownership and borrowing like everything else. A `self: &mut Self`
  receiver takes a mutable borrow, so there can be only one live view of the value, and a method may call another method
  of the same type through `self`.
* A trait may be declared in one module and implemented in another: `impl shapes.Show for shapes.Point:` and
  `fn render[T: shapes.Show](v: &T)` both name it with the module prefix (section 6).
* Traits declare signatures only: no default bodies, no associated types, no bounds on the trait itself, and no
  implementation for a primitive.

## 16. Async tasks

An `async fn` describes work that the executor runs for you. Calling one hands back a `Task[R]` immediately; `await`
waits for the result. A task runs on a worker thread, so several tasks really run at the same time on different cores.

```
async fn count_to(n: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < n:
        total += i
        i += 1
    return total

async fn pair(n: int) -> int:
    let first = count_to(n)          # both tasks start right away
    let second = count_to(n * 2)
    return await first + await second

fn main():
    let a = count_to(1000)
    let b = count_to(2000)
    print(await a, await b)
    print(await pair(10))
```

* **Starting.** `async fn f(...)` declares a task function. Calling `f(...)` performs the argument checks, copies the
  arguments into the task and starts it on the executor; the call returns `Task[R]`, where `R` is the declared return
  type. The body has already begun to run by the time the call returns, so writing two calls in a row gives two tasks
  that overlap.
* **Waiting.** `await t` waits for the task, takes its value and consumes the handle (like `join`). Inside a task
  (`await` in the body of an `async fn`) it does not block the worker thread: the task is parked and the worker picks
  up other work, so a program with one worker and many nested awaits still finishes. In `main`, in a plain function or
  in a thread started with `spawn`, `await` blocks that thread until the task is done.
* **Ownership.** A `Task[R]` is an owned value that lives in a local variable: it cannot be copied (`clone` is error
  `0101`), cannot be stored in a struct, an array or a list, and cannot be put in a channel. Awaiting it moves it, so a
  second `await` is error `0201`. Dropping a task without awaiting it waits for it at the end of the scope and throws
  the value away, so a program never leaves a task running behind it.
* **What a task may take.** Arguments are copied into the task when it starts, so an `async fn` cannot declare
  reference parameters: error `0101` (`the task may outlive the borrow`). Pass values, or wait for the task before the
  value goes out of scope. This is the same rule as for threads (section 14), and it is what keeps two tasks away from
  the same memory.
* **Interaction with threads.** A thread started with `spawn` may `await` tasks, and a task may start a thread. The
  first argument of `spawn` must be a plain function: an `async fn` already runs on the executor, so `spawn` on one is
  error `0101`.
* **Declarations.** `async` is not allowed on `main` (error `0101`), on an `extern fn`, or on a trait or impl method
  (error `0101`). Generic `async` functions work like any other generic function: each specialization is its own task
  function, and trait bounds are checked when it is specialized.
* **Workers.** The executor starts one worker thread per core (at most 64) the first time a task is created, and the
  size never changes after that. `codefun run prog.fun --workers=N` (1 to 64) chooses a different number for one run,
  and an executable built with `codefun build` reads `CODEFUN_WORKERS` for the same purpose. Asking for fewer workers
  is always allowed, it just uses fewer cores.
* **Cost.** A live task costs a 128 KiB stack, counted against the memory limit (`--max-mem`), and at most 4096 tasks
  can be live at once. Starting a task is cheap but not free: a loop that wants one value does not need one. The call
  depth limit of section 8 counts frames for the task that is running, and a task that recurses too deeply reports
  `stack depth limit exceeded`; a task that runs past its stack reports `stack exhausted`. Both end the program with
  the same message and exit code as any other runtime error.
* **Portability.** On Linux and macOS tasks are coroutines on top of the operating system's `ucontext` API; on a
  platform without it CodeFun starts one operating-system thread per task instead, with the same semantics (the
  `too many threads at once` limit then applies instead of the task limit). A build can also be forced to the thread
  mode with `-DCODEFUN_NO_FIBERS`.
* **Panics.** A runtime error in a task prints the usual `codefun: runtime error: ...` message, from that task, and
  exits with code 101. There is no unwinding and no partial result.

## 17. Channels and sleeping

A channel carries values from one thread or task to another. `channel[T]()` creates one and gives the handle that both
ends use: `share(&ch)` hands out another handle for the same channel, a handle can be moved into `spawn` or into an
`async fn` argument, and `send` and `recv` work from any handle.

```
fn produce(ch: Channel[int], n: int):
    let mut i = 0
    while i < n:
        ch.send(i * i)
        i += 1
    ch.close()

fn main():
    let ch = channel[int]()
    let worker = spawn(produce, share(&ch), 5)
    let mut total = 0
    let mut i = 0
    while i < 5:
        total += ch.recv()
        i += 1
    join(worker)
    print(total)
```

* **Values.** A channel carries one type, written `Channel[T]` in a signature and created with `channel[T]()`. What is
  sent is moved or copied into the channel and taken out by `recv`, so the value is owned on both sides; a reference
  cannot cross (`0101`), and neither can a `JoinHandle` or a `Task` (`0101`). Structs, arrays, `list[T]` and `str`
  values may all be sent.
* **Operations.** `ch.send(v)` appends a value (never blocks: the queue grows as needed). `ch.recv()` takes the oldest
  value and waits while the channel is empty and open. `len(ch)` is the number of values waiting, `ch.close()` marks the
  channel closed, and `share(&ch)` returns another handle. Methods also work as calls: `send(&ch, v)`, `recv(&ch)`.
* **Waiting without blocking the cores.** `recv` on an empty channel inside a task parks the task instead of holding a
  worker thread, and a sleeping task does the same, so one worker can keep many tasks alive. In `main` or in a thread
  started with `spawn` the same calls block the thread.
* **Ownership.** A `Channel[T]` is an owned handle: it cannot be copied (`clone` is `0101`) and assigning it moves it
  (`0201` afterwards). `share(&ch)` is how a second owner is made, and each handle drops one reference. A channel lives
  as long as any handle does, and the values still in the queue are released when the last handle goes.
* **Ending.** `ch.close()` makes waiting `recv` calls finish with `runtime error: receive on a closed channel` (exit
  code 101) and later `send` calls fail with `send on a closed channel`. A channel that is dropped without `close` is
  closed the same way, so a reader never waits forever on a channel nobody can write to.
* **Sleeping.** `sleep(ms)` waits for that many milliseconds. Inside a task it parks the task, in a thread it blocks the
  thread, and it costs nothing else: a program with four tasks that each sleep 100 milliseconds finishes in about 100
  milliseconds on one worker. A negative count is a runtime error.
* **Cost.** A channel is one allocation plus one node per value in flight, counted against the memory limit. There is no
  rendezvous and no bounded buffer, so a producer that is much faster than its consumer uses memory; `len(ch)` is the
  way to see that happening.
