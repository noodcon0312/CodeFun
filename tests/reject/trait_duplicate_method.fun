trait A:
    fn f(self: &Self) -> int
struct S:
    v: int
impl A for S:
    fn f(self: &S) -> int:
        return 1
    fn f(self: &S) -> int:
        return 2
fn main():
    let s = S(1)
    print(s.f())
