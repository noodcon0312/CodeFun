async fn maker(ch: Channel[int], n: int) -> int:
    let mut i = 0
    while i < n:
        ch.send(i * 2)
        i += 1
    ch.close()
    return n

async fn taker(ch: Channel[int], n: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < n:
        total += ch.recv()
        i += 1
    return total

async fn pair(n: int) -> int:
    let ch = channel[int]()
    let producer = maker(share(ch), n)
    let consumer = taker(ch, n)
    await producer
    return await consumer

async fn napper(n: int) -> int:
    sleep(20)
    return n

fn main():
    let one = pair(100)
    let two = pair(50)
    print(await one + await two)
    let a = napper(1)
    let b = napper(2)
    let c = napper(3)
    print(await a + await b + await c)
