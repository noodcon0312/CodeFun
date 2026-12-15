# run with: codefun run examples/ffi/calls_c.fun --allow=ffi
permit ffi "helpers.c"
permit ffi "m"

extern fn gcd(a: int, b: int) -> int
extern fn cbrt(x: float) -> float
extern fn abs(x: c_int) -> c_int

fn main():
    print(gcd(84, 36))
    print(cbrt(8.0))
    print(abs(-7))
