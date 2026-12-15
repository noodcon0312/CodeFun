trait Area:
    fn area(self: &Self) -> float

struct S:
    v: float

impl Area for S:
    fn area(self: &S) -> int:
        return 1

fn main():
    print(1)
