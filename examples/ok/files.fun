permit fs_write "codefun_demo_"
permit fs_read "codefun_demo_"

fn main():
    write_file("codefun_demo_out.txt", "written by CodeFun\n")
    let text = read_file("codefun_demo_out.txt")
    print("read back:", len(&text), "bytes")
    print(text)
