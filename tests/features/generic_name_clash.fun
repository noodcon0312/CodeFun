struct Pair[T]:
    a: T
    b: T

struct Pair__int:
    z: float

fn id[T](v: T) -> T:
    return v

fn id__int(v: int) -> int:
    return v * 1000

struct _int:
    v: int

fn main():
    let p = Pair(1, 2)
    let n = 4
    print(id(7), id__int(7), id[_int](_int(3)).v, *id[&int](&n))
    print(Pair__int(1.5).z)
    print(id(to_str("s")))
