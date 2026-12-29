# 贡献指南

感谢关注 POLA-OS！提交 PR 前请先读本页。

## 贡献者许可条款

向本仓库提交 Pull Request，即表示你确认：

1. 你的贡献为原创，或你有权以当前仓库许可（MIT）提交；
2. 你授予项目维护者将你的贡献纳入本项目的永久、免费、不可撤销的许可；你保留完整版权。

不同意者可以提交 Issue 讨论方案，或提交明确标注 LICENSE 的独立插件。

## 开发流程

```bash
pio run                           # 编译固件
pio run -t upload                 # 烧录
```

宿主单元测试（改 `src/core/MiniFmt.cpp` / `src/core/MiniParse.h` / `src/core/Trans3D.h` / `src/core/StrSafe.h` / 拼音数据后必跑）：

```bash
g++ -DMINIFMT_HOST_TEST -std=c++17 -Isrc tests/test_minifmt.cpp -o /tmp/t && /tmp/t
g++ -std=c++17 -Isrc tests/test_parse.cpp -o /tmp/p && /tmp/p
g++ -std=c++17 -Isrc tests/test_trans3d.cpp -o /tmp/t3d && /tmp/t3d
g++ -std=c++17 -Isrc tests/test_strsafe.cpp -o /tmp/ts && /tmp/ts
g++ -std=c++17 -Isrc tests/test_pinyin.cpp -o /tmp/tp && /tmp/tp
```

## 提交要求

- 固件改动必须说明在真机（掌控板）上验证过；单色 OLED 内存紧张，注意 RAM 余量
- 新增功能时同步更新 README 的能力清单与文档
- 提交信息用中文或英文均可，一行主题 + 必要时的正文
