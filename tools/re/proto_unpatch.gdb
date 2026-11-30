# Restores the original CheckCanSaveNow() call patched by proto_save.gdb.
# Usage: gdb -q -batch -p <pid> -x tools/proto_unpatch.gdb
set confirm off
set {unsigned char[5]}0x14158a4e7 = {0xe8, 0x44, 0xfc, 0xff, 0xff}
x/5xb 0x14158a4e7
detach
quit
