trait Shape:
    fn area(self: &Self) -> float

trait Named:
    fn name(self: &Self) -> str

struct Square:
    side: float

struct Circle:
    r: float

impl Shape for Square:
    fn area(self: &Square) -> float:
        return self.side * self.side

impl Named for Square:
    fn name(self: &Square) -> str:
        return to_str("square")

impl Shape for Circle:
    fn area(self: &Circle) -> float:
        return 3.0 * self.r * self.r

impl Named for Circle:
    fn name(self: &Circle) -> str:
        return to_str("circle")

fn describe[T: Shape + Named](v: &T) -> str:
    return v.name() + " " + to_str(v.area())

fn main():
    let s = Square(4.0)
    let c = Circle(2.0)
    print(describe(&s))
    print(describe(&c))
