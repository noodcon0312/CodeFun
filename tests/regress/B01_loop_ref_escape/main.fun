fn main():
    let x = 0
    let mut r = &x
    for i in 0..10:
        r = &i
    print(*r)
