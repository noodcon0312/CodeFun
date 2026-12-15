trait Shape:
    fn area(self: &Self) -> float
    fn name(self: &Self) -> str
    fn grow(self: &mut Self, k: float)

trait Value:
    fn value(self: &Self) -> int

struct Square:
    side: float

struct Rect:
    w: float
    h: float

struct Counter:
    n: int

impl Shape for Square:
    fn area(self: &Square) -> float:
        return self.side * self.side

    fn name(self: &Square) -> str:
        return to_str("square")

    fn grow(self: &mut Square, k: float):
        self.side *= k

impl Shape for Rect:
    fn area(self: &Rect) -> float:
        return self.w * self.h

    fn name(self: &Rect) -> str:
        return to_str("rect")

    fn grow(self: &mut Rect, k: float):
        self.w *= k
        self.h *= k

impl Value for Counter:
    fn value(self: &Counter) -> int:
        return self.n

struct Pair[T: Shape]:
    first: T
    second: T

fn total_area[T: Shape](v: &list[T]) -> float:
    let mut total = 0.0
    let mut i = 0
    while i < len(v):
        total += v[i].area()
        i += 1
    return total

fn best[T: Shape](v: &list[T]) -> int:
    let mut at = 0
    let mut i = 1
    while i < len(v):
        if v[i].area() > v[at].area():
            at = i
        i += 1
    return at

fn enlarge[T: Shape](v: &mut T, k: float):
    v.grow(k)

fn pair_area[T: Shape](p: &Pair[T]) -> float:
    return p.first.area() + p.second.area()

fn describe[T: Shape](v: &T) -> str:
    return v.name() + " with area " + to_str(v.area())

fn main():
    let mut rects = list[Rect]()
    push(&mut rects, Rect(2.0, 3.0))
    push(&mut rects, Rect(1.5, 1.5))
    print(describe(&rects[0]))
    print(total_area(&rects))
    print(best(&rects))
    let mut one = rects[0]
    enlarge(&mut one, 2.0)
    print(one.area(), one.name())
    let pair = Pair[Rect](one, Rect(1.0, 1.0))
    print(pair_area(&pair))
    let count = Counter(41)
    print(count.value())
