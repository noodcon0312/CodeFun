async fn twice(n: int) -> int:
    return n * 2

fn worker(n: int) -> int:
    let t = twice(n)
    return await t + 1

fn main():
    let h = spawn(worker, 10)
    let t = twice(7)
    print(await t)
    print(join(h))
    let h2 = spawn(worker, 100)
    print(join(h2))
