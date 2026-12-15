fn countdown(n: int) -> int:
    return countdown(n - 1)

fn ping(n: int) -> int:
    return pong(n)

fn pong(n: int) -> int:
    return ping(n + 1)

fn main():
    print(countdown(3))
