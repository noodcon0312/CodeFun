import util

struct S:
    v: int

fn helper(x: int) -> int:
    return x + 1

fn main():
    let s = S(41)
    print(util.use(s))
