fn read_total(values: &list[int]) -> int:
    return len(values)

fn main():
    let values = list[int]()
    let h = spawn(read_total, &values)
    print(join(h))
