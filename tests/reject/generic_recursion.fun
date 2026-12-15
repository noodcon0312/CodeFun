fn f[T](x: T) -> int:
    return g[list[T]](x)

fn g[T](x: T) -> int:
    return f[list[T]](x)

fn main():
    print(f[int](1))
