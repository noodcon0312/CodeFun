fn first(items: &mut list[int]) -> &mut int:
    return &mut items[0]

fn grow(items: &mut list[int]) -> int:
    for i in 0..100:
        push(items, i)
    return 5

fn set_item(item: &mut int, value: int):
    *item = value

fn main():
    let mut items = list[int]()
    push(&mut items, 1)
    push(&mut items, 2)
    let mut alias = &mut items
    let item = first(alias)
    item.set_item(grow(alias))
