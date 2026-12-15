async fn job(n: int) -> int:
    let mut s = 0
    let mut i = 0
    while i < n:
        s += i
        i += 1
    return s

fn main():
    let a = job(1000)
    let b = job(2000)
    let c = job(3000)
    let d = job(4000)
    print(await a, await b, await c, await d)
