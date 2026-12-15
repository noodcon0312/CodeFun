fn depth(n: int) -> int:
    if n == 0:
        return 0
    return 1 + depth(n - 1)

fn main():
    print(depth(1000))
    print(depth(100000000))
