async fn producer(orders: Channel[int], count: int) -> int:
    let mut i = 0
    while i < count:
        orders.send(i * 3)
        i += 1
    orders.close()
    return count

async fn consumer(orders: Channel[int], count: int) -> int:
    let mut total = 0
    let mut i = 0
    while i < count:
        total += orders.recv()
        i += 1
    return total

fn greeter(box: Channel[str], first: str, second: str) -> int:
    let size = len(&first) + len(&second)
    sleep(2)
    box.send(first)
    box.send(second)
    box.close()
    return size

fn main():
    let orders = channel[int]()
    let maker = producer(share(&orders), 6)
    let taker = consumer(orders, 6)
    await maker
    print(await taker)

    let box = channel[str]()
    let greeter_handle = spawn(greeter, share(&box), to_str(1) + " first", to_str(2) + " second")
    print(box.recv())
    print(box.recv())
    print(join(greeter_handle))
