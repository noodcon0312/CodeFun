trait Shape:
    fn area(self: &Self) -> int

fn need[T](x: T) -> int where T: Shape:
    return 2

fn main():
    print(need(5))
