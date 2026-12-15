trait Area:
    fn area(self: &Self) -> float

struct S:
    v: float

impl Area for S:
    fn area(self: &S) -> float:
        return self.v

impl Area for S:
    fn area(self: &S) -> float:
        return self.v + 1.0

fn main():
    print(1)
