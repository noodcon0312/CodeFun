struct P:
    n: str

fn main():
    let p = P(to_str("a"))
    let q = p.n
    let r = &p
    let moved = p
    print(r.n)
    print(1 + 2.0)
    if 1:
        print(nope)
    let z = foo(1)
