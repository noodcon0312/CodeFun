struct Order:
    id: int
    amount: int

fn producer(ch: Channel[Order], n: int):
    let mut i = 0
    while i < n:
        ch.send(Order(i, i * 10))
        i += 1
    ch.close()

fn counter(ch: Channel[int], n: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < n:
        total += ch.recv()
        i += 1
    return total

fn main():
    let orders = channel[Order]()
    let worker = spawn(producer, share(orders), 4)
    let mut sum = 0
    let mut i = 0
    while i < 4:
        let o = orders.recv()
        sum += o.amount
        i += 1
    join(worker)
    print(sum)

    let work = channel[int]()
    let left = spawn(counter, share(work), 1000)
    let right = spawn(counter, share(work), 1000)
    let mut i2 = 0
    while i2 < 2000:
        work.send(1)
        i2 += 1
    work.close()
    print(join(left) + join(right))

    let quiet = channel[str]()
    let text = to_str(7) + " apples"
    quiet.send(text)
    print(quiet.recv(), len(quiet))
    quiet.close()

    let napper = channel[int]()
    let t = spawn(sleeper, share(napper))
    print(napper.recv())
    join(t)

fn sleeper(ch: Channel[int]):
    sleep(5)
    ch.send(42)
