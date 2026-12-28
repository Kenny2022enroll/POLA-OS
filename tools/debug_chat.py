#!/usr/bin/env python3
"""调试工具：验证 AES-128-CTR 加解密中文消息的正确性"""

import subprocess
import os

def chat_key_bytes(key_str="pola"):
    """生成 16 字节 AES 密钥（与网页端 chatKeyBytes 一致）"""
    s = key_str[:4]
    k = bytearray(16)
    for i in range(16):
        k[i] = ord(s[i & 3])
    return bytes(k)

def test_chinese_decrypt():
    """测试中文消息加解密"""
    key = chat_key_bytes("pola")
    nonce = os.urandom(16)
    
    messages = [
        " 板-web Hello",           # 英文
        " 板-web 你好",             # 中文
        " 板-web 你好世界",         # 中文长句
    ]
    
    for msg in messages:
        print(f"\n{'='*60}")
        print(f"原始消息: {repr(msg)}")
        
        # UTF-8 编码
        msg_utf8 = msg.encode('utf-8')
        print(f"UTF-8 字节: {msg_utf8.hex()}")
        print(f"UTF-8 长度: {len(msg_utf8)}")
        
        # 写入明文和 nonce
        with open('/tmp/plain.bin', 'wb') as f:
            f.write(msg_utf8)
        with open('/tmp/nonce.bin', 'wb') as f:
            f.write(nonce)
        
        # 加密
        result = subprocess.run([
            'openssl', 'enc', '-aes-128-ctr',
            '-in', '/tmp/plain.bin',
            '-K', key.hex(),
            '-iv', nonce.hex(),
            '-nosalt'
        ], capture_output=True)
        
        if result.returncode != 0:
            print(f"加密失败: {result.stderr.decode()}")
            continue
        
        ciphertext = result.stdout
        print(f"密文 (hex): {ciphertext.hex()}")
        
        # 写入密文
        with open('/tmp/cipher.bin', 'wb') as f:
            f.write(ciphertext)
        
        # 解密（正确读取密文文件）
        result2 = subprocess.run([
            'openssl', 'enc', '-aes-128-ctr', '-d',
            '-in', '/tmp/cipher.bin',
            '-K', key.hex(),
            '-iv', nonce.hex(),
            '-nosalt'
        ], capture_output=True)
        
        if result2.returncode == 0:
            decrypted = result2.stdout
            try:
                decrypted_text = decrypted.decode('utf-8')
                print(f"解密结果: {repr(decrypted_text)}")
                print(f"✓ 解密匹配: {decrypted_text == msg}")
            except UnicodeDecodeError as e:
                print(f"✗ UTF-8 解码失败: {e}")
                print(f"解密字节: {decrypted.hex()}")
        else:
            print(f"✗ 解密失败: {result2.stderr.decode()}")

if __name__ == '__main__':
    test_chinese_decrypt()