struct Bag[T]:
    items: list[T]
    label: str

fn empty[T]() -> list[T]:
    return list[T]()

fn first_of[T](v: list[T]) -> T:
    return clone(&v[0])

fn main():
    let mut e = empty[int]()
    push(&mut e, 5)
    let mut items = list[str]()
    push(&mut items, to_str("a"))
    let b = Bag[int](e, to_str("bag"))
    print(len(&b.items), b.label)
    print(first_of(items))
