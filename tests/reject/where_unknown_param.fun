trait Shape:
    fn area(self: &Self) -> int

fn broken[T](x: T) -> T where U: Shape:
    return x

fn main():
    print(broken(1))
