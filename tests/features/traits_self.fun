trait Sized2:
    fn size(self: &Self) -> int
    fn grown(self: &Self, by: int) -> Self

struct Count:
    n: int

impl Sized2 for Count:
    fn size(self: &Self) -> int:
        return self.n

    fn grown(self: &Self, by: int) -> Self:
        return Count(self.n + by)

fn bump[T: Sized2](v: &T, by: int) -> T:
    return v.grown(by)

fn main():
    let a = Count(2)
    let b = bump(&a, 5)
    print(a.size(), b.size())
