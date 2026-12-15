fn first(v: &list[int]) -> &int:
    return &v[0]

fn main():
    let mut v = list[int]()
    v.push(1)
    let f = first(&v)
    v.push(2)
    print(*f)
    for x in v:
        v.push(x)
    let e = list[int]()
    let a = [1, 2, 3]
    let k = 2
    print(a[k], a[-1])
