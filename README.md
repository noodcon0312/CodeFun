Hello!

[![CI](https://img.shields.io/github/actions/workflow/status/noodcon0312/CodeFun/ci.yml?branch=main&label=CI)](https://github.com/noodcon0312/CodeFun/actions)
[![Version](https://img.shields.io/github/v/tag/noodcon0312/CodeFun?sort=semver)](https://github.com/noodcon0312/CodeFun/tags)
![Status](https://img.shields.io/badge/status-pre--beta-purple)
[![License: MIT](https://img.shields.io/badge/license-MIT-yellow)](LICENSE)

# CodeFun

A safety-focused, fast, easy-to-learn language that compiles to C11. Python-like syntax, static typing, ownership without GC, whole-program safety analysis, and sandboxed file access.

# Use

You need `make` and a C compiler (GCC or Clang). CodeFun also calls that compiler when it runs your program.

- **Linux:** install `gcc` and `make` from your package manager.
- **macOS:** run `xcode-select --install`.
- **Windows:** use the MINGW64 shell from [MSYS2](https://www.msys2.org), then `pacman -S make mingw-w64-x86_64-gcc`. MSVC isn't supported.

```sh
git clone https://github.com/noodcon0312/CodeFun.git
cd CodeFun
make
```

```sh
./codefun check  app.fun          # analyse only, nothing runs
./codefun run    app.fun          # analyse, compile, run
./codefun build  app.fun -o app   # make a native executable
./codefun emit-c app.fun          # show the generated C
```

# Highlights

**No garbage collector.** CodeFun uses ownership and borrowing. Every CodeFun-owned value has one owner, and CodeFun-managed memory is freed when that owner goes out of scope. No GC pauses, no manual `free()` in CodeFun code.

**Safety-focused, with static and runtime checks.** For code that stays within CodeFun, the compiler analyses every function, even ones you never call, and rejects use-after-move, dangling references, borrow conflicts and many provable infinite loops. Runtime checks cover bounds and integer overflow; resource limits add another layer. File access needs a `permit` in the code *and* an `--allow` flag from you. Calling C is an explicit trust boundary: C can bypass CodeFun's memory, file and output controls and can corrupt the process.

**Generics, traits, threads and async tasks, without a runtime cost.** Structs and functions take type parameters, and
the compiler emits one checked copy per concrete type. A trait declares methods and `impl Name for Type:` provides them,
so generic code can call them as soon as the type parameter carries a bound, `fn total[T: Shape](v: &list[T])`.
Everything is resolved when the code is specialized: no virtual tables, no dynamic dispatch. `spawn(f, ...)` starts a
function on a new thread and returns a `JoinHandle[T]`, and `async fn` plus `await` runs work on a pool of worker
threads, one per core, so tasks really overlap; only owned values cross the boundary, so there are no data races to
guard against. Lifetimes are checked at the few places a reference is returned, then erased.

**Fast, because it becomes C.** CodeFun generates C11 and builds it with `-O3`. Bounds checks are dropped where the compiler can prove they aren't needed, and unused functions never reach the binary.

**Easy to pick up, because it looks like Python.** Indentation instead of braces, `for i in 0..10:` loops, `and` / `or` / `not`. Local types are inferred.

# CodeFun and Rust

**Similar**

- Both use ownership, moves and borrowing (`&T` / `&mut T`) to manage memory without a garbage collector.
- Both check borrowing rules at compile time, preventing many use-after-free and aliasing bugs before a program runs.

**Different**

- CodeFun uses Python-like syntax and has a smaller, simpler language surface, so there is less to learn. **Trade-off:** it does not have enums or closures, and its traits are static: a value's type is never a trait, so there are no trait objects and no dynamic dispatch.
- CodeFun has built-in file permissions and runtime resource limits. File access requires both a source-level `permit` and a user-provided `--allow`; these controls do not sandbox C code called through FFI.
- CodeFun checks integer overflow at runtime. This favors predictable failure over wrapping arithmetic; use `wrap_add`, `wrap_sub` or `wrap_mul` when wraparound is intended.
- CodeFun references cannot be stored inside structs or lists, so lifetimes are only needed where a function returns one of its own reference parameters (they are elided when there is only one).
- CodeFun has monomorphized generics with static trait bounds (`trait`, `impl`, `[T: Trait]`), threads (`spawn` / `join`) and `async` / `await` tasks on a multi-core executor built into the language. Arguments are owned, so a task or thread never borrows the caller's data.
- CodeFun compiles through a system C compiler and emits C11, making the generated code inspectable and usable with C tooling. **Trade-off:** a compatible C compiler is required; Rust compiles through `rustc` instead.

## Speed

CodeFun has speed comparable to Rust, except for some tasks, mainly due to checking for overflow on every integer operation.

# Learning CodeFun

If you know Python, most of it will feel familiar. These are the parts that differ:

```
struct Person:
    name: str
    scores: list[int]

fn add_score(p: &mut Person, s: int):      # typed parameters, mutable borrow
    push(&mut p.scores, s)

fn main():
    let mut a = Person(to_str("Ada"), list[int]())   # `let mut` can change
    add_score(&mut a, 90)
    let b = a                              # ownership moves to `b`
    print(b.name, len(&b.scores))
    # print(a.name)                        # error: use of moved value
```

- Functions are `fn name(x: int) -> int:` and the program starts at `main`
- `let` is read-only, `let mut` is not
- Fixed arrays are `[value; N]`, growable lists are `list[T]`
- `import util` loads `util.fun` from the same folder
- `permit fs_read "data/"` declares which files the program may read
- `extern type File = close_file` gives a C handle an owner: borrowed, moved and closed by the usual rules
- `extern fn sqrt(x: float) -> float` calls a C function, with `permit ffi "m"` and `--allow=ffi` (see below)
- `trait Shape:` declares methods, `impl Shape for Square:` gives them bodies, and `fn total[T: Shape](v: &list[T])` uses them; the bound can also be written `fn total[T](v: &list[T]) -> int where T: Shape:`
- `async fn fetch(n: int) -> int:` starts a task when called; `await task` waits for it on the current thread or parks the task it is in
- `channel[int]()` carries values between threads and tasks: `ch.send(v)`, `ch.recv()`, `ch.close()`, `share(&ch)`; `sleep(ms)` waits without holding a worker

**Keywords (30)**

```
let  mut  fn  if  elif  else  while  for  in  return  break  continue
struct  const  import  permit  extern  list  pass  true  false  and  or  not
trait  impl  async  await  channel  where
```

**Your first program**

Save this as `hello.fun`:

```
fn main():
    print("Hello worlds!")
```

Then run `./codefun run hello.fun`.

The full grammar and rules are in [SPEC.md](SPEC.md).

# Calling C

A CodeFun program can use C libraries. This is outside CodeFun's safety checks, so it needs a `permit` in the code and `--allow=ffi` from you, like file access.

```
permit ffi "m"                    # a library (linked as -lm), or a .c/.o/.a file next to the program

extern fn cbrt(x: float) -> float
extern fn abs(x: c_int) -> c_int

fn main():
    print(cbrt(27.0), abs(-3))
```

```sh
./codefun run app.fun --allow=ffi
```

Arguments can be `int`, `float`, `c_int` (a C `int`), `&str` (copied to a C string), or a declared handle / shared handle borrow; results can also be a declared handle or nothing. See "Calling C" in section 7 of the [spec](SPEC.md) for details.

If C gives you a handle, declare it with `extern type` and CodeFun will close it for you:

```
permit ffi "file.c"

extern type File = close_file
extern fn open_file(path: &str) -> File
extern fn size(f: &File) -> int

fn main():
    let f = open_file("notes.txt")
    print(size(&f))
```

Passing `File` gives it to C, passing `&File` only lends it. CodeFun can't see inside the C code, so a handle you keep as a plain `int` isn't tracked at all.

# Heads up

CodeFun is in pre-beta, so expect bugs and breaking changes. Please don't use it for anything important yet, and don't treat the sandbox as your only protection against untrusted code.

# Questions and bugs

All questions, ideas and feedback are welcome.
Found a bug? Please open an [issue](../../issues), ideally with a small `.fun` file that reproduces it.

# License

[MIT](LICENSE)

---

Have fun with CodeFun!
