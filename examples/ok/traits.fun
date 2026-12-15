trait Shape:
    fn area(self: &Self) -> float
    fn scale(self: &mut Self, factor: float)

trait Named:
    fn name(self: &Self) -> str

struct Square:
    side: float

struct Circle:
    radius: float

impl Shape for Square:
    fn area(self: &Square) -> float:
        return self.side * self.side

    fn scale(self: &mut Square, factor: float):
        self.side *= factor

impl Shape for Circle:
    fn area(self: &Circle) -> float:
        return 3.14159 * self.radius * self.radius

    fn scale(self: &mut Circle, factor: float):
        self.radius *= factor

impl Named for Square:
    fn name(self: &Square) -> str:
        return to_str("square")

impl Named for Circle:
    fn name(self: &Circle) -> str:
        return to_str("circle")

fn describe[T: Shape + Named](v: &T) -> str:
    return v.name()

fn total[T: Shape](v: &list[T]) -> float:
    let mut sum = 0.0
    let mut i = 0
    while i < len(v):
        sum += v[i].area()
        i += 1
    return sum

fn main():
    let mut squares = list[Square]()
    push(&mut squares, Square(2.0))
    push(&mut squares, Square(3.0))
    print(describe(&squares[0]))
    print(total(&squares))
    let mut c = Circle(1.0)
    c.scale(2.0)
    print(c.area())
