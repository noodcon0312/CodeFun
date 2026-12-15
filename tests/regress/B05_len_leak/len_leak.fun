fn mk() -> [str; 2]:
    return [to_str("a"), to_str("b")]

fn main():
    print(len(mk()))
