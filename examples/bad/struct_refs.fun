struct Holder:
    r: &int

fn main():
    let x = 1
    let h = Holder(&x)
