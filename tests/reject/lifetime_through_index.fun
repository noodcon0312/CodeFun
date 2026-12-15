struct S:
    name: str

fn take['a, 'b](v: &'a list[S], w: &'b list[S]) -> &'a str:
    return &w[0].name

fn main():
    let mut v = list[S]()
    push(&mut v, S(to_str("v")))
    let mut w = list[S]()
    push(&mut w, S(to_str("w")))
    print(*take(&v, &w))
