fn read_two(a: &int, b: &int):
    print(*a, *b)

fn main():
    let mut value = 7
    let alias = &mut value
    let shared = &*alias
    read_two(shared, shared)
