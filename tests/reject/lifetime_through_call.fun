fn inner['a](v: &'a str) -> &'a str:
    return v

fn outer['a, 'b](x: &'a str, y: &'b str) -> &'a str:
    return inner(y)

fn main():
    let p = to_str("p")
    let q = to_str("q")
    print(*outer(&p, &q))
