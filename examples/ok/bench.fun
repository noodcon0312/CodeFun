fn fib(n: int) -> int:
    if n < 2:
        return n
    return fib(n - 1) + fib(n - 2)

fn main():
    print("fib(40) =", fib(40))
    let mut data = [0; 1000]
    let mut total = 0
    for round in 0..200000:
        for i in 0..1000:
            data[i] = data[i] + i
            total = wrap_add(total, data[i])
    print("total =", total)
