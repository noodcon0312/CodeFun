# the data dependency (s) keeps gcc from constant-folding the loop away.
fn main():
    let mut i = 0
    let mut s = 0
    while i >= 0:
        s = wrap_add(s, i)
        i = wrap_add(i, 1)
        if i == 0:
            break
    print(s)
