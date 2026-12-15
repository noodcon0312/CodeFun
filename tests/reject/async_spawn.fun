async fn work(n: int) -> int:
    return n

fn main():
    let h = spawn(work, 1)
    print(join(h))
