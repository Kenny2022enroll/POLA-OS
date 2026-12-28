# 贡献指南

感谢关注 POLA-OS!提交 PR 前请先读本页。

## 贡献者许可条款(CLA)

向本仓库提交 Pull Request,即表示你确认:

1. 你的贡献为原创,或你有权以当前仓库许可提交;
2. 你授予项目维护者将你的贡献纳入 **MIT 社区版**以及未来的 **POLA-OS Pro 商业版本**的永久、免费、不可撤销的许可;你保留完整版权。

这是双许可项目(见 [docs/licensing.md](docs/licensing.md))的标准做法;不同意者可以提交 Issue 讨论方案,或提交明确标注 LICENSE 的独立插件。

## 开发流程

### MicroPython 参考实现(根目录)

```bash
python3 tests/smoke.py            # 宿主冒烟测试(mock 硬件)
python3 tests/test_filemanager.py
```

### C++ 固件(firmware/,当前主线)

```bash
cd firmware && pio run            # 编译
pio run -t upload                 # 烧录
```

宿主单元测试(改 `src/core/MiniFmt.cpp` / `MiniParse.h` 后必跑):

```bash
c++ -DMINIFMT_HOST_TEST -std=c++17 -Ifirmware/src firmware/tools/test_minifmt.cpp -o /tmp/t && /tmp/t
c++ -std=c++17 -Ifirmware/src firmware/tools/test_parse.cpp -o /tmp/p && /tmp/p
```

### 提交要求

- 固件改动必须说明在真机(掌控板)上验证过;单色 OLED 内存紧张,注意 RAM 余量
- 新应用同时提供 MicroPython 版与 C++ 版时,保持 README 的能力清单同步
- 提交信息用中文或英文均可,一行主题 + 必要时的正文
