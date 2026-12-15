fn pick['a, 'b](left: &'a str, right: &'b str) -> &'a str:
    return right

fn main():
    let text = to_str("x")
    print(*pick(&text, &text))
