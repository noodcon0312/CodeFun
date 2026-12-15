trait Job:
    fn run(self: &Self) -> int

struct S:
    v: int

impl Job for S:
    async fn run(self: &S) -> int:
        return self.v

fn main():
    print(1)
