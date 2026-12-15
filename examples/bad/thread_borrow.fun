fn total(values: &list[int]) -> int:
    return len(values)

fn main():
    let values = list[int]()
    let handle = spawn(total, &values)
    print(join(handle))
