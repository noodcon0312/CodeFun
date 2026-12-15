struct S:
    v: int

impl Nope for S:
    fn f(self: &S) -> int:
        return self.v

fn main():
    print(1)
