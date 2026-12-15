async fn double(n: int) -> int:
    return n * 2

async fn sum_to(n: int) -> int:
    let mut s = 0
    let mut i = 0
    while i < n:
        s += i
        i += 1
    return s

async fn greet(name: str):
    print("hello", name)

fn main():
    let a = double(21)
    let b = sum_to(100)
    print(await a)
    print(await b)
    let g = greet(to_str("codefun"))
    await g
    print("done")
