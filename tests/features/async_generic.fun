trait Show:
    fn show(self: &Self) -> str

struct Point:
    x: int
    y: int

impl Show for Point:
    fn show(self: &Point) -> str:
        return to_str(self.x) + "," + to_str(self.y)

async fn render[T: Show](v: T) -> str:
    return "[" + v.show() + "]"

fn main():
    let p = Point(3, 4)
    let t = render(p)
    print(await t)
    let u = render(Point(1, 2))
    print(await u)
