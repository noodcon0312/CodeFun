struct Person:
    name: str
    age: int
    scores: list[int]

fn new_person(name: str, age: int) -> Person:
    return Person(name, age, list[int]())

fn add_score(p: &mut Person, s: int):
    push(&mut p.scores, s)

fn average(p: &Person) -> float:
    let n = len(&p.scores)
    if n == 0:
        return 0.0
    let mut total = 0
    for i in 0..n:
        total += p.scores[i]
    return to_float(total) / to_float(n)

fn describe(p: &Person) -> str:
    return p.name + " is " + to_str(p.age) + " years old"

fn take(p: Person) -> int:
    return len(&p.scores)

fn main():
    let mut alice = new_person(to_str("Alice"), 30)
    add_score(&mut alice, 90)
    add_score(&mut alice, 85)
    alice.add_score(100)
    print(describe(&alice))
    print("average:", average(&alice))

    let backup = clone(&alice)
    add_score(&mut alice, 10)
    print("scores:", len(&backup.scores), "vs", len(&alice.scores))

    let first = &alice.scores[0]
    print("first score:", *first)
    alice.age += 1
    print("moved count:", take(alice))

    let mut words = list[str]()
    push(&mut words, to_str("alpha"))
    push(&mut words, to_str("beta"))
    let mut joined = to_str("")
    for i in 0..len(&words):
        joined += &words[i]
        joined += ","
    print(joined)
    let last = pop(&mut words)
    print("popped", last, "left", len(&words))
