fn first_of['a](left: &'a str, right: &'a str) -> &'a str:
    if len(left) > 0:
        return left
    return right

fn label['a, 'b](text: &'a str, mark: &'b str) -> &'a str:
    if len(mark) > 0:
        return text
    return text

fn head(values: &list[int]) -> &int:
    return &values[0]

fn main():
    let one = to_str("alpha")
    let two = to_str("beta")
    print(*first_of(&one, &two))
    print(*label(&one, &two))
    let values = list[int]()
    let mut filled = values
    push(&mut filled, 42)
    print(*head(&filled))
