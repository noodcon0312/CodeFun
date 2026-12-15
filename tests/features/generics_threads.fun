struct Work[T]:
    value: T
    tag: str

fn apply[T](w: Work[T]) -> T:
    print(w.tag)
    return clone(&w.value)

fn add[T](a: T, b: T) -> T:
    return a + b

fn main():
    let w = Work(7, to_str("worker"))
    let h = spawn(apply, w)
    print(join(h))
    let h2 = spawn(apply, Work(to_str("typing"), to_str("text")))
    print(join(h2))
    print(add(2, 3), add(1.5, 2.5))
