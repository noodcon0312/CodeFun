import shapes

impl shapes.Show for shapes.Point:
    fn show(self: &shapes.Point) -> str:
        return to_str(self.x) + "," + to_str(self.y)

fn render[T: shapes.Show](v: &T) -> str:
    return "[" + v.show() + "]"

fn main():
    let p = shapes.Point(3, 4)
    print(p.show())
    print(render(&p))
