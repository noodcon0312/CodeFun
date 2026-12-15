fn main():
    let x = 0
    let mut r = &x
    for i in 0..3:
        r = &i
        break
    print(*r)
