trait A:
    fn fa(self: &Self) -> int

trait B:
    fn fb(self: &Self) -> int

struct S:
    v: int

struct T2:
    v: int

impl A for S:
    fn fa(self: &S) -> int:
        return self.v

impl B for S:
    fn fb(self: &S) -> int:
        return self.v + 1

impl A for T2:
    fn fa(self: &T2) -> int:
        return 0

fn both[U: A + B](v: &U) -> int:
    return v.fa() + v.fb()

fn main():
    let t = T2(1)
    print(both(&t))
