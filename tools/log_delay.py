#!/usr/bin/env python3
"""
从 comwithall.log 解析 TX/RX 帧，按帧完整内容(ID/DLC/LEN/类型/数据)匹配，计算延迟。

用法: python tools/log_delay.py [日志文件路径]
"""

import sys
import os
import re
from datetime import datetime
from collections import defaultdict


def parse_ts(s):
    s = s.strip("[]")
    try:
        return datetime.strptime(s, "%Y-%m-%d %H:%M:%S.%f")
    except:
        return None


def parse_line(line):
    """解析一行日志，返回 (时间戳, 类型('TX'/'RX'), 源, 帧信息dict) 或 None"""
    # 格式: [ts] TX/RX #N \tSRC\tID=0xXXX\tDLC=N\tLEN=N\tTYPE\t[DATA]\t[状态]
    m = re.match(
        r'\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d+)\]\s+(TX|RX)\s+#\d+\s+\S+\t'
        r'(ID=0x[0-9A-Fa-f]+)\t(DLC=\d+)\t(LEN=\d+)\t(\S+)\t(\[.*?\])',
        line
    )
    if not m:
        return None
    
    ts = parse_ts(m.group(1))
    if not ts:
        return None
    
    kind = m.group(2)  # TX or RX
    src = line.split('\t')[1].strip() if '\t' in line else '?'
    
    # 帧信息
    frame = {
        'id': m.group(3),      # ID=0xXXX
        'dlc': m.group(4),     # DLC=N
        'len': m.group(5),     # LEN=N
        'type': m.group(6),    # 帧类型 STD/EXT/STD-FD/...
        'data': m.group(7),    # [HEX ...]
    }
    
    return (ts, kind, src, frame, line)


def parse_log(path):
    tx_list, rx_list = [], []
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            r = parse_line(line)
            if r:
                ts, kind, src, frame, raw = r
                if kind == 'TX':
                    tx_list.append((ts, src, frame, raw))
                else:
                    rx_list.append((ts, src, frame, raw))
    return tx_list, rx_list


def frame_key(frame):
    """帧匹配键: ID + DLC + LEN + TYPE + DATA"""
    return (frame['id'], frame['dlc'], frame['len'], frame['type'], frame['data'])


def main():
    path = None
    for a in sys.argv[1:]:
        if os.path.exists(a):
            path = a
            break
    if not path:
        for c in ["bin/comwithall.log", "comwithall.log", "../bin/comwithall.log"]:
            if os.path.exists(c):
                path = c
                break
        if not path:
            print("Error: cannot find log. Usage: python log_delay.py <path>")
            sys.exit(1)

    tx_list, rx_list = parse_log(path)
    print(f"Log: {path}")
    print(f"TX: {len(tx_list)}, RX: {len(rx_list)}")

    # 按帧完整内容键分组
    by_key = defaultdict(lambda: {'tx': [], 'rx': []})
    for ts, src, frame, raw in tx_list:
        by_key[frame_key(frame)]['tx'].append((ts, src, raw))
    for ts, src, frame, raw in rx_list:
        by_key[frame_key(frame)]['rx'].append((ts, src, raw))

    print(f"\n{'ID':<16} {'DLC':<6} {'LEN':<6} {'TYPE':<20} {'TX_src':<6} {'RX_src':<6} {'TX_time':<26} {'RX_time':<26} {'Delay(ms)':<12}")
    print("-" * 120)

    total = 0
    for key in sorted(by_key.keys(), key=lambda k: (int(k[0].split('=')[1], 16), k[1], k[2])):
        txes = by_key[key]['tx']
        rxs = by_key[key]['rx']
        if not txes or not rxs:
            continue
        fid, dlc, ln, typ, data = key
        for tx_ts, tx_src, _ in txes:
            for rx_ts, rx_src, _ in rxs:
                delay = (rx_ts - tx_ts).total_seconds() * 1000
                tx_str = tx_ts.strftime("%H:%M:%S.%f")[:-3]
                rx_str = rx_ts.strftime("%H:%M:%S.%f")[:-3]
                print(f"{fid:<16} {dlc:<6} {ln:<6} {typ:<20} {tx_src:<6} {rx_src:<6} {tx_str:<26} {rx_str:<26} {delay:<12.3f}")
                total += 1

    print(f"\nTotal matched pairs: {total}")


if __name__ == "__main__":
    main()
