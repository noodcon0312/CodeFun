struct Vec2:
    x: float
    y: float

struct Item:
    name: str
    pos: Vec2
    tags: list[str]

struct Grid:
    cells: [[int; 3]; 3]
    label: str

fn inc(x: &mut int):
    *x += 1

fn swap_vals(a: &mut int, b: &mut int):
    let t = *a
    *a = *b
    *b = t

fn dist2(a: Vec2, b: Vec2) -> float:
    let dx = a.x - b.x
    let dy = a.y - b.y
    return dx * dx + dy * dy

fn make_item(n: &str) -> Item:
    let mut tags = list[str]()
    push(&mut tags, to_str("new"))
    return Item(to_str(n), Vec2(1.5, 2.5), tags)

fn grade(score: int) -> str:
    if score >= 90:
        return to_str("A")
    elif score >= 80:
        return to_str("B")
    elif score >= 70:
        return to_str("C")
    else:
        return to_str("F")

fn sum_to(n: int) -> int:
    let mut s = 0
    let mut i = 0
    while true:
        if i > n:
            break
        i += 1
        if i % 2 == 0:
            continue
        s += i
    return s

fn first_word_len(s: &str) -> int:
    let mut n = 0
    while n < len(s):
        if char_at(s, n) == 32:
            return n
        n += 1
    return n

fn main():
    let mut a = 1
    let mut b = 2
    inc(&mut a)
    swap_vals(&mut a, &mut b)
    print("a b", a, b)

    print(dist2(Vec2(0.0, 0.0), Vec2(3.0, 4.0)))
    let mut it = make_item("lamp")
    push(&mut it.tags, to_str("lit"))
    it.pos.x = 9.5
    print(it.name, it.pos.x, it.pos.y, len(&it.tags), it.tags[1])

    let mut g = Grid([[0; 3]; 3], to_str("grid"))
    for r in 0..3:
        for c in 0..3:
            g.cells[r][c] = r * 3 + c
    let mut tot = 0
    for r in 0..3:
        for c in 0..3:
            tot += g.cells[r][c]
    print(g.label, tot, g.cells[2][2])

    print(grade(95), grade(85), grade(75), grade(10))
    print("sum odd", sum_to(10))
    print("word", first_word_len("hello world"))

    let s1 = to_str("abc")
    let s2 = to_str("abc")
    print(s1 == s2, s1 != "abd", "x" + "y" == "xy")
    let sub = substr(&s1, 1, 3)
    print(sub, len(&sub))

    let mut rows = list[list[int]]()
    for i in 0..3:
        let mut row = list[int]()
        for j in 0..i + 1:
            push(&mut row, i * j)
        push(&mut rows, row)
    let mut cnt = 0
    for i in 0..len(&rows):
        cnt += len(&rows[i])
    print("cells", cnt, rows[2][2])
    let cl = clone(&rows)
    clear(&mut rows)
    print(len(&rows), len(&cl))

    let v = 5
    let v = v * 2
    let w = to_float(v) / 4.0
    print(v, w, min(3, 9), max(3, 9), abs(-4), fabs(-2.5), to_int(7.9))
    print(1.0, 100000000.0, 0.1 + 0.2, 1e21)
    print(not true or false and true, -v)
