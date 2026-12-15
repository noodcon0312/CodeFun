fn first(items: &mut list[int]) -> &mut int:
    return &mut items[0]

fn dangerous(item: &mut int, items: &mut list[int]):
    for i in 0..100:
        push(items, i)
    print(*item)

fn main():
    let mut items = list[int]()
    push(&mut items, 1)
    push(&mut items, 2)
    let mut alias = &mut items
    dangerous(first(alias), alias)
