fn main():
    let mut i = 0
    let mut s = 0
    while i >= 0:
        s = wrap_add(wrap_mul(s, 31), i % 7)
        i = wrap_add(i, 1)
        if i == 0:
            break
    print(s)
