const SIZE = 50

fn fib(n: int) -> int:
    if n < 2:
        return n
    return fib(n - 1) + fib(n - 2)

fn factorial(n: int) -> int:
    let mut result = 1
    for i in 1..n + 1:
        result *= i
    return result

fn is_prime(n: int) -> bool:
    if n < 2:
        return false
    let mut d = 2
    while d * d <= n:
        if n % d == 0:
            return false
        d += 1
    return true

fn main():
    print("fibonacci:")
    for i in 0..10:
        print("  fib(", i, ") =", fib(i))
    print("20! =", factorial(20))

    let mut sieve = [true; SIZE]
    for i in 2..SIZE:
        if sieve[i]:
            let mut j = i * i
            while j < SIZE:
                sieve[j] = false
                j += i
    let mut count = 0
    for i in 2..SIZE:
        if sieve[i]:
            count += 1
    print("primes below", SIZE, ":", count)
    print("97 prime?", is_prime(97), " 91 prime?", is_prime(91))

    let nums = [2.0, 3.5, 4.5, 10.0]
    let mut total = 0.0
    for x in nums:
        total += x
    print("mean =", total / to_float(len(nums)), " sqrt(2) =", sqrt(2.0))

    print("wrapped:", wrap_add(9223372036854775807, 1))
