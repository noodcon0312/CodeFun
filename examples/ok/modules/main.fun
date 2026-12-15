import geometry

fn main():
    let r = geometry.Rect(3, 4)
    print("area:", geometry.area(&r))
    let s = geometry.square(5 * geometry.UNIT)
    print("square area:", s.area())
