const UNIT = 1

struct Rect:
    w: int
    h: int

fn area(r: &Rect) -> int:
    return r.w * r.h

fn square(side: int) -> Rect:
    return Rect(side, side)
