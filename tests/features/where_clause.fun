trait Shape:
    fn area(self: &Self) -> int
    fn name(self: &Self) -> str

struct Square:
    side: int

struct Rect:
    w: int
    h: int

impl Shape for Square:
    fn area(self: &Square) -> int:
        return self.side * self.side
    fn name(self: &Square) -> str:
        return to_str(1) + " square"

impl Shape for Rect:
    fn area(self: &Rect) -> int:
        return self.w * self.h
    fn name(self: &Rect) -> str:
        return to_str(2) + " rect"

struct Holder[T] where T: Shape:
    item: T
    label: str

fn total[T](v: &list[T]) -> int where T: Shape:
    let mut sum = 0
    for i in 0..len(v):
        sum += v[i].area()
    return sum

fn describe[T: Shape](x: &T) -> str where T: Shape:
    let a = x.area()
    return x.name() + " " + to_str(a)

fn main():
    let mut shapes = list[Square]()
    shapes.push(Square(2))
    shapes.push(Square(5))
    print(total[Square](&shapes))

    let mut rects = list[Rect]()
    rects.push(Rect(2, 3))
    print(total[Rect](&rects))

    let h = Holder[Square](Square(6), to_str(9) + " holder")
    print(h.label, h.item.area())
    print(describe[Rect](&rects[0]))
