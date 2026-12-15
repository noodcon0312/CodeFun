struct Pair[T]:
    first: T
    second: T

struct Box[T]:
    label: str
    items: list[T]

fn largest[T](a: T, b: T) -> T:
    if a > b:
        return a
    return b

fn same[T](a: T, b: T) -> bool:
    return a == b

fn filled[T](label: str, first: T, count: int) -> Box[T]:
    let mut items = list[T]()
    push(&mut items, first)
    for i in 1..count:
        push(&mut items, first)
    return Box(label, items)

fn total(values: &list[int]) -> int:
    let mut sum = 0
    for i in 0..len(values):
        sum += values[i]
    return sum

fn main():
    let ints = Pair(3, 7)
    let words = Pair(to_str("left"), to_str("right"))
    print(ints.first, ints.second, words.first, words.second)
    print(largest(4, 9), largest(2.5, 1.5))
    print(same(5, 5), same(to_str("a"), to_str("b")))
    let numbers = filled(to_str("numbers"), 2, 4)
    print(numbers.label, len(&numbers.items), total(&numbers.items))
    let nested = Pair(Pair(1, 2), Pair(3, 4))
    print(nested.first.second, nested.second.first)
