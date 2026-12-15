fn first(v: &mut list[int]) -> &mut int:
    return &mut v[0]

fn main():
    let mut items = list[int]()
    push(&mut items, 1)
    let r = &mut *first(&mut items)
    for i in 0..100:
        push(&mut items, i)
    print(*r)
