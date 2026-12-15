fn longest_local() -> &int:
    let x = 42
    return &x

fn main():
    let outer = 1
    let mut r = &outer
    if true:
        let inner = 7
        r = &inner
    print(*r)
    print(*longest_local())
