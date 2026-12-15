async fn count_to(n: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < n:
        total += i
        i += 1
    return total

async fn summary(label: str, n: int) -> str:
    let part = count_to(n)
    return label + " " + to_str(await part)

async fn pair(n: int) -> int:
    let first = count_to(n)
    let second = count_to(n * 2)
    return await first + await second

fn main():
    let a = count_to(10)
    let b = count_to(100)
    print(await a, await b)
    let text = summary(to_str("sum"), 5)
    print(await text)
    let both = pair(50)
    print(await both)
    let many = count_to(1000)
    print(await many)
