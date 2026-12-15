fn get(v: &list[int], i: int) -> int:
    return v[i]

fn main():
    let mut v = list[int]()
    push(&mut v, 1)
    print(get(&v, 0))
    print(get(&v, 5))
