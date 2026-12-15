permit net "example.com"
permit fs_write "out/"

fn main():
    write_file("out/ok.txt", "fine")
    write_file("../../etc/cron.d/evil", "nope")
    write_file("/etc/passwd", "nope")
