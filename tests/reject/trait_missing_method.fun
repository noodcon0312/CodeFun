trait Area:
    fn area(self: &Self) -> float
    fn label(self: &Self) -> str

struct S:
    v: float

impl Area for S:
    fn area(self: &S) -> float:
        return self.v

fn main():
    print(1)
