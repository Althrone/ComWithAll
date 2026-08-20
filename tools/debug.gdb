# ComWithAll gdb 调试脚本
# 用法: gdb -q -batch -x tools/debug.gdb    (或 gdb -x tools/debug.gdb 交互)
file bin_debug/comwithall.exe
break main
run
bt
info line main
quit
