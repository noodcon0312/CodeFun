trait A:
    fn f(self: &Self) -> int

trait B:
    fn f(self: &Self) -> int

struct S:
    v: int

impl A for S:
    fn f(self: &S) -> int:
        return self.v

impl B for S:
    fn f(self: &S) -> int:
        return self.v + 1

fn main():
    let s = S(3)
    print(s.f())
