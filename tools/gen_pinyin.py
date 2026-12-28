#!/usr/bin/env python3
"""
gen_pinyin.py — 生成声母+韵母+声调拼音输入法数据及联想词库
  v3: 声母→韵母→声调 三阶输入, 一字一音精确匹配, 附带常用联想词。

数据源:
    jieba dict.txt  —— 单字+双字词真实语料词频
    pypinyin (TONE3) —— 汉字→带声调数字拼音(zhong1, lv4…)

产出:
    1. 声母表(含零声母) + 韵母表(含 ü 系)
    2. 音节拆分表 {initial_idx, final_idx, tone}
    3. 字频排序常用字表(默认 1500 字), 每字 5B + 扩展 2B 联想偏移
    4. 联想词表(双字词首字→后续字频率排序)
    5. tools/pola.map 自动增补候选字

用法: python3 tools/gen_pinyin.py [--count 1500] [--links 8]
"""
import argparse
import codecs
import os
import re
import sys

import jieba
from pypinyin import Style, lazy_pinyin

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_H = os.path.join(ROOT, "firmware", "src", "ui", "PinyinData.h")
MAP = os.path.join(ROOT, "firmware", "tools", "pola.map")

# 声母表: 保持传统顺序, 零声母 '' 排最后(索引 0 保留)
INITIALS = ['b', 'p', 'm', 'f', 'd', 't', 'n', 'l',
            'g', 'k', 'h', 'j', 'q', 'x',
            'zh', 'ch', 'sh', 'r', 'z', 'c', 's',
            'y', 'w', '']
INITIAL_DISPLAY = {
    '': '\u2205',  # ∅ 零声母显示符号
}

# 韵母表: 按拼音方案顺序
FINALS = [
    'a', 'o', 'e', 'i', 'u', 'v',
    'ai', 'ei', 'ao', 'ou', 'er',
    'an', 'en', 'ang', 'eng', 'ong',
    'ia', 'ie', 'iao', 'iu', 'ian', 'in', 'iang', 'ing', 'iong',
    'ua', 'uo', 'uai', 'ui', 'uan', 'un', 'uang', 'ueng',
    've', 'van', 'vn',
]

# 韵母兼容别名: pypinyin 某些版本可能返回全拼形式(iou/uei/uen),
# 需要统一归并为简写(iu/ui/un), 与 FINALS 表一致。
FINAL_ALIAS = {
    'iou': 'iu', 'uei': 'ui', 'uen': 'un',
}

# 声母→兼容韵母筛选: 只显示能拼出有效音节的组合
# 由音节表自动推导, 见 build_valid_combos()


def is_cjk(ch):
    return '\u4e00' <= ch <= '\u9fff'


# j/q/x/y 后 u 实际是 ü, pypinyin TONE3 不区分拼写
U_INITIALS = {'j', 'q', 'x', 'y'}
U_FINAL_MAP = {'u': 'v', 'ue': 've', 'uan': 'van', 'un': 'vn'}


def decompose_pinyin(py_tone):
    """分解 'zhong1' → ('zh', 'ong', 1)"""
    tone = 0
    if py_tone and py_tone[-1].isdigit():
        tone = int(py_tone[-1])
        py = py_tone[:-1]
    else:
        py = py_tone
    for init in sorted(INITIALS, key=len, reverse=True):
        if init and py.startswith(init):
            final = py[len(init):]
            break
    else:
        init = ''
        final = py

    # j/q/x/y 后 u/ue/uan/un → ü/üe/üan/ün (v/ve/van/vn)
    if init in U_INITIALS and final in U_FINAL_MAP:
        final = U_FINAL_MAP[final]
    if final in FINAL_ALIAS:
        final = FINAL_ALIAS[final]
    return init, final, tone


def load_freq_chars(count):
    """jieba 词频表 → [(字, 声母, 韵母, 声调, 频次), ...] 按频率降序"""
    dict_path = os.path.join(os.path.dirname(jieba.__file__), "dict.txt")
    freq = {}
    with codecs.open(dict_path, 'r', 'utf-8') as f:
        for line in f:
            parts = line.strip().split(' ')
            if len(parts) < 2:
                continue
            word, f_ = parts[0], parts[1]
            if len(word) == 1 and is_cjk(word):
                try:
                    freq[word] = freq.get(word, 0) + int(f_)
                except ValueError:
                    continue
    ranked = sorted(freq.items(), key=lambda kv: -kv[1])
    out = []
    for ch, f_ in ranked:
        py = lazy_pinyin(ch, style=Style.TONE3, errors='ignore')
        if not py or not py[0]:
            continue
        raw = py[0].lower()
        init, final, tone = decompose_pinyin(raw)
        if not final:  # 罕见: 纯声母无韵母(几乎不存在)
            continue
        out.append((ch, init, final, tone))
        if len(out) >= count:
            break
    return out


def build_syll_table(chars):
    """音节去重 → {(init, final, tone): idx}"""
    uniq = sorted({(c[1], c[2], c[3]) for c in chars})
    return {u: i for i, u in enumerate(uniq)}, uniq


def build_valid_combos(syll_set):
    """推导声母→韵母有效组合(只显示能拼出字的韵母)"""
    combo = {}
    for init, final, tone in syll_set:
        combo.setdefault(init, set()).add(final)
    return {k: sorted(v, key=lambda f: FINALS.index(f) if f in FINALS else 99)
            for k, v in combo.items()}


def load_word_links(chars, char_idx, max_links):
    """jieba 双字词 → {首字序号: [(次字序号, 频次), ...]}"""
    dict_path = os.path.join(os.path.dirname(jieba.__file__), "dict.txt")
    links = {}
    with codecs.open(dict_path, 'r', 'utf-8') as f:
        for line in f:
            parts = line.strip().split(' ')
            if len(parts) < 2:
                continue
            word, f_ = parts[0], parts[1]
            if len(word) != 2:
                continue
            if not (is_cjk(word[0]) and is_cjk(word[1])):
                continue
            a, b = word[0], word[1]
            if a not in char_idx or b not in char_idx:
                continue
            ai, bi = char_idx[a], char_idx[b]
            try:
                fi = int(f_)
            except ValueError:
                continue
            links.setdefault(ai, {}).setdefault(bi, 0)
            links[ai][bi] += fi
    result = {}
    for ai, followers in links.items():
        sorted_f = sorted(followers.items(), key=lambda kv: -kv[1])[:max_links]
        if sorted_f:
            result[ai] = sorted_f
    return result


def main():
    ap = argparse.ArgumentParser(
        description='生成声母+韵母+声调拼音输入法数据 + 联想词')
    ap.add_argument('--count', type=int, default=1500, help='字表大小')
    ap.add_argument('--links', type=int, default=8, help='每字最大联想词数')
    args = ap.parse_args()

    chars = load_freq_chars(args.count)
    if len(chars) < 500:
        sys.exit(f'字表过小: {len(chars)}')

    # 建立索引
    init_idx = {s: i for i, s in enumerate(INITIALS)}
    final_idx = {s: i for i, s in enumerate(FINALS)}

    syll_map, syll_list = build_syll_table(chars)
    valid_combos = build_valid_combos({(c[1], c[2], c[3]) for c in chars})

    char_idx = {c[0]: i for i, c in enumerate(chars)}
    word_links = load_word_links(chars, char_idx, args.links)

    # 统计
    linked_chars = len(word_links)
    total_links = sum(len(v) for v in word_links.values())
    print(f'字表: {len(chars)}  音节: {len(syll_list)}  联想字: {linked_chars}'
          f'  联想边: {total_links}')

    # ---- pola.map 增补候选字 ----
    try:
        map_txt = open(MAP, encoding='utf-8').read()
        have = {int(m, 16) for m in re.findall(r'\$([0-9A-Fa-f]{4})', map_txt)}
        missing = sorted({ord(ch) for ch, _, _, _ in chars} - have)
        if missing:
            with open(MAP, 'a', encoding='utf-8') as f:
                f.write(''.join(f'${c:04X},\n' for c in missing))
            print(f'pola.map 增补 {len(missing)} 字形')
    except FileNotFoundError:
        print('警告: pola.map 未找到, 跳过字形增补')

    # ---- 生成 C++ 头文件 ----
    n = len(chars)
    L = []

    def w(s=''):
        L.append(s)

    w('// ============================================================')
    w('// 文件: firmware/src/ui/PinyinData.h')
    w('// 用途: 声母+韵母+声调拼音输入法数据 + 联想词库')
    w('//   由 tools/gen_pinyin.py 生成, 请勿手改。')
    w('//   数据源: jieba 语料词频 + pypinyin(带声调数字)。')
    w('//   字表按频率降序; freq = 255*(1 - rank/n) 归一。')
    w('// 硬件损耗: 全部 flash 只读, 零 NVS 写入。')
    w('// ============================================================')
    w('#pragma once')
    w('#include <stdint.h>')
    w('#include <string.h>')
    w('')
    w('namespace pola {')
    w('namespace pinyin {')
    w('')

    # ---- 声母表 ----
    w('// ---- 声母表 (24 项, 含零声母) ----')
    w(f'static const uint8_t INITIAL_N = {len(INITIALS)};')
    w('static const char* const INITIALS[] = {')
    row = ['    ']
    for s in INITIALS:
        row.append(f'"{s}",')
        if len(row) >= 8:
            w(' '.join(row))
            row = ['    ']
    if len(row) > 1:
        w(' '.join(row))
    w('};')
    w('')

    # ---- 韵母表 ----
    w('// ---- 韵母表 (37 项, 含 ü 系 v/ve/van/vn) ----')
    w(f'static const uint8_t FINAL_N = {len(FINALS)};')
    w('static const char* const FINALS[] = {')
    row = ['    ']
    for s in FINALS:
        row.append(f'"{s}",')
        if len(row) >= 8:
            w(' '.join(row))
            row = ['    ']
    if len(row) > 1:
        w(' '.join(row))
    w('};')
    w('')

    # ---- 音节拆分表 ----
    w('// ---- 音节拆分 {initial_idx, final_idx, tone} ----')
    w('struct Syllable { uint8_t init; uint8_t final; uint8_t tone; };')
    w(f'static const uint16_t SYLL_N = {len(syll_list)};')
    w('static const Syllable SYLLS[] = {')
    for init, final, tone in syll_list:
        w(f'    {{{init_idx[init]},{final_idx[final]},{tone}}},')
    w('};')
    w('')

    # ---- 字表 ----
    w(f'// ---- 字表 (按语料频率降序, {n} 字) ----')
    w(f'static const uint16_t CHAR_N = {n};')
    w('struct PyChar { uint8_t utf8[3]; uint16_t syll; uint8_t freq;'
      ' uint16_t linkOfs; uint8_t linkN; };')
    w('static const PyChar CHARS[] = {')

    # 联想词扁平整数表: 先收集所有联想词, 生成全局数组, 每字指向其偏移
    link_flat = []
    link_ofs = {}
    for i in range(n):
        if i in word_links:
            link_ofs[i] = len(link_flat)
            link_flat.extend(bi for bi, _ in word_links[i])
    # 每个字存储 linkOfs(在此全局数组的偏移)和 linkN(数量)

    for rank, (ch, init, final, tone) in enumerate(chars):
        b = ch.encode('utf-8')
        f_ = max(1, 255 - (rank * 255 // n))
        syll_idx = syll_map[(init, final, tone)]
        ofs = link_ofs.get(rank, 0)
        cnt = len(word_links.get(rank, []))
        w(f'    {{{{0x{b[0]:02X},0x{b[1]:02X},0x{b[2]:02X}}},'
          f'{syll_idx},{f_},{ofs},{cnt}}},')
    w('};')
    w('')

    # ---- 联想词全局数组 ----
    w('// ---- 联想词全局索引(CHAR_N 字 → LINK_BANK 后续字序号) ----')
    w(f'static const uint16_t LINK_N = {len(link_flat)};')
    w('static const uint16_t LINK_BANK[] = {')
    row = ['    ']
    for v in link_flat:
        row.append(f'{v},')
        if len(row) >= 10:
            w(' '.join(row))
            row = ['    ']
    if len(row) > 1:
        w(' '.join(row))
    w('};')
    w('')

    # ---- 声母→有效韵母快速筛选表 ----
    w('// ---- 声母→韵母筛选位图 (每声母 64-bit, FINAL_N≤64) ----')
    w('static const uint64_t INIT_FINAL_MASK[] = {')
    for init in INITIALS:
        mask = 0
        for f in valid_combos.get(init, []):
            if f in final_idx:
                mask |= 1 << final_idx[f]
        w(f'    0x{mask:016X}ULL,  // {init or "(zero)"}')
    w('};')
    w('')

    # ---- 音节省略表: 轻声(0)可选, 声调不匹配时忽略声调查询 ----
    w('// ---- 声调优先匹配, 无结果回退忽略声调 ----')
    w('')

    # ---- 匹配函数 ----
    w('// ====== 声母+韵母+声调 匹配器 ======')
    w('')
    w('// 精确匹配: 声母=init, 韵母=fin, 声调=tone')
    w('inline bool syllExact(uint16_t s, uint8_t init, uint8_t fin, uint8_t tone) {')
    w('    const auto& sy = SYLLS[s];')
    w('    return sy.init == init && sy.final == fin && sy.tone == tone;')
    w('}')
    w('')
    w('// 无声调匹配: 声母+韵母匹配, 忽略声调(回退用)')
    w('inline bool syllNoTone(uint16_t s, uint8_t init, uint8_t fin) {')
    w('    const auto& sy = SYLLS[s];')
    w('    return sy.init == init && sy.final == fin;')
    w('}')
    w('')
    w('// 韵母筛选: 给定声母, 返回该韵母是否有效')
    w('inline bool finalValid(uint8_t init, uint8_t fin) {')
    w('    if (init >= INITIAL_N || fin >= FINAL_N) return false;')
    w('    return (INIT_FINAL_MASK[init] >> fin) & 1;')
    w('}')
    w('')
    w('// 联想词遍历: 取得第 i 个联想候选字序号')
    w('inline uint16_t linkChar(uint16_t fromIdx, uint8_t nth) {')
    w('    if (fromIdx >= CHAR_N) return 0xFFFF;')
    w('    const auto& pc = CHARS[fromIdx];')
    w('    if (nth >= pc.linkN) return 0xFFFF;')
    w('    return LINK_BANK[pc.linkOfs + nth];')
    w('}')
    w('')

    # ---- 保留旧版兼容函数(供 test_pinyin.cpp) ----
    w('// ====== 旧版 T9 兼容(逐渐弃用) ======')
    w('')
    w('static const char* const GROUPS[6] = {')
    w('    "abc", "def", "ghij", "klmn", "opqrs", "tuvwxyz",')
    w('};')
    w('')
    w('inline uint8_t groupOf(char c) {')
    w('    for (uint8_t g = 0; g < 6; ++g)')
    w('        for (const char* p = GROUPS[g]; *p; ++p)')
    w('            if (*p == c) return g;')
    w('    return 255;')
    w('}')
    w('')
    w('// 旧版无声调音节(首版兼容, 从 SYLLS 合成)')
    w('inline const char* syllStr(uint16_t s) {')
    w('    static char buf[8];')
    w('    const auto& sy = SYLLS[s];')
    w('    const char* init = INITIALS[sy.init];')
    w('    const char* fin  = FINALS[sy.final];')
    w('    uint8_t pos = 0;')
    w('    while (*init) buf[pos++] = *init++;')
    w('    while (*fin)  buf[pos++] = *fin++;')
    w('    buf[pos] = 0;')
    w('    return buf;')
    w('}')
    w('')
    w('inline bool syllMatch(uint16_t s, const uint8_t* typed, uint8_t n) {')
    w('    const char* sy = syllStr(s);')
    w('    for (uint8_t i = 0; i < n; ++i) {')
    w('        if (!sy[i]) return true;')
    w('        if (groupOf(sy[i]) != typed[i]) return false;')
    w('    }')
    w('    return true;')
    w('}')
    w('')
    w('inline bool syllPrefix(uint16_t s, const char* typed, uint8_t n) {')
    w('    const char* sy = syllStr(s);')
    w('    for (uint8_t i = 0; i < n; ++i) {')
    w('        if (!sy[i]) return true;')
    w('        if (sy[i] != typed[i]) return false;')
    w('    }')
    w('    return true;')
    w('}')
    w('')

    w('}  // namespace pinyin')
    w('}  // namespace pola')

    with open(OUT_H, 'w', encoding='utf-8') as f:
        f.write('\n'.join(L))

    size = os.path.getsize(OUT_H)
    print(f'PinyinData.h: {len(syll_list)} 音节, {n} 字, '
          f'{len(link_flat)} 联想边 ({size} B)')


if __name__ == '__main__':
    main()