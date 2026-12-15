trait Area:
    fn area(self: &Self) -> float

struct Box2[T]:
    item: T

impl Area for Box2:
    fn area(self: &Box2) -> float:
        return 0.0

fn main():
    print(1)
