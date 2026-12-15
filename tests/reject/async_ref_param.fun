async fn measure(s: &str) -> int:
    return len(s)

fn main():
    let text = to_str("hello")
    print(await measure(&text))
