trait Area:
    fn area(self: &Self) -> float

struct Square:
    side: float

struct Circle:
    r: float

impl Area for Square:
    fn area(self: &Square) -> float:
        return self.side * self.side

fn total[T: Area](v: &list[T]) -> float:
    let mut sum = 0.0
    let mut i = 0
    while i < len(v):
        sum += v[i].area()
        i += 1
    return sum

fn main():
    let mut circles = list[Circle]()
    push(&mut circles, Circle(1.0))
    print(total(&circles))
