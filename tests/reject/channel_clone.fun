fn main():
    let ch = channel[int]()
    let copy = clone(&ch)
    copy.send(1)
