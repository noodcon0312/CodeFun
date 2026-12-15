struct Task:
    name: str
    size: int

fn sum_to(n: int) -> int:
    let mut total = 0
    for i in 0..n:
        total += i
    return total

fn greet(task: Task) -> str:
    return to_str("task ") + to_str(&task.name) + to_str(" has ") + to_str(task.size) + to_str(" items")

fn note(text: str):
    print("note:", text)

fn main():
    let a = spawn(sum_to, 100)
    let b = spawn(sum_to, 200)
    let first = join(a)
    let second = join(b)
    print(first, second, first + second)
    let task = Task(to_str("report"), 3)
    let h = spawn(greet, task)
    print(join(h))
    let n = spawn(note, to_str("from a worker"))
    join(n)
