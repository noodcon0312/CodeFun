fn main():
    let mut items = list[int]()
    push(&mut items, 1)
    push(&mut items, 2)
    let alias = &mut items
    for value in alias:
        push(&mut items, value)
