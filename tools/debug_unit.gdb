# gdb 变量级验证 (针对 unit_test.exe)
file bin_debug/unit_test.exe
break fdcan_encode
run
bt
print f->dlc
print f->len
print f->data[0]
next
print f->id
quit
