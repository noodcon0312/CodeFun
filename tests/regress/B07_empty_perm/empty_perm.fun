permit fs_write ""

fn main():
    write_file("/tmp/codefun_bt_should_not_exist.txt", "owned")
    print("wrote anywhere")
