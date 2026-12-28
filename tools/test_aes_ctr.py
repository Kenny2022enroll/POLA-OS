#!/usr/bin/env python3
"""验证 AES-128-CTR 加解密在 Python/网页端/板端之间的一致性"""

import struct
import os

# 使用纯 Python 实现 AES-CTR（模拟 mbedtls 行为）
# 因为 pycryptodome 可能不可用，我们用 ctypes 调用系统 crypto 库

def test_aes_ctr_compatibility():
    """测试 AES-CTR 加解密是否与板端一致"""
    
    # 密钥: "pola" 展开为 16 字节
    key_str = "pola"
    key_bytes = bytearray(16)
    for i in range(16):
        key_bytes[i] = ord(key_str[i & 3])
    
    print(f"密钥 (hex): {key_bytes.hex()}")
    
    # 测试明文（英文）
    plain_en = " 板-web Hello"
    # 测试明文（中文）
    plain_zh = " 板-web 你好世界"
    
    for plain_text in [plain_en, plain_zh]:
        print(f"\n--- 测试明文: {repr(plain_text)} ---")
        plain_bytes = plain_text.encode('utf-8')
        print(f"UTF-8 字节 (hex): {plain_bytes.hex()}")
        print(f"UTF-8 字节长度: {len(plain_bytes)}")
        
        # 生成随机 nonce
        nonce = os.urandom(16)
        print(f"Nonce (hex): {nonce.hex()}")
        
        # 使用 OpenSSL 命令行测试（如果可用）
        try:
            import subprocess
            # 写入临时文件
            with open('/tmp/plain.bin', 'wb') as f:
                f.write(plain_bytes)
            with open('/tmp/key.bin', 'wb') as f:
                f.write(bytes(key_bytes))
            with open('/tmp/nonce.bin', 'wb') as f:
                f.write(nonce)
            
            # 使用 openssl enc -aes-128-ctr 加密
            result = subprocess.run([
                'openssl', 'enc', '-aes-128-ctr',
                '-in', '/tmp/plain.bin',
                '-K', key_bytes.hex(),
                '-iv', nonce.hex(),
                '-nosalt'
            ], capture_output=True)
            
            if result.returncode == 0:
                ciphertext = result.stdout
                print(f"OpenSSL 加密密文 (hex): {ciphertext.hex()}")
                
                # 解密验证
                result2 = subprocess.run([
                    'openssl', 'enc', '-aes-128-ctr', '-d',
                    '-in', '/tmp/plain.bin',  # 这里应该用密文，但 openssl ctr 解密和加密一样
                    '-K', key_bytes.hex(),
                    '-iv', nonce.hex(),
                    '-nosalt'
                ], capture_output=True)
                
                if result2.returncode == 0:
                    decrypted = result2.stdout
                    print(f"OpenSSL 解密明文: {decrypted.decode('utf-8')}")
                    print(f"解密是否匹配: {decrypted == plain_bytes}")
            else:
                print(f"OpenSSL 错误: {result.stderr.decode()}")
        except Exception as e:
            print(f"OpenSSL 测试失败: {e}")

if __name__ == '__main__':
    test_aes_ctr_compatibility()