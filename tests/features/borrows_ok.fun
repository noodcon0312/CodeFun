fn fill(v: &mut list[int], n: int):
    for i in 0..n:
        push(v, i)

fn first(v: &list[int]) -> &int:
    return &v[0]

fn bump(v: &mut list[int]):
    v.push(v.len())
    let last = &mut v[0]
    *last += 100

fn main():
    let mut v = list[int]()
    fill(&mut v, 5)
    fill(&mut v, 3)
    v.push(v.len())
    bump(&mut v)
    let f = first(&v)
    print(*f, len(&v))
    push(&mut v, 7)
    let mut s = to_str("a")
    let t = s
    s = to_str("b")
    print(s, t)
    let mut i = 0
    while i < 3:
        let q = to_str("x")
        if i == 1:
            i += 1
            continue
        print(q)
        i += 1
