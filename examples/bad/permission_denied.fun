fn main():
    write_file("/etc/passwd", "oops")
    let s = read_file("secret.txt")
    print(s)
