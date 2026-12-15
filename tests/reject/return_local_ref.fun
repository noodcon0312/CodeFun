fn owned(p: list[int]) -> &int:
    return &p[0]

fn pick(a: &int, b: &int) -> &int:
    return a

fn main():
    let mut v = list[int]()
    push(&mut v, 1)
    let names = list[str]()
    let s = names[0]
    let r: &int
    let x = 5
    r = pick(&x, &x)
    print(*r)
