async fn leaf(n: int) -> int:
    return n + 1

async fn middle(n: int) -> int:
    let first = leaf(n)
    let second = leaf(n * 2)
    return await first + await second

async fn top(n: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < 4:
        let m = middle(n + i)
        total += await m
        i += 1
    return total

fn main():
    let t = top(10)
    print(await t)
    print(await top(0))
