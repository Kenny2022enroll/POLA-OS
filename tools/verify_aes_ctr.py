#!/usr/bin/env python3
"""验证 mbedtls AES-CTR 与 Web Crypto API 的 counter 格式是否兼容"""

import subprocess
import os
import struct

def chat_key_bytes(key_str="pola"):
    s = key_str[:4]
    k = bytearray(16)
    for i in range(16):
        k[i] = ord(s[i & 3])
    return bytes(k)

def test_ctr_format():
    """测试不同 counter 格式下的加解密"""
    key = chat_key_bytes("pola")
    
    # 测试明文
    plain_en = " 板-web Hello"
    plain_zh = " 板-web 你好"
    
    for plain_text in [plain_en, plain_zh]:
        print(f"\n{'='*60}")
        print(f"测试明文: {repr(plain_text)}")
        plain_utf8 = plain_text.encode('utf-8')
        print(f"UTF-8: {plain_utf8.hex()}")
        
        # 使用固定 nonce 测试
        nonce = bytes(range(16))  # 00 01 02 ... 0f
        print(f"Nonce: {nonce.hex()}")
        
        # 方法1: OpenSSL (IV = nonce, 与 mbedtls 类似)
        with open('/tmp/plain.bin', 'wb') as f:
            f.write(plain_utf8)
        
        result = subprocess.run([
            'openssl', 'enc', '-aes-128-ctr',
            '-in', '/tmp/plain.bin',
            '-K', key.hex(),
            '-iv', nonce.hex(),
            '-nosalt'
        ], capture_output=True)
        
        if result.returncode == 0:
            ct_openssl = result.stdout
            print(f"OpenSSL 密文: {ct_openssl.hex()}")
            
            # 解密验证
            with open('/tmp/cipher.bin', 'wb') as f:
                f.write(ct_openssl)
            
            result2 = subprocess.run([
                'openssl', 'enc', '-aes-128-ctr', '-d',
                '-in', '/tmp/cipher.bin',
                '-K', key.hex(),
                '-iv', nonce.hex(),
                '-nosalt'
            ], capture_output=True)
            
            if result2.returncode == 0:
                decrypted = result2.stdout.decode('utf-8', errors='replace')
                print(f"OpenSSL 解密: {repr(decrypted)}")
                print(f"匹配: {decrypted == plain_text}")
        else:
            print(f"OpenSSL 失败: {result.stderr.decode()}")
        
        # 方法2: 测试 IV 格式差异
        # mbedtls 可能使用 nonce 的前 12 字节 + 4 字节计数器
        # 或者使用全部 16 字节作为 nonce_counter
        nonce_12 = nonce[:12] + b'\x00\x00\x00\x01'  # 12B nonce + 4B counter(初始1)
        print(f"\n测试 12B+4B counter 格式: {nonce_12.hex()}")
        
        result3 = subprocess.run([
            'openssl', 'enc', '-aes-128-ctr',
            '-in', '/tmp/plain.bin',
            '-K', key.hex(),
            '-iv', nonce_12.hex(),
            '-nosalt'
        ], capture_output=True)
        
        if result3.returncode == 0:
            ct_alt = result3.stdout
            print(f"Alternative 密文: {ct_alt.hex()}")
            print(f"与 OpenSSL 16B nonce 相同: {ct_alt == ct_openssl}")

if __name__ == '__main__':
    test_ctr_format()