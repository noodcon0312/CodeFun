struct Box:
    label: str
    items: list[str]

fn consume(s: str) -> int:
    return len(&s)

fn find(words: &list[str], target: &str) -> int:
    for i in 0..len(words):
        let copy = clone(&words[i])
        if copy == target:
            return i
        for j in 0..2:
            let tmp = to_str("tmp") + &copy
            if len(&tmp) > 100:
                return -1
    return -2

fn build(n: int) -> Box:
    let mut b = Box(to_str("box"), list[str]())
    for i in 0..n:
        let s = to_str(i) 
        push(&mut b.items, s)
    return b

fn pick(flag: bool) -> str:
    let a = to_str("first")
    let b = to_str("second")
    if flag:
        return a
    return b

fn main():
    let mut words = list[str]()
    push(&mut words, to_str("x"))
    push(&mut words, to_str("y"))
    print(find(&words, "y"), find(&words, "zzz"))

    let mut s = to_str("hello")
    let n = consume(s)
    s = to_str("again")
    print(n, s)

    let mut b = build(3)
    b = build(2)
    print(len(&b.items), b.label)

    if (to_str("a") + "b") == "ab":
        print("temp ok")

    let t = to_str("once")
    while true:
        print(consume(t))
        break

    let mut k = 0
    while k < 3:
        let local = to_str("loop")
        if k == 1:
            k += 1
            continue
        print(local, k)
        k += 1

    print(pick(true), pick(false))
    let mut all = list[Box]()
    for i in 0..3:
        push(&mut all, build(i))
    print(len(&all), len(&all[2].items))
    let c = clone(&all)
    print(len(&c))
    print(to_str(3.5) + to_str(true) + to_str(42))
