fn grow(n: int):
    let mut v = list[int]()
    for i in 0..n:
        push(&mut v, i)
    print(len(&v))

fn main():
    grow(1000)
    grow(1000000000)
