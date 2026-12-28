POLA-OS 签名密钥目录

⚠️ dev_p256.pem 是**开发密钥**,私钥随仓库分发,只用于开发/测试
   签名链路 —— 任何人都能用它签固件,因此它不提供安全边界。

发布商业版本/OEM 出厂前必须:

1. 生成生产密钥对(私钥离线保管,不进仓库):
     python3 tools/polasign.py keygen --out /secure/path/prod_p256

2. 把公钥(64B 原始 X||Y)填入 firmware/src/core/Crypto.h 的
   OTA_SIGN_PUBKEY,并确认一致性:
     python3 tools/polasign.py check-pubkey firmware/src/core/Crypto.h \
         --key /secure/path/prod_p256.pem

3. 更换授权码秘密(构建参数,不进仓库):
     platformio.ini build_flags 加:
       -DPOLA_LICENSE_SECRET=\"<你的秘密>\"
   (工具侧对应环境变量 POLA_LICENSE_SECRET)

4. 全部固件发布走签名通道:
     python3 tools/ota.py --sign /secure/path/prod_p256.pem --ip <板IP>
     python3 tools/app_pack.py apps/ out/ --sign /secure/path/prod_p256.pem
