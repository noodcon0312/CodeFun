trait Area:
    fn area(self: &Self) -> float

struct S:
    v: float

impl Area for S:
    fn area(self: &S) -> float:
        return self.v

    fn extra(self: &S) -> int:
        return 1

fn main():
    print(1)
