# ComWithAll 串口 <-> CAN 转换工具

一个使用命令行窗口交互的 **串口与CAN转换工具**，纯 C 实现（C99），技术栈为
`cserialport`（串口）与 `zlgcan`（CAN），用于测试串口<->CAN桥接链路的数据收发一致性。

## 功能

- **串口配置**：COM选择、波特率、校验位、数据位、停止位
- **串口收发**：调用 `libcserialport.dll`（C 接口），支持高精度定时发送（最高 **1ms**）
- **串口数据格式**：按《串口数据格式.md》（FDCAN Rx FIFO element）构造/解析，
  CAN 数据部分使用 **伪随机数表**（4096字节 xorshift 表，确定性、无耗时随机调用）
- **CAN配置**：ZLG 设备类型选择、设备索引、通道选择、CANFD 开关与波特率
- **CAN收发**：随机 CANID、随机数据、随机帧长、随机帧类型（标准/扩展、数据/远程、经典/FD）、
  随机帧加速（BRS），支持高精度定时（最高 1ms）
- **日志记录**：实时记录 TX/RX 帧（含时间戳、序列号、数据），自动对比收发是否一致

## 两种测试模式

1. **串口发送 -> CAN接收**：工具生成随机CAN帧，按 FDCAN element 格式通过串口发出，
   同时从 CAN 总线接收回环帧并校验一致性
2. **CAN发送 -> 串口接收**：工具通过 ZLG CAN 设备发送随机帧到总线，
   同时从串口接收 FDCAN element 数据并校验一致性

校验原理：每帧数据前 4 字节内嵌自增序列号，接收端通过序列号在发送历史（环形缓冲 8192 项）
中查找原始帧，逐字段对比 ID / DLC / 数据 / BRS；历史未命中时用伪随机数表重生成期望数据对比。

## 串口线上格式（FDCAN FIFO element，小端字序）

与 `CanUart`(STM32G0) 工程 MCU 端解析完全一致：

```
偏移 0..3  R0  小端  bit31 ESI | bit30 XTD | bit29 RTR | bit28..0 ID
偏移 4..7  R1  小端  bit31 ANMF|bit30..24 FIDX|bit21 FDF|bit20 BRS|bit19..16 DLC|bit15..0 TS
偏移 8..   数据段, 字节顺序存放(data[0]在前), 不足4字节倍数补0
```

- DLC 位于 **字节6的低4位**（对应 MCU `ParseCanDataLen`: `pbuf[head+6] & 0x0F`），FDF 在字节6的 bit5
- 数据段长度 = `ceil(DLC数据长/4)*4`（对应 MCU `total_needed = 8 + len + 对齐`）
- 整帧长度 = `8 + ceil(数据长/4)*4`：
  - 经典CAN dlc=1 → 12字节；dlc=5 → 16字节；dlc=8 → 16字节
  - CANFD dlc=1 → 12字节；dlc=12(24B) → 32字节；dlc=15(64B) → 72字节
- 数据段真实字节后补0对齐（dlc=1 时数据段 = `[随机数 00 00 00]`）

## 构建

需要 **MinGW-W64 gcc** 与 **CMake**：

```
D:\Software\Work\Qt\Qt5.14.2\Tools\mingw730_64\bin\gcc.exe
D:\Software\Work\CMake\bin\cmake.exe
```

一键构建（自动用 gendef + dlltool 生成 `libcserialport.dll` / `zlgcan.dll` 的导入库）：

```
build.cmd            Release 版 -> bin\comwithall.exe       (构建目录 build_release)
build.cmd debug      Debug 版   -> bin_debug\comwithall.exe (构建目录 build_debug, 可gdb调试)
```

首次全量编译约 10~30 秒（并行，`build.cmd` 用独立构建目录，Release/Debug 互不影响）；
之后增量编译只需几秒。

或手动：

```
cmake -S . -B build -G "MinGW Makefiles" ^
    -DCMAKE_BUILD_TYPE=Debug ^
    -DCMAKE_MAKE_PROGRAM=<mingw>/mingw32-make.exe ^
    -DCMAKE_C_COMPILER=<mingw>/gcc.exe ^
    -DMINGW_BIN=<mingw>
cmake --build build
```

产物输出：Release → `bin\`，Debug → `bin_debug\`（各自带 DLL + kerneldlls）。

## GDB 调试

Debug 版使用 `-O0 -g3` 编译（含宏定义信息，可单步/查看变量）。

```
gdb bin_debug\comwithall.exe
```

示例（`tools/debug.gdb` / `tools/debug_unit.gdb` 提供了批处理脚本）：

```
(gdb) break main                 # 断点
(gdb) break fdcan_encode         # 在编解码函数断点
(gdb) run
(gdb) bt                         # 调用栈
(gdb) print f->dlc               # 查看变量
(gdb) next / step                # 单步
(gdb) quit
```

> 注意：`comwithall.exe` 是交互式程序，直接 `run` 会停在 `main` 断点；
> 调试纯逻辑（编解码/校验）建议用 `unit_test`（无需硬件）：
> `gdb bin_debug\unit_test.exe`

> 注：`zlgcan.dll` 依赖 VC++ 2013 运行时（MSVCR120/MSVCP120），目标机器需安装
> “Visual C++ 2013 Redistributable”（Win10 大多自带或可从微软下载）。

## 运行

```
bin\comwithall.exe
```

按菜单数字操作即可。配置自动保存到 `comwithall.ini`，日志写入 `comwithall.log`。

## 单元测试

```
cmake --build build   # 附带构建 unit_test.exe / serial_test.exe
bin\unit_test.exe     # 格式编解码 + 随机生成 + 校验逻辑测试（无需硬件）
bin\serial_test.exe [COM]  # 串口写入 + 定时精度实测（需要真实串口）
```

## 源码结构

```
src\common.h          公共类型/宏
src\cserialport_capi.h libcserialport C 接口声明
src\config.h/c        配置加载/保存(INI)
src\timer.h/c         高精度定时(timeBeginPeriod + QPC, 最高1ms)
src\log.h/c           日志(控制台+文件)
src\fdcanfmt.h/c      FDCAN element 编码/解码 + 流式解析
src\randgen.h/c       伪随机数表 + 随机帧生成 + 收发一致性校验
src\serial.h/c        串口封装(cserialport)
src\zcan.h/c          CAN封装(zlgcan)
src\main.c            交互菜单 + 两种测试模式
src\randtbl.inc       伪随机数表(自动生成)
tools\                构建辅助与测试
```
